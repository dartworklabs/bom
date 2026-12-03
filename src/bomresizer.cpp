#include "bomresizer.h"

#include <QAtomicInt>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QMessageBox>
#include <QMutex>
#include <QPointer>
#include <QTemporaryFile>
#include <QThread>
#include <QThreadPool>
#include <QUuid>
#include <QVector>

namespace {

// Resize…'s threads: the window's reads and size estimates, the jobs and Undo. Never deleted: a
// pool's destructor waits for its work, and quitting must not wait for a read stuck on a cloud
// drive.
QThreadPool *resizePool()
{
    static QThreadPool *const pool = []() {
        auto *threads = new QThreadPool;
        threads->setMaxThreadCount(3);
        return threads;
    }();
    return pool;
}

// Set once the app quits (or goes): work that ends after that hands nothing back
QAtomicInt &quitting()
{
    static QAtomicInt flag;
    return flag;
}

// What finished work hands its answer to, on the GUI thread: made there before the first work
// starts and never deleted, so work that ends late always has somewhere to post to
QObject *guiReceiver()
{
    static QObject *const receiver = []() {
        auto *object = new QObject;
        if (QCoreApplication *app = QCoreApplication::instance()) {
            const auto stop = []() { quitting().storeRelaxed(1); };
            QObject::connect(app, &QCoreApplication::aboutToQuit, object, stop);
            QObject::connect(app, &QObject::destroyed, object, stop);
        }
        return object;
    }();
    return receiver;
}

// Which file is at a path when no one says how to tell (tests without MainWindow's): its size and
// modification time
QString plainIdentity(const QString &path)
{
    const QFileInfo info(path);
    if (!info.exists())
        return {};
    return QStringLiteral("%1:%2").arg(info.size()).arg(info.lastModified().toMSecsSinceEpoch());
}

bool plainRename(const QString &from, const QString &to)
{
    // Never over another file (QFile::rename refuses one that is there)
    return QFile::rename(from, to);
}

// Something has this name: a file, a folder, or a link to nothing
bool isTaken(const QString &path)
{
    const QFileInfo info(path);
    return info.exists() || info.isSymLink();
}

// The size the photo shows at now, from its header
QSize shownSize(const QString &path)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    QSize size = reader.size();
    if (reader.transformation() & QImageIOHandler::TransformationRotate90)
        size.transpose();
    return size;
}

// A hidden name beside path that nothing has
QString asideName(const QString &path)
{
    const QDir folder = QFileInfo(path).absoluteDir();
    return folder.filePath(QStringLiteral(".bom-resize-")
                           + QUuid::createUuid().toString().mid(1, 8));
}

QString failureLine(const QString &name, const QString &reason)
{
    return reason.isEmpty() ? name : QStringLiteral("%1: %2").arg(name, reason);
}

// Runs work inside an autorelease pool on macOS, whose file and Trash calls leave objects to it
void inPool(const std::function<void()> &work)
{
#ifdef COCOA_LOADED
    PhotoResize::withAutoreleasePool(work);
#else
    work();
#endif
}

} // namespace

struct BomResizer::Record
{
    quint64 id = 0;
    struct Copy
    {
        QString path;
        QString identity;
        QString source;
    };
    struct Original
    {
        QString source;
        // The smaller photo in its place (empty when it never took it: Undo only brings the
        // original back), and which file that is
        QString output;
        QString outputIdentity;
        QString pathInTrash;
        QString trashIdentity;
    };
    QVector<Copy> copies;
    QVector<Original> originals;

    bool isEmpty() const { return copies.isEmpty() && originals.isEmpty(); }
};

struct BomResizer::Run
{
    quint64 id = 0;
    Job job;
    EncodeFunction encoder;
    TrashFunction trash;
    IdentityFunction fileIdentity;
    IdentityFunction trashItemIdentity;
    RenameFunction rename;
    bool metadataExpected = false;
    QPointer<BomResizer> owner;
    // Stop before the next photo; the app is quitting (no hidden file may be left)
    QAtomicInt cancelled;
    QAtomicInt quitting;
    // Putting a photo in place (Trash and renames): quitting waits a moment for it
    QAtomicInt installing;
    // The hidden file being made, until it takes its name
    QMutex tempMutex;
    QString temp;

    // Written by the worker, read on the GUI thread once it is done
    Result result;
    std::shared_ptr<Record> record = std::make_shared<Record>();

    void fail(const QString &name, const QString &reason)
    {
        result.failures << failureLine(name, reason);
        result.failedNames << name;
    }
    void holdTemp(const QString &path)
    {
        const QMutexLocker lock(&tempMutex);
        temp = path;
    }
    // The hidden file took its name: nothing to clean
    void releaseTemp()
    {
        const QMutexLocker lock(&tempMutex);
        temp.clear();
    }
    void removeTemp()
    {
        const QMutexLocker lock(&tempMutex);
        if (!temp.isEmpty())
            QFile::remove(temp);
        temp.clear();
    }
};

BomResizer::BomResizer(QObject *parent) : QObject(parent)
{
    qRegisterMetaType<BomResizer::Result>();
    qRegisterMetaType<BomResizer::UndoResult>();
    // Made here, on the GUI thread, before any work can post to it
    guiReceiver();
    encoder = &PhotoResize::encode;
    fileIdentity = &plainIdentity;
    trashItemIdentity = &plainIdentity;
    rename = &plainRename;
    if (QCoreApplication *app = QCoreApplication::instance())
        connect(app, &QCoreApplication::aboutToQuit, this, &BomResizer::stopForQuit);
}

BomResizer::~BomResizer()
{
    // The photo under way is finished or dropped by the worker, which stops after it
    if (run)
        run->cancelled.storeRelaxed(1);
}

void BomResizer::setEncoder(EncodeFunction function)
{
    encoder = function ? std::move(function) : EncodeFunction(&PhotoResize::encode);
}

void BomResizer::setTrash(TrashFunction trashFunction, IdentityFunction fileIdentityFunction,
                          IdentityFunction trashItemIdentityFunction)
{
    trash = std::move(trashFunction);
    fileIdentity = fileIdentityFunction ? std::move(fileIdentityFunction)
                                        : IdentityFunction(&plainIdentity);
    trashItemIdentity = trashItemIdentityFunction ? std::move(trashItemIdentityFunction)
                                                  : IdentityFunction(&plainIdentity);
}

void BomResizer::setRename(RenameFunction function)
{
    rename = function ? std::move(function) : RenameFunction(&plainRename);
}

void BomResizer::setMetadataExpected(bool expected)
{
    metadataExpected = expected;
}

void BomResizer::runInBackground(std::function<void()> work)
{
    guiReceiver();
    resizePool()->start(std::move(work));
}

void BomResizer::postToGui(std::function<void()> answer)
{
    if (quitting().loadRelaxed())
        return;
    QMetaObject::invokeMethod(
            guiReceiver(),
            [answer = std::move(answer)]() {
                if (!quitting().loadRelaxed())
                    answer();
            },
            Qt::QueuedConnection);
}

void BomResizer::start(const Job &job)
{
    if (run)
        return;
    run = std::make_shared<Run>();
    run->id = nextId++;
    run->job = job;
    run->encoder = encoder;
    run->trash = trash;
    run->fileIdentity = fileIdentity;
    run->trashItemIdentity = trashItemIdentity;
    run->rename = rename;
    run->metadataExpected = metadataExpected;
    run->owner = this;
    run->record->id = run->id;
    run->result.replaceJob = job.replaceOriginals;
    const std::shared_ptr<Run> started = run;
    runInBackground([started]() { work(started); });
}

void BomResizer::cancel()
{
    if (run)
        run->cancelled.storeRelaxed(1);
}

void BomResizer::stopForQuit()
{
    if (!run)
        return;
    run->cancelled.storeRelaxed(1);
    run->quitting.storeRelaxed(1);
    // A photo being put in place finishes (its original is never left half moved), for a moment
    QElapsedTimer waited;
    waited.start();
    while (run->installing.loadRelaxed() && waited.elapsed() < 1500)
        QThread::msleep(10);
    run->removeTemp();
}

void BomResizer::work(const std::shared_ptr<Run> &run)
{
    const int total = int(run->job.items.size());
    for (int i = 0; i < total; ++i) {
        if (run->cancelled.loadRelaxed()) {
            run->result.stopped = true;
            break;
        }
        inPool([&run, i]() { makeSmaller(*run, run->job.items.at(i)); });
        const int done = i + 1;
        const QPointer<BomResizer> owner = run->owner;
        postToGui([owner, run, done, total]() {
            if (owner && owner->run == run)
                emit owner->progressed(done, total);
        });
    }
    const QPointer<BomResizer> owner = run->owner;
    postToGui([owner, run]() {
        if (owner)
            owner->finish(run);
    });
}

void BomResizer::makeSmaller(Run &run, const Item &item)
{
    const QString name = QFileInfo(item.source).fileName();

    // Only the photo the window read, at the size it read: one that changed since may be another
    // photo, or one the choice would make larger
    const QString identity = run.fileIdentity(item.source);
    const QSize now = identity.isEmpty() ? QSize() : shownSize(item.source);
    if (identity.isEmpty() || identity != item.sourceIdentity || now != item.sourceSize) {
        //: Why Resize… left a photo as it was: it changed after the window read it
        run.fail(name, tr("It changed since Resize… read it, so it was left as it is."));
        return;
    }
    PhotoResize::Output output = item.output;
    output.size = PhotoResize::fittedSize(now, item.output.size);
    if (!output.size.isValid() || output.size == now) {
        run.fail(name, tr("It isn't larger than the size chosen, so it was left as it is."));
        return;
    }

    QString error;
    bool metadataKept = false;
    const QByteArray data = run.encoder(item.source, output, &error, &metadataKept);
    if (data.isEmpty()) {
        run.fail(name, error.isEmpty() ? tr("This photo couldn't be read.") : error);
        return;
    }
    if (run.quitting.loadRelaxed())
        return;

    // Hidden, beside the photo, so taking its name is a rename on the same disk
    const QFileInfo source(item.source);
    QString pattern = source.absoluteDir().filePath(QStringLiteral(".bom-resize-XXXXXX"));
    if (!item.suffix.isEmpty())
        pattern += QLatin1Char('.') + item.suffix;
    QTemporaryFile file(pattern);
    file.setAutoRemove(false);
    if (!file.open()) {
        run.fail(name, file.errorString());
        return;
    }
    run.holdTemp(file.fileName());
    const bool written = file.write(data) == data.size() && file.flush();
    const QString writeError = file.errorString();
    file.close();
    if (!written || run.quitting.loadRelaxed()) {
        run.removeTemp();
        if (!written)
            run.fail(name, writeError);
        return;
    }
    // Read and written by whoever could the photo
    QFile::setPermissions(file.fileName(), source.permissions());
    if (run.metadataExpected && !metadataKept) {
        //: A note after Resize…: this photo was saved without its date, place and camera
        run.result.notes << failureLine(
                name, tr("Saved without when and where it was taken, or the camera."));
    }

    run.installing.storeRelaxed(1);
    if (run.job.replaceOriginals)
        replaceWith(run, item, file.fileName(), identity);
    else
        saveCopy(run, item, file.fileName());
    run.installing.storeRelaxed(0);
}

bool BomResizer::saveCopy(Run &run, const Item &item, const QString &temp)
{
    const QString name = QFileInfo(item.source).fileName();
    const QDir folder = QFileInfo(item.source).absoluteDir();
    QString made;
    for (int number = 1; number < 10000 && made.isEmpty(); ++number) {
        const QString path =
                folder.filePath(PhotoResize::copyFileName(item.baseName, item.suffix, number));
        if (isTaken(path))
            continue;
        if (run.rename(temp, path))
            made = path;
        else if (!isTaken(path))
            break;
    }
    if (made.isEmpty()) {
        run.removeTemp();
        run.fail(name, tr("The copy couldn't be saved."));
        return false;
    }
    run.releaseTemp();
    run.record->copies.append({ made, run.fileIdentity(made), item.source });
    run.result.copies += 1;
    run.result.copyPaths << made;
    run.result.copySources << item.source;
    return true;
}

void BomResizer::replaceWith(Run &run, const Item &item, const QString &temp,
                             const QString &identity)
{
    const QFileInfo sourceInfo(item.source);
    const QString name = sourceInfo.fileName();
    const QDir folder = sourceInfo.absoluteDir();

    // Where the smaller photo goes: the original's name, or that name with its new extension
    // (a.png made a JPEG is a.jpg; "a (2).jpg" if that is taken)
    QString output;
    if (item.suffix == sourceInfo.suffix()) {
        output = item.source;
    } else {
        for (int number = 1; number < 10000 && output.isEmpty(); ++number) {
            QString candidate = number == 1
                    ? item.baseName
                    : QStringLiteral("%1 (%2)").arg(item.baseName).arg(number);
            if (!item.suffix.isEmpty())
                candidate += QLatin1Char('.') + item.suffix;
            if (!isTaken(folder.filePath(candidate)))
                output = folder.filePath(candidate);
        }
    }

    // Still the photo the window read, just before it goes
    if (output.isEmpty() || run.fileIdentity(item.source) != identity) {
        run.removeTemp();
        run.fail(name, tr("It changed since Resize… read it, so it was left as it is."));
        return;
    }

    QVCocoaFunctions::TrashResult trashed;
    if (run.trash)
        trashed = run.trash(item.source);
    else
        trashed.errorDescription = tr("There is no Trash here.");
    // The Trash can't take it: nothing is replaced for good, so the original stays and the
    // smaller photo is a copy beside it
    if (!trashed.success) {
        saveCopy(run, item, temp);
        return;
    }

    // Which item it is in the Trash, so that Undo can only ever bring back this one
    const QString trashIdentity =
            trashed.pathInTrash.isEmpty() ? QString() : run.trashItemIdentity(trashed.pathInTrash);
    if (trashIdentity.isEmpty()) {
        // It went, but the Trash can't say which item it is: back where it was if it can be,
        // else it stays there for the user to find, and either way the smaller photo is a copy
        const bool back = !trashed.pathInTrash.isEmpty() && !isTaken(item.source)
                && run.rename(trashed.pathInTrash, item.source);
        if (!back) {
            run.result.notes << failureLine(
                    name,
                    tr("The original went to the Trash, but which item it is there couldn't be "
                       "told; look for it in the Trash."));
        }
        saveCopy(run, item, temp);
        return;
    }

    // In the Trash: the smaller photo takes its place
    if (!isTaken(output) && run.rename(temp, output)) {
        run.releaseTemp();
        run.record->originals.append({ item.source, output, run.fileIdentity(output),
                                       trashed.pathInTrash, trashIdentity });
        run.result.replaced += 1;
        run.result.replacedSources << item.source;
        run.result.replacedOutputs << output;
        return;
    }

    // It couldn't: the original comes back, and the smaller photo is a copy beside it
    if (!isTaken(item.source) && run.rename(trashed.pathInTrash, item.source)) {
        saveCopy(run, item, temp);
        return;
    }

    // Nor could the original come back (something took its name): it stays in the Trash, where it
    // is said to be, and Undo can still bring it back once its name is free
    run.removeTemp();
    run.record->originals.append(
            { item.source, QString(), QString(), trashed.pathInTrash, trashIdentity });
    //: Why Resize… couldn't replace a photo, and where its original is now
    run.fail(name,
             tr("The smaller photo couldn't take its place, and the original couldn't come back "
                "from the Trash. It's at %1; Undo puts it back.")
                     .arg(QDir::toNativeSeparators(trashed.pathInTrash)));
}

void BomResizer::finish(const std::shared_ptr<Run> &doneRun)
{
    if (run != doneRun)
        return;
    run.reset();
    Result result = doneRun->result;
    result.id = doneRun->id;
    if (!doneRun->record->isEmpty()) {
        lastRecord = doneRun->record;
        result.undoable = true;
    }
    emit finished(result);
}

bool BomResizer::canUndo(quint64 id) const
{
    return !undoing && lastRecord && lastRecord->id == id;
}

void BomResizer::undo(quint64 id)
{
    if (!canUndo(id))
        return;
    const std::shared_ptr<Record> record = std::move(lastRecord);
    lastRecord.reset();
    undoing = true;
    const IdentityFunction identityOf = fileIdentity;
    const IdentityFunction trashIdentityOf = trashItemIdentity;
    const RenameFunction renameFile = rename;
    const QPointer<BomResizer> owner(this);
    runInBackground([record, identityOf, trashIdentityOf, renameFile, owner]() {
        UndoResult result;
        auto left = std::make_shared<Record>();
        inPool([&]() {
            // The copies it made, while each is still the file it made
            for (const Record::Copy &copy : record->copies) {
                const QString now = identityOf(copy.path);
                if (!now.isEmpty() && now == copy.identity && QFile::remove(copy.path)) {
                    result.undone += 1;
                    result.removedCopies << copy.path;
                    result.copySources << copy.source;
                } else {
                    result.left += 1;
                }
            }

            // The originals, while each is still the item it put in the Trash and the smaller
            // photo is still the one it put in its place
            for (const Record::Original &original : record->originals) {
                const QString inTrash = trashIdentityOf(original.pathInTrash);
                if (inTrash.isEmpty() || inTrash != original.trashIdentity) {
                    // Gone from the Trash, or another item there now: never anything to bring
                    result.left += 1;
                    continue;
                }
                QString aside;
                if (!original.output.isEmpty()) {
                    const QString now = identityOf(original.output);
                    if (now.isEmpty() || now != original.outputIdentity) {
                        // The smaller photo changed since: both stay as they are
                        result.left += 1;
                        continue;
                    }
                    // It steps aside, the original comes back, then it goes
                    aside = asideName(original.output);
                    if (!renameFile(original.output, aside)) {
                        result.left += 1;
                        left->originals.append(original);
                        continue;
                    }
                }
                if (isTaken(original.source)
                    || !renameFile(original.pathInTrash, original.source)) {
                    if (!aside.isEmpty())
                        renameFile(aside, original.output);
                    result.left += 1;
                    // Still in the Trash, as it was: Undo can try again
                    left->originals.append(original);
                    continue;
                }
                if (!aside.isEmpty()) {
                    QFile::remove(aside);
                    result.removedOutputs << original.output;
                } else {
                    result.removedOutputs << QString();
                }
                result.undone += 1;
                result.restoredSources << original.source;
            }
        });
        postToGui([owner, result, left]() mutable {
            if (!owner)
                return;
            owner->undoing = false;
            if (!left->isEmpty()) {
                left->id = owner->nextId++;
                owner->lastRecord = left;
                result.retryId = left->id;
            }
            emit owner->undone(result);
        });
    });
}

QString BomResizer::doneText(const Result &result)
{
    if (!result.replaceJob) {
        if (result.copies == 1) {
            //: The note after saving a smaller copy of a photo beside it
            return tr("Saved a Copy");
        }
        //: The note after saving smaller copies of several photos beside them
        return tr("Saved %1 Copies").arg(result.copies);
    }
    if (result.done() == 0) {
        //: The note when Resize… couldn't replace a photo, whose original Undo brings back
        return tr("Couldn't resize it");
    }
    if (result.copies == 0) {
        if (result.replaced == 1) {
            //: The note after making a photo smaller in place of the original
            return tr("Resized");
        }
        //: The note after making several photos smaller in place of their originals
        return tr("Resized %1 Photos").arg(result.replaced);
    }
    if (result.replaced == 0) {
        if (result.copies == 1) {
            //: The note when the Trash couldn't take the original, so a smaller copy was saved
            //: beside it instead (nothing is replaced for good)
            return tr("Couldn't use the Trash, so saved a copy");
        }
        //: The same for several photos
        return tr("Couldn't use the Trash, so saved %1 copies").arg(result.copies);
    }
    //: The note when some photos were made smaller in place of their originals and others, whose
    //: originals the Trash couldn't take, were saved as copies
    return tr("Resized %1, saved %2 as copies").arg(result.replaced).arg(result.copies);
}

QString BomResizer::undoLeftText(const UndoResult &result)
{
    if (result.undone == 0) {
        //: A note after Undo when what it would undo has changed since, or left the Trash
        return tr("Couldn't undo it");
    }
    //: A note after Undo when some of what it would undo has changed since, or left the Trash
    return tr("Couldn't undo all of it");
}

QString BomResizer::tryAgainText()
{
    //: The action on the note after an Undo that couldn't put an original back yet
    return tr("Try Again");
}

QString BomResizer::failedText(const Result &result)
{
    if (result.failedNames.size() == 1)
        return tr("Couldn't resize %1.").arg(result.failedNames.constFirst());
    return tr("Couldn't resize %1 photos.").arg(result.failedNames.size());
}

void BomResizer::showFailures(const Result &result, QWidget *parent)
{
    if (result.failures.isEmpty() && result.notes.isEmpty())
        return;
    //: The title of the message after Resize… with photos it couldn't do
    const QString title = tr("Resize");
    // What it couldn't do, then what else to know, each with why
    QStringList lines = result.failures + result.notes;
    if (lines.size() > 8) {
        lines = lines.mid(0, 8);
        lines << QStringLiteral("…");
    }
    auto *box = new QMessageBox(
            result.failures.isEmpty() ? QMessageBox::Information : QMessageBox::Warning, title,
            result.failures.isEmpty() ? lines.takeFirst() : failedText(result), QMessageBox::Ok,
            parent);
    box->setInformativeText(lines.join(QLatin1Char('\n')));
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->open();
}
