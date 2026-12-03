#include "bomresizer.h"

#include <QAtomicInt>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QPushButton>
#include <QTemporaryFile>
#include <QThreadPool>
#include <QUuid>
#include <QVector>

#include <cstdio>

namespace {

// Resize…'s threads: the window's folder reads and size estimates, and the jobs. Never deleted: a
// pool's destructor waits for its work, and quitting must not wait for a read stuck on a cloud
// drive (a job stopped that way removes its hidden files itself when the read ends).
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

// Puts the file at from in place of the one at to, in one step where the system can
bool replaceFile(const QString &from, const QString &to)
{
#ifdef Q_OS_WIN
    if (QFile::exists(to) && !QFile::remove(to))
        return false;
    return QFile::rename(from, to);
#else
    return std::rename(QFile::encodeName(from).constData(), QFile::encodeName(to).constData()) == 0;
#endif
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

} // namespace

struct BomResizer::Run
{
    quint64 id = 0;
    Job job;
    EncodeFunction encoder;
    IdentityFunction fileIdentity;
    QAtomicInt cancelled;

    // Written by the worker, read on the GUI thread once it is done: each item's hidden file (empty
    // when it couldn't be made), the photo's identity when it was read, and why it failed
    struct Prepared
    {
        QString temp;
        QString sourceIdentity;
        QString error;
    };
    QVector<Prepared> prepared;

    // On the GUI thread, once the worker is done
    int next = 0;
    bool withoutTrash = false;
    QPointer<QMessageBox> askBox;
    Result result;
    std::unique_ptr<Record> record;
};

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
        QString path;
        // The smaller photo now at path
        QString identity;
        QString pathInTrash;
        QString trashIdentity;
    };
    QVector<Copy> copies;
    QVector<Original> originals;
};

BomResizer::BomResizer(QObject *parent) : QObject(parent)
{
    qRegisterMetaType<BomResizer::Result>();
    // Made here, on the GUI thread, before any work can post to it
    guiReceiver();
    encoder = &PhotoResize::encode;
    fileIdentity = &plainIdentity;
    trashItemIdentity = &plainIdentity;
}

BomResizer::~BomResizer()
{
    if (!run)
        return;
    run->cancelled.storeRelaxed(1);
    if (run->askBox) {
        // Asking: nothing more is replaced, and what is still hidden goes
        run->askBox->disconnect(this);
        delete run->askBox;
        removeTemps(*run, run->next);
    }
    // A worker still making photos removes its hidden files itself when it sees it stopped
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

void BomResizer::removeTemps(const Run &stopped, int from)
{
    for (int i = qMax(0, from); i < stopped.prepared.size(); ++i) {
        if (!stopped.prepared.at(i).temp.isEmpty())
            QFile::remove(stopped.prepared.at(i).temp);
    }
}

void BomResizer::start(const Job &job, QWidget *parent)
{
    if (run)
        return;
    run = std::make_shared<Run>();
    run->id = nextId++;
    run->job = job;
    run->encoder = encoder;
    run->fileIdentity = fileIdentity;
    run->prepared.resize(job.items.size());
    dialogParent = parent;

    const std::shared_ptr<Run> started = run;
    const QPointer<BomResizer> owner(this);
    runInBackground([started, owner]() {
        const int total = int(started->job.items.size());
        for (int i = 0; i < total; ++i) {
            if (started->cancelled.loadRelaxed())
                break;
            const Item &item = started->job.items.at(i);
            Run::Prepared &prepared = started->prepared[i];
            prepared.sourceIdentity = started->fileIdentity(item.source);
            QString error;
            const QByteArray data = started->encoder(item.source, item.output, &error);
            if (data.isEmpty()) {
                prepared.error = error.isEmpty() ? tr("This photo couldn't be read.") : error;
            } else if (!started->cancelled.loadRelaxed()) {
                // Hidden, beside the photo, so taking its place later is a rename on the same disk
                const QFileInfo source(item.source);
                QString pattern =
                        source.absoluteDir().filePath(QStringLiteral(".bom-resize-XXXXXX"));
                if (!item.suffix.isEmpty())
                    pattern += QLatin1Char('.') + item.suffix;
                QTemporaryFile file(pattern);
                file.setAutoRemove(false);
                if (!file.open()) {
                    prepared.error = file.errorString();
                } else if (file.write(data) != data.size() || !file.flush()) {
                    prepared.error = file.errorString();
                    file.close();
                    QFile::remove(file.fileName());
                } else {
                    file.close();
                    // Read and written by whoever could the photo
                    QFile::setPermissions(file.fileName(), source.permissions());
                    prepared.temp = file.fileName();
                }
            }
            const int done = i + 1;
            postToGui([owner, started, done, total]() {
                if (owner && owner->run == started)
                    emit owner->progressed(done, total);
            });
        }
        if (started->cancelled.loadRelaxed())
            removeTemps(*started);
        postToGui([owner, started]() {
            if (owner)
                owner->workerDone(started);
            else
                removeTemps(*started);
        });
    });
}

void BomResizer::cancel()
{
    if (!run)
        return;
    run->cancelled.storeRelaxed(1);
    // Asking whether to replace without the Trash: as if told not to
    if (run->askBox)
        run->askBox->reject();
}

void BomResizer::workerDone(const std::shared_ptr<Run> &doneRun)
{
    if (run != doneRun) {
        removeTemps(*doneRun);
        return;
    }
    if (run->cancelled.loadRelaxed()) {
        // Stopped: nothing changed, and nothing it made is left
        removeTemps(*run);
        run->result.cancelled = true;
        finish();
        return;
    }
    run->next = 0;
    apply();
}

void BomResizer::apply()
{
    Run &current = *run;
    if (!current.record) {
        current.record.reset(new Record);
        current.record->id = current.id;
    }
    const auto fail = [&current](const QString &name, const QString &reason) {
        current.result.failures << failureLine(name, reason);
        current.result.failedNames << name;
    };

    const int total = int(current.job.items.size());
    for (; current.next < total; ++current.next) {
        const Item &item = current.job.items.at(current.next);
        const Run::Prepared &prepared = current.prepared.at(current.next);
        const QString name = QFileInfo(item.source).fileName();
        if (prepared.temp.isEmpty()) {
            fail(name, prepared.error);
            continue;
        }

        if (!current.job.replaceOriginals) {
            // The copy takes the first of its names that is free
            const QDir folder = QFileInfo(item.source).absoluteDir();
            QString made;
            for (int number = 1; number < 10000 && made.isEmpty(); ++number) {
                const QString path = folder.filePath(
                        PhotoResize::copyFileName(item.baseName, item.suffix, number));
                const QFileInfo taken(path);
                if (taken.exists() || taken.isSymLink())
                    continue;
                if (QFile::rename(prepared.temp, path))
                    made = path;
                else if (!QFileInfo::exists(path))
                    break;
            }
            if (made.isEmpty()) {
                QFile::remove(prepared.temp);
                fail(name, tr("The copy couldn't be saved."));
                continue;
            }
            current.record->copies.append({ made, fileIdentity(made), item.source });
            current.result.done += 1;
            current.result.paths << made;
            current.result.sources << item.source;
            continue;
        }

        // Replacing: only the file that was made smaller, not one that took its place since
        const QString identityNow = fileIdentity(item.source);
        if (identityNow.isEmpty() || identityNow != prepared.sourceIdentity) {
            QFile::remove(prepared.temp);
            fail(name, tr("It changed while it was being made smaller, so it was left as it is."));
            continue;
        }

        if (current.withoutTrash) {
            if (!replaceFile(prepared.temp, item.source)) {
                QFile::remove(prepared.temp);
                fail(name, tr("The smaller photo couldn't take its place."));
                continue;
            }
            current.result.done += 1;
            current.result.paths << item.source;
            continue;
        }

        QVCocoaFunctions::TrashResult trashed;
        if (trash) {
            trashed = trash(item.source);
        } else {
            trashed.errorDescription = tr("There is no Trash here.");
        }
        if (!trashed.success) {
            // Where the Trash can't take it but it could go (a Synology Drive folder), ask first,
            // as deleting does
            if (!trashed.permissionDenied && QFile::exists(item.source)) {
                askWithoutTrash(name,
                                trashed.trashUnsupported
                                        ? tr("This location doesn't support the Trash.")
                                        : trashed.errorDescription);
                return;
            }
            QFile::remove(prepared.temp);
            fail(name, trashed.errorDescription);
            continue;
        }
        // The original is in the Trash: the smaller photo takes its name
        if (!QFile::rename(prepared.temp, item.source)) {
            if (!trashed.pathInTrash.isEmpty())
                QFile::rename(trashed.pathInTrash, item.source);
            QFile::remove(prepared.temp);
            fail(name, tr("The smaller photo couldn't take its place."));
            continue;
        }
        current.result.done += 1;
        current.result.paths << item.source;
        // Which item went to the Trash, so that only it ever comes back; unknown, no Undo for it
        const QString trashIdentity =
                trashed.pathInTrash.isEmpty() ? QString() : trashItemIdentity(trashed.pathInTrash);
        if (!trashIdentity.isEmpty()) {
            current.record->originals.append(
                    { item.source, fileIdentity(item.source), trashed.pathInTrash, trashIdentity });
        }
    }
    finish();
}

void BomResizer::askWithoutTrash(const QString &fileName, const QString &reason)
{
    Run &current = *run;
    int remaining = 0;
    for (int i = current.next; i < current.prepared.size(); ++i) {
        if (!current.prepared.at(i).temp.isEmpty())
            ++remaining;
    }
    QString text;
    QString question;
    if (remaining <= 1) {
        text = tr("%1 can't be moved to the Trash.").arg(fileName);
        question = tr("Replace it with the smaller photo anyway? The original will be gone, and "
                      "you can't undo this.");
    } else {
        text = tr("The originals can't be moved to the Trash.");
        question = tr("Replace %1 originals with smaller photos anyway? They will be gone, and you "
                      "can't undo this.")
                           .arg(remaining);
    }
    auto *box = new QMessageBox(QMessageBox::Warning, tr("Replace the Original"), text,
                                QMessageBox::NoButton, dialogParent);
    box->setInformativeText(reason.isEmpty() ? question
                                             : reason + QStringLiteral("\n\n") + question);
    auto *replaceButton = box->addButton(tr("Replace Anyway"), QMessageBox::DestructiveRole);
    auto *cancelButton = box->addButton(tr("Cancel"), QMessageBox::RejectRole);
    box->setDefaultButton(cancelButton);
    box->setEscapeButton(cancelButton);
    box->setAttribute(Qt::WA_DeleteOnClose);
    current.askBox = box;
    const std::shared_ptr<Run> asked = run;
    connect(box, &QMessageBox::finished, this, [this, box, replaceButton, asked]() {
        if (run != asked)
            return;
        run->askBox.clear();
        if (box->clickedButton() == replaceButton && !run->cancelled.loadRelaxed()) {
            // The rest go without the Trash; each is checked again before it is replaced
            run->withoutTrash = true;
            apply();
            return;
        }
        // Not replaced: what is left stays as it is
        removeTemps(*run, run->next);
        run->next = int(run->job.items.size());
        finish();
    });
    box->open();
}

void BomResizer::finish()
{
    const std::shared_ptr<Run> done = std::move(run);
    run.reset();
    Result result = done->result;
    result.id = done->id;
    result.replaced = done->job.replaceOriginals;
    if (done->record && (!done->record->copies.isEmpty() || !done->record->originals.isEmpty())) {
        lastRecord = std::move(done->record);
        result.undoable = true;
    }
    emit finished(result);
}

bool BomResizer::canUndo(quint64 id) const
{
    return lastRecord && lastRecord->id == id;
}

BomResizer::UndoResult BomResizer::undo(quint64 id)
{
    UndoResult result;
    if (!canUndo(id))
        return result;
    const std::unique_ptr<Record> record = std::move(lastRecord);

    // The copies it made, while each is still the file it made
    for (const Record::Copy &copy : record->copies) {
        const QString now = fileIdentity(copy.path);
        if (!now.isEmpty() && now == copy.identity && QFile::remove(copy.path)) {
            result.undone += 1;
            result.paths << copy.path;
            result.sources << copy.source;
        } else {
            result.left += 1;
        }
    }

    // The originals, while each is still the item it put in the Trash and the smaller photo is
    // still the one it put in its place
    for (const Record::Original &original : record->originals) {
        const QString inTrash = trashItemIdentity(original.pathInTrash);
        const QString now = fileIdentity(original.path);
        if (inTrash.isEmpty() || inTrash != original.trashIdentity || now.isEmpty()
            || now != original.identity) {
            result.left += 1;
            continue;
        }
        // The smaller photo steps aside, the original comes back, then the smaller one goes
        const QString aside = asideName(original.path);
        if (!QFile::rename(original.path, aside)) {
            result.left += 1;
            continue;
        }
        if (!QFile::rename(original.pathInTrash, original.path)) {
            QFile::rename(aside, original.path);
            result.left += 1;
            continue;
        }
        QFile::remove(aside);
        result.undone += 1;
        result.paths << original.path;
    }
    return result;
}

QString BomResizer::doneText(const Result &result)
{
    if (result.replaced) {
        if (result.done == 1) {
            //: The note after making a photo smaller in place of the original
            return tr("Resized");
        }
        //: The note after making several photos smaller in place of their originals
        return tr("Resized %1 Photos").arg(result.done);
    }
    if (result.done == 1) {
        //: The note after saving a smaller copy of a photo beside it
        return tr("Saved a Copy");
    }
    //: The note after saving smaller copies of several photos beside them
    return tr("Saved %1 Copies").arg(result.done);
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

QString BomResizer::failedText(const Result &result)
{
    if (result.failedNames.size() == 1)
        return tr("Couldn't resize %1.").arg(result.failedNames.constFirst());
    return tr("Couldn't resize %1 photos.").arg(result.failedNames.size());
}

void BomResizer::showFailures(const Result &result, QWidget *parent)
{
    if (result.failures.isEmpty())
        return;
    auto *box = new QMessageBox(QMessageBox::Warning, tr("Resize"), failedText(result),
                                QMessageBox::Ok, parent);
    // The first few, each with why
    QStringList lines = result.failures.mid(0, 8);
    if (result.failures.size() > lines.size())
        lines << QStringLiteral("…");
    box->setInformativeText(lines.join(QLatin1Char('\n')));
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->open();
}
