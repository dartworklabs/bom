#include "bomresizer.h"

#include "qvimagecore.h"

#include <QAbstractButton>
#include <QAtomicInt>
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImageReader>
#include <QMessageBox>
#include <QMutex>
#include <QPointer>
#include <QSet>
#include <QTemporaryFile>
#include <QThreadPool>
#include <QUuid>
#include <QVector>
#include <QWaitCondition>

#include <cerrno>
#include <cstdio>

#ifdef Q_OS_UNIX
#  include <fcntl.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif
#if defined Q_OS_LINUX
#  include <sys/syscall.h>
#endif
#ifdef Q_OS_WIN
#  include <windows.h>
#endif

namespace {

// Resize…'s threads: the window's reads and size estimates, the jobs and Undo. Never deleted: a
// pool's destructor waits for its work, and quitting must not wait for a read stuck on a cloud
// drive (stopForQuit waits a bounded time instead).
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

// What each resizer has under way, for quitting to wait on, and the hidden files this session made
// that haven't taken their names yet. Never deleted (work may end after everything else).
struct Activity
{
    QMutex mutex;
    QWaitCondition changed;
    // Photos (or Undo entries) under way, by resizer
    QHash<quint64, int> busy;
    // Resizers whose app is quitting, or all of them: nothing new starts, nothing is written
    QSet<quint64> quitting;
    bool allQuitting = false;
    // Hidden file → the resizer that made it and which file it was then
    QHash<QString, QPair<quint64, QString>> temps;
};

Activity &activity()
{
    static Activity *const shared = new Activity;
    return *shared;
}

// What finished work hands its answer to, on the GUI thread: made there before the first work
// starts and never deleted, so work that ends late always has somewhere to post to. As the app
// quits, every resizer's work stops (a window closed earlier may have left its job going).
QObject *guiReceiver()
{
    static QObject *const receiver = []() {
        auto *object = new QObject;
        if (QCoreApplication *app = QCoreApplication::instance()) {
            QObject::connect(app, &QCoreApplication::aboutToQuit, object, []() {
                quitting().storeRelaxed(1);
                BomResizer::stopAllForQuit();
            });
            QObject::connect(app, &QObject::destroyed, object,
                             []() { quitting().storeRelaxed(1); });
        }
        return object;
    }();
    return receiver;
}

quint64 newKey()
{
    static QAtomicInt next(1);
    return quint64(next.fetchAndAddRelaxed(1));
}

void beginWork(quint64 key)
{
    Activity &a = activity();
    const QMutexLocker lock(&a.mutex);
    a.busy[key] += 1;
}

void endWork(quint64 key)
{
    Activity &a = activity();
    const QMutexLocker lock(&a.mutex);
    a.busy[key] -= 1;
    a.changed.wakeAll();
}

bool isQuitting(quint64 key)
{
    Activity &a = activity();
    const QMutexLocker lock(&a.mutex);
    return a.allQuitting || a.quitting.contains(key);
}

// Waits, at most msec and without an event loop, for the photos (or Undo entries) under way of the
// resizers given (all of them for 0) to finish their steps, then removes the hidden files those
// made and still have, each while it is still the file it made
void waitAndClean(quint64 key, int msec)
{
    Activity &a = activity();
    const auto isMine = [key](quint64 other) { return key == 0 || other == key; };
    const QDeadlineTimer deadline(msec);
    const QMutexLocker lock(&a.mutex);
    const auto busy = [&a, &isMine]() {
        for (auto it = a.busy.constBegin(); it != a.busy.constEnd(); ++it) {
            if (isMine(it.key()) && it.value() > 0)
                return true;
        }
        return false;
    };
    while (busy()) {
        if (!a.changed.wait(&a.mutex, deadline))
            break;
    }
    for (auto it = a.temps.begin(); it != a.temps.end();) {
        if (!isMine(it.value().first)) {
            ++it;
            continue;
        }
        if (BomResizer::fileIdentity(it.key()) == it.value().second)
            QFile::remove(it.key());
        it = a.temps.erase(it);
    }
}

// A hidden file made now, as it is now
void holdTemp(quint64 key, const QString &path)
{
    const QString identity = BomResizer::fileIdentity(path);
    Activity &a = activity();
    const QMutexLocker lock(&a.mutex);
    a.temps.insert(path, qMakePair(key, identity));
}

// It took its name: nothing to clean
void releaseTemp(const QString &path)
{
    Activity &a = activity();
    const QMutexLocker lock(&a.mutex);
    a.temps.remove(path);
}

// Removes a hidden file this session made, while it is still the file it made
void dropTemp(const QString &path)
{
    Activity &a = activity();
    const QMutexLocker lock(&a.mutex);
    const auto held = a.temps.constFind(path);
    if (held == a.temps.constEnd())
        return;
    if (BomResizer::fileIdentity(path) == held.value().second)
        QFile::remove(path);
    a.temps.remove(path);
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

QString randomTag()
{
    return QUuid::createUuid().toString().mid(1, 8);
}

// A hidden name beside path, ".IMG_1.jpg.bom-resize-<what>-1a2b3c4d", that nothing has now
QString hiddenName(const QString &path, const QString &what)
{
    const QFileInfo info(path);
    for (int i = 0; i < 100; ++i) {
        const QString name = info.absoluteDir().filePath(
                QStringLiteral(".%1.bom-resize-%2-%3").arg(info.fileName(), what, randomTag()));
        if (!isTaken(name))
            return name;
    }
    return {};
}

QString failureLine(const QString &name, const QString &reason)
{
    return reason.isEmpty() ? name : QStringLiteral("%1: %2").arg(name, reason);
}

QString native(const QString &path)
{
    return QDir::toNativeSeparators(path);
}

QString changedText()
{
    //: Why Resize… left a photo as it was: it changed after the window read it
    return BomResizer::tr("It changed since Resize… read it, so it was left as it is.");
}

// Where something is that couldn't go back to its name
QString originalAtText(const QString &name, const QString &path)
{
    //: Where the original of a photo Resize… couldn't put back is now (a hidden name beside it, or
    //: the Trash)
    return BomResizer::tr("%1: its original is at %2").arg(name, native(path));
}

QString outputAtText(const QString &name, const QString &path)
{
    //: Where the smaller photo made by Resize… is now, when Undo couldn't put things back
    return BomResizer::tr("%1: its smaller photo is at %2").arg(name, native(path));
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
        // Where the original is (in the Trash, or under a hidden name beside its photo's), and
        // which file that is
        QString originalAt;
        QString originalIdentity;
        // The smaller photo put at the photo's name (empty when it never took it), which file it
        // is, and where it is now (set aside by an Undo that couldn't finish)
        QString output;
        QString outputIdentity;
        QString outputAt;
    };
    QVector<Copy> copies;
    QVector<Original> originals;

    bool isEmpty() const { return copies.isEmpty() && originals.isEmpty(); }
};

struct BomResizer::Run
{
    quint64 id = 0;
    quint64 key = 0;
    Job job;
    EncodeFunction encoder;
    TrashFunction trash;
    IdentityFunction identity;
    RenameFunction rename;
    bool metadataExpected = false;
    QPointer<BomResizer> owner;
    // Stop before the next photo
    QAtomicInt cancelled;

    // Written by the worker, read on the GUI thread once it is done
    Result result;
    std::shared_ptr<Record> record = std::make_shared<Record>();

    void fail(const QString &name, const QString &reason)
    {
        result.failures << failureLine(name, reason);
        result.failedNames << name;
    }
    // An original that stays away from its name, for Undo, and where it is
    void keepAside(const Record::Original &original)
    {
        record->originals.append(original);
        const QString name = QFileInfo(original.source).fileName();
        result.recovery << originalAtText(name, original.originalAt);
        if (!original.outputAt.isEmpty() && original.outputAt != original.output)
            result.recovery << outputAtText(name, original.outputAt);
    }
};

BomResizer::BomResizer(QObject *parent) : QObject(parent), key(newKey())
{
    qRegisterMetaType<BomResizer::Result>();
    qRegisterMetaType<BomResizer::UndoResult>();
    // Made here, on the GUI thread, before any work can post to it
    guiReceiver();
    encoder = &PhotoResize::encode;
    identity = &BomResizer::fileIdentity;
    rename = &BomResizer::exclusiveRename;
}

BomResizer::~BomResizer()
{
    // The photo under way finishes its steps on the worker, which stops after it
    if (run)
        run->cancelled.storeRelaxed(1);
}

void BomResizer::setEncoder(EncodeFunction function)
{
    encoder = function ? std::move(function) : EncodeFunction(&PhotoResize::encode);
}

void BomResizer::setTrash(TrashFunction function)
{
    trash = std::move(function);
}

void BomResizer::setIdentity(IdentityFunction function)
{
    identity = function ? std::move(function) : IdentityFunction(&BomResizer::fileIdentity);
}

void BomResizer::setRename(RenameFunction function)
{
    rename = function ? std::move(function) : RenameFunction(&BomResizer::exclusiveRename);
}

void BomResizer::setMetadataExpected(bool expected)
{
    metadataExpected = expected;
}

QString BomResizer::fileIdentity(const QString &path)
{
#ifdef Q_OS_UNIX
    struct stat st;
    if (::lstat(QFile::encodeName(path).constData(), &st) != 0 || S_ISDIR(st.st_mode))
        return {};
#  ifdef Q_OS_DARWIN
    const struct timespec &modified = st.st_mtimespec;
    const struct timespec &changed = st.st_ctimespec;
#  else
    const struct timespec &modified = st.st_mtim;
    const struct timespec &changed = st.st_ctim;
#  endif
    return QStringLiteral("%1:%2:%3:%4.%5|%6.%7")
            .arg(st.st_dev)
            .arg(st.st_ino)
            .arg(st.st_size)
            .arg(modified.tv_sec)
            .arg(modified.tv_nsec)
            .arg(changed.tv_sec)
            .arg(changed.tv_nsec);
#elif defined Q_OS_WIN
    // The volume, the file's ID (128 bits where the system has them), size and last write time,
    // as the image core reads them; Windows has no status change time to add
    const QVImageCore::FileVersion version = QVImageCore::getFileVersion(path);
    if (version.size < 0)
        return {};
    return QStringLiteral("%1:%2.%3:%4:%5|")
            .arg(version.device)
            .arg(version.inodeHigh)
            .arg(version.inode)
            .arg(version.size)
            .arg(version.modified);
#else
    const QFileInfo info(path);
    if (!info.isFile())
        return {};
    return QStringLiteral("%1:%2|").arg(info.size()).arg(info.lastModified().toMSecsSinceEpoch());
#endif
}

bool BomResizer::sameFile(const QString &first, const QString &second)
{
    if (first.isEmpty() || second.isEmpty())
        return false;
    return first.section(QLatin1Char('|'), 0, 0) == second.section(QLatin1Char('|'), 0, 0);
}

bool BomResizer::exclusiveRename(const QString &from, const QString &to)
{
#if defined Q_OS_DARWIN
    return ::renamex_np(QFile::encodeName(from).constData(), QFile::encodeName(to).constData(),
                        RENAME_EXCL)
            == 0;
#elif defined Q_OS_UNIX
    const QByteArray source = QFile::encodeName(from);
    const QByteArray target = QFile::encodeName(to);
#  if defined Q_OS_LINUX && defined SYS_renameat2
    if (::syscall(SYS_renameat2, AT_FDCWD, source.constData(), AT_FDCWD, target.constData(),
                  1 /* RENAME_NOREPLACE */)
        == 0)
        return true;
    if (errno != EINVAL && errno != ENOSYS)
        return false;
#  endif
    // A hard link refuses a name that is taken; then the old name goes
    if (::link(source.constData(), target.constData()) == 0) {
        ::unlink(source.constData());
        return true;
    }
    if (errno == EEXIST)
        return false;
    // A file system without hard links: checked, then renamed
    return !isTaken(to) && ::rename(source.constData(), target.constData()) == 0;
#elif defined Q_OS_WIN
    // Without MOVEFILE_REPLACE_EXISTING it refuses a name that is taken, and without
    // MOVEFILE_COPY_ALLOWED it never copies
    const QString source = native(QFileInfo(from).absoluteFilePath());
    const QString target = native(QFileInfo(to).absoluteFilePath());
    return ::MoveFileExW(reinterpret_cast<const wchar_t *>(source.utf16()),
                         reinterpret_cast<const wchar_t *>(target.utf16()), 0)
            != 0;
#else
    return !isTaken(to) && QFile::rename(from, to);
#endif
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
    run->key = key;
    run->job = job;
    run->encoder = encoder;
    run->trash = trash;
    run->identity = identity;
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

void BomResizer::stopForQuit(int msec)
{
    {
        Activity &a = activity();
        const QMutexLocker lock(&a.mutex);
        a.quitting.insert(key);
    }
    if (run)
        run->cancelled.storeRelaxed(1);
    // The photo (or Undo entry) under way finishes its steps; no event loop runs meanwhile
    waitAndClean(key, msec);
}

void BomResizer::stopAllForQuit(int msec)
{
    {
        Activity &a = activity();
        const QMutexLocker lock(&a.mutex);
        a.allQuitting = true;
    }
    waitAndClean(0, msec);
}

void BomResizer::work(const std::shared_ptr<Run> &run)
{
    const int total = int(run->job.items.size());
    for (int i = 0; i < total; ++i) {
        if (run->cancelled.loadRelaxed() || isQuitting(run->key)) {
            run->result.stopped = true;
            break;
        }
        beginWork(run->key);
        inPool([&run, i]() { makeSmaller(*run, run->job.items.at(i)); });
        endWork(run->key);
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
    const QString identityNow = run.identity(item.source);
    const QSize now = identityNow.isEmpty() ? QSize() : shownSize(item.source);
    if (identityNow.isEmpty() || identityNow != item.sourceIdentity || now != item.sourceSize) {
        run.fail(name, changedText());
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
    // Quitting: nothing has changed, and nothing is written now
    if (isQuitting(run.key))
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
    const QString temp = file.fileName();
    const bool written = file.write(data) == data.size() && file.flush();
    const QString writeError = file.errorString();
    file.close();
    if (!written) {
        // Made here, now, and nothing else has it: it goes
        QFile::remove(temp);
        run.fail(name, writeError);
        return;
    }
    // Read and written by whoever could the photo
    QFile::setPermissions(temp, source.permissions());
    holdTemp(run.key, temp);
    if (isQuitting(run.key)) {
        dropTemp(temp);
        return;
    }
    if (run.metadataExpected && !metadataKept) {
        //: A note after Resize…: this photo was saved without its date, place and camera
        run.result.notes << failureLine(
                name, tr("Saved without when and where it was taken, or the camera."));
    }

    // From here on the photo's steps run to their end, quitting or not
    if (run.job.replaceOriginals)
        replaceWith(run, item, temp);
    else
        saveCopy(run, item, temp);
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
        dropTemp(temp);
        run.fail(name, tr("The copy couldn't be saved."));
        return false;
    }
    releaseTemp(temp);
    run.record->copies.append({ made, run.identity(made), item.source });
    run.result.copies += 1;
    run.result.copyPaths << made;
    run.result.copySources << item.source;
    return true;
}

void BomResizer::replaceWith(Run &run, const Item &item, const QString &temp)
{
    const QFileInfo sourceInfo(item.source);
    const QString name = sourceInfo.fileName();
    const QDir folder = sourceInfo.absoluteDir();

    // The final name: the original's, or that name with its new extension (a.png made a JPEG is
    // a.jpg; "a (2).jpg" if that is taken)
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

    // 1. Still the photo the window read, to its status change time
    const QString before = run.identity(item.source);
    if (output.isEmpty() || before.isEmpty() || before != item.sourceIdentity) {
        dropTemp(temp);
        run.fail(name, changedText());
        return;
    }

    // 2. The original steps aside to a hidden name beside it, never over another file. A file
    //    that can't move (no permission) stays, and the smaller photo is a copy instead.
    QString backup;
    for (int attempt = 0; attempt < 20 && backup.isEmpty(); ++attempt) {
        const QString candidate = hiddenName(item.source, QStringLiteral("orig"));
        if (candidate.isEmpty())
            break;
        if (run.rename(item.source, candidate))
            backup = candidate;
        else if (!isTaken(candidate))
            break;
    }
    if (backup.isEmpty()) {
        saveCopy(run, item, temp);
        return;
    }
    const QString backupIdentity = run.identity(backup);
    if (!sameFile(backupIdentity, before)) {
        // Another file took the photo's name just before it moved: it goes back, untouched, and
        // this photo is left as it is
        dropTemp(temp);
        run.fail(name, changedText());
        if (isTaken(item.source) || !run.rename(backup, item.source))
            run.keepAside({ item.source, backup, backupIdentity, QString(), QString(), QString() });
        return;
    }

    // 3. The smaller photo takes the final name
    if (isTaken(output) || !run.rename(temp, output)) {
        // It can't: the original comes back to its name, and the smaller photo is a copy
        if (!isTaken(item.source) && run.rename(backup, item.source)) {
            saveCopy(run, item, temp);
            return;
        }
        // Nor can the original: it stays under its hidden name, said where, and Undo brings it
        // back once its name is free
        dropTemp(temp);
        run.keepAside({ item.source, backup, backupIdentity, QString(), QString(), QString() });
        //: Why Resize… couldn't replace a photo: its original, moved aside to a hidden name beside
        //: it, couldn't take its own name again (the message lists where it is)
        run.fail(name, tr("The original couldn't go back to its name. Undo puts it back."));
        return;
    }
    releaseTemp(temp);
    const QString outputIdentity = run.identity(output);

    // 4. Still the original under its hidden name: something else there (a sync client's file,
    //    say) never goes to the Trash. The smaller photo stays; Undo can put back what is there.
    const QString backupNow = run.identity(backup);
    if (!sameFile(backupNow, backupIdentity)) {
        run.keepAside({ item.source, backup, backupNow, output, outputIdentity, output });
        run.fail(name, changedText());
        return;
    }

    // 5. The original to the Trash
    QVCocoaFunctions::TrashResult trashed;
    if (run.trash)
        trashed = run.trash(backup);
    else
        trashed.errorDescription = tr("There is no Trash here.");
    if (!trashed.success) {
        // Everything back: the smaller photo off the final name (if it is still the one put
        // there), the original to its own; the smaller photo is a copy instead
        QString again;
        if (sameFile(run.identity(output), outputIdentity)) {
            const QString hidden = hiddenName(output, QStringLiteral("new"));
            if (!hidden.isEmpty() && run.rename(output, hidden)) {
                again = hidden;
                holdTemp(run.key, again);
            }
        }
        const bool nameFree = !isTaken(item.source);
        if (nameFree && run.rename(backup, item.source)) {
            if (!again.isEmpty()) {
                saveCopy(run, item, again);
            } else if (output != item.source && sameFile(run.identity(output), outputIdentity)) {
                // It stayed at its new name (a.jpg beside a.png): that is its copy
                run.record->copies.append({ output, run.identity(output), item.source });
                run.result.copies += 1;
                run.result.copyPaths << output;
                run.result.copySources << item.source;
            } else {
                // Another file is where the smaller photo was: the photo is as it was
                run.fail(name, changedText());
            }
            return;
        }
        // The original can't go back to its name: it stays under its hidden one, and the smaller
        // photo goes back to the final name (it holds the photo's place meanwhile)
        QString outputAt = output;
        if (!again.isEmpty()) {
            if (!isTaken(output) && run.rename(again, output))
                releaseTemp(again);
            else
                outputAt = again;
        }
        if (outputAt != output)
            releaseTemp(outputAt);
        run.keepAside({ item.source, backup, backupIdentity, output, outputIdentity, outputAt });
        //: Why Resize… couldn't replace a photo: the Trash refused its original, which couldn't
        //: take its own name again either (the message lists where it is)
        run.fail(name,
                 tr("The Trash couldn't take the original, and it couldn't go back to its name. "
                    "Undo puts it back."));
        return;
    }

    // 6. Which item it is in the Trash: the original, checked, so that only it ever comes back
    const QString trashIdentity =
            trashed.pathInTrash.isEmpty() ? QString() : run.identity(trashed.pathInTrash);
    run.result.replaced += 1;
    run.result.replacedSources << item.source;
    run.result.replacedOutputs << output;
    if (sameFile(trashIdentity, backupIdentity)) {
        run.record->originals.append({ item.source, trashed.pathInTrash, trashIdentity, output,
                                       outputIdentity, output });
        return;
    }
    // The Trash took it but can't say where (or another item is at the place it gave): the
    // smaller photo stays in its place, and the original is in the Trash for the user to find
    run.result.notes << failureLine(
            name,
            tr("The original went to the Trash, but which item it is there couldn't be told; "
               "look for it in the Trash."));
    if (!trashed.pathInTrash.isEmpty())
        run.result.recovery << originalAtText(name, trashed.pathInTrash);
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
    const IdentityFunction identityOf = identity;
    const RenameFunction renameFile = rename;
    const quint64 resizerKey = key;
    const QPointer<BomResizer> owner(this);
    runInBackground([record, identityOf, renameFile, resizerKey, owner]() {
        UndoResult result;
        // Whatever isn't undone stays, to try again; never dropped
        auto left = std::make_shared<Record>();
        const auto keep = [&result, &left](const Record::Original &original) {
            result.left += 1;
            left->originals.append(original);
            const QString name = QFileInfo(original.source).fileName();
            result.recovery << originalAtText(name, original.originalAt);
            if (!original.outputAt.isEmpty() && original.outputAt != original.output)
                result.recovery << outputAtText(name, original.outputAt);
        };
        inPool([&]() {
            // The copies it made, while each is still the file it made. One changed since (or
            // gone) is someone's own now, and stays as it is; one that couldn't be removed is
            // kept to try again.
            for (const Record::Copy &copy : record->copies) {
                beginWork(resizerKey);
                if (!sameFile(identityOf(copy.path), copy.identity)) {
                    result.left += 1;
                } else if (!isQuitting(resizerKey) && QFile::remove(copy.path)) {
                    result.undone += 1;
                    result.removedCopies << copy.path;
                    result.copySources << copy.source;
                } else {
                    result.left += 1;
                    left->copies.append(copy);
                }
                endWork(resizerKey);
            }

            // The originals, while each is still the file it left (in the Trash or under its
            // hidden name); the smaller photo goes only while it is still the one put there
            for (Record::Original original : record->originals) {
                if (isQuitting(resizerKey)) {
                    keep(original);
                    continue;
                }
                beginWork(resizerKey);
                if (!sameFile(identityOf(original.originalAt), original.originalIdentity)) {
                    // Gone from there, or another file there now: nothing to bring back yet
                    keep(original);
                    endWork(resizerKey);
                    continue;
                }
                const bool ownOutput = !original.outputAt.isEmpty()
                        && sameFile(identityOf(original.outputAt), original.outputIdentity);
                // The smaller photo steps aside from the photo's name
                if (ownOutput && original.outputAt == original.output) {
                    const QString aside = hiddenName(original.output, QStringLiteral("aside"));
                    if (aside.isEmpty() || !renameFile(original.output, aside)) {
                        keep(original);
                        endWork(resizerKey);
                        continue;
                    }
                    original.outputAt = aside;
                }
                if (isTaken(original.source) || !renameFile(original.originalAt, original.source)) {
                    // The original can't go back: the smaller photo back to its name too, and
                    // wherever each is, kept to try again
                    if (ownOutput && original.outputAt != original.output
                        && !isTaken(original.output)
                        && renameFile(original.outputAt, original.output))
                        original.outputAt = original.output;
                    keep(original);
                    endWork(resizerKey);
                    continue;
                }
                // Back: the smaller photo Bom made, set aside, goes
                if (ownOutput)
                    QFile::remove(original.outputAt);
                result.undone += 1;
                result.restoredSources << original.source;
                result.removedOutputs << (ownOutput ? original.output : QString());
                endWork(resizerKey);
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
    //: The action on the note after an Undo that couldn't put everything back yet
    return tr("Try Again");
}

QString BomResizer::failedText(const Result &result)
{
    if (result.failedNames.size() == 1)
        return tr("Couldn't resize %1.").arg(result.failedNames.constFirst());
    return tr("Couldn't resize %1 photos.").arg(result.failedNames.size());
}

QMessageBox *BomResizer::showDetails(const QString &text, const QStringList &lines, QWidget *parent)
{
    //: The title of the message after Resize… with photos it couldn't do, or put back
    auto *box = new QMessageBox(QMessageBox::Warning, tr("Resize"), text, QMessageBox::Ok, parent);
    // The first few in the message; past them, all of them, every place, in its details, open from
    // the start and scrolling (the paths can be selected and copied there)
    constexpr int Shown = 4;
    QStringList first = lines.mid(0, Shown);
    if (lines.size() > Shown) {
        first << QStringLiteral("…");
        box->setDetailedText(lines.join(QLatin1Char('\n')));
    }
    box->setInformativeText(first.join(QLatin1Char('\n')));
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->open();
    if (lines.size() > Shown) {
        const auto buttons = box->buttons();
        for (QAbstractButton *button : buttons) {
            // The details' own button, the only one of its role
            if (box->buttonRole(button) == QMessageBox::ActionRole)
                button->click();
        }
    }
    return box;
}

void BomResizer::showFailures(const Result &result, QWidget *parent)
{
    // Where things are first, then what it couldn't do, then what else to know
    QStringList lines = result.recovery + result.failures + result.notes;
    if (lines.isEmpty())
        return;
    QString text;
    if (!result.failedNames.isEmpty())
        text = failedText(result);
    else
        text = lines.takeFirst();
    QMessageBox *box = showDetails(text, lines, parent);
    if (result.failedNames.isEmpty() && result.recovery.isEmpty())
        box->setIcon(QMessageBox::Information);
}
