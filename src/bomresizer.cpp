#include "bomresizer.h"

#include "bomtrace.h"
#include "qvimagecore.h"

#include <QAbstractButton>
#include <QAtomicInt>
#include <QCoreApplication>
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
#if defined Q_OS_DARWIN
#  include <sys/mount.h>
#  include <sys/param.h>
#elif defined Q_OS_LINUX
#  include <sys/syscall.h>
#  include <sys/vfs.h>
#endif
#ifdef Q_OS_WIN
#  include <windows.h>
#endif

// What a job's Undo puts back: the copies it made and the originals it replaced, each by the
// identity it had (the smaller photo's: the file Bom wrote; the original's: the photo when its turn
// came) and where it is
struct BomResizeRecord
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
        // which file it is
        QString originalAt;
        QString originalIdentity;
        // The smaller photo put at the photo's name (empty when none is Bom's there), the file Bom
        // wrote, and where it is now (set aside by an Undo that couldn't finish)
        QString output;
        QString outputIdentity;
        QString outputAt;
    };
    QVector<Copy> copies;
    QVector<Original> originals;

    bool isEmpty() const { return copies.isEmpty() && originals.isEmpty(); }
};

namespace {

using FsStatus = BomResizer::FsStatus;

// Resize…'s threads: the window's reads and size estimates, the jobs and Undo. Never deleted: a
// pool's destructor waits for its work, and quitting must not wait for a read stuck on a cloud
// drive (quitting waits only for the steps that change files).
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

// The calls a job or Undo makes, as its resizer had them when it started
struct Calls
{
    BomResizer::IdentityFunction identity;
    BomResizer::FileSystem fs;
    quint64 key = 0;

    // Whether the file at path is the one of that identity (on FAT, by device, size and time)
    bool holds(const QString &path, const QString &expected) const
    {
        return BomResizer::sameFile(identity(path), expected,
                                    fs.stableIds(QFileInfo(path).absolutePath()));
    }
};

// What each resizer has under way, for quitting to wait on, and the hidden files this session made
// that haven't taken their names yet. Never deleted (work may end after everything else).
struct Activity
{
    QMutex mutex;
    QWaitCondition changed;
    // Photos (or Undo entries) whose steps are under way, by resizer
    QHash<quint64, int> busy;
    // Resizers whose app is quitting, or all of them: no new step starts
    QSet<quint64> quitting;
    bool allQuitting = false;
    // Hidden file → which file it was when made, and how to look at and remove it
    struct Held
    {
        QString identity;
        Calls calls;
    };
    QHash<QString, Held> temps;
};

Activity &activity()
{
    static Activity *const shared = new Activity;
    return *shared;
}

quint64 newKey()
{
    static QAtomicInt next(1);
    return quint64(next.fetchAndAddRelaxed(1));
}

// A photo's (or Undo entry's) steps begin, unless quitting has: then none does
bool beginStep(quint64 key)
{
    Activity &a = activity();
    const QMutexLocker lock(&a.mutex);
    if (a.allQuitting || a.quitting.contains(key))
        return false;
    a.busy[key] += 1;
    return true;
}

void endStep(quint64 key)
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

// A hidden file this session made, and the file it is
void holdTemp(const Calls &calls, const QString &path, const QString &identity)
{
    Activity &a = activity();
    const QMutexLocker lock(&a.mutex);
    a.temps.insert(path, { identity, calls });
}

// It took its name (or is kept for Undo): nothing to clean
void releaseTemp(const QString &path)
{
    Activity &a = activity();
    const QMutexLocker lock(&a.mutex);
    a.temps.remove(path);
}

// Removes a held hidden file while it is still the file made (no lock held meanwhile). Returns
// whether it is no longer held: gone, removed, or another file now (never removed); one that
// couldn't be removed stays held.
bool removeHeld(const QString &path, const Activity::Held &held)
{
    const QString now = held.calls.identity(path);
    bool done = true;
    if (!now.isEmpty() && held.calls.holds(path, held.identity))
        done = held.calls.fs.remove(path);
    if (done) {
        Activity &a = activity();
        const QMutexLocker lock(&a.mutex);
        a.temps.remove(path);
    }
    return done;
}

// Removes a hidden file this session made, while it is still the file it made
void dropTemp(const QString &path)
{
    Activity::Held held;
    {
        Activity &a = activity();
        const QMutexLocker lock(&a.mutex);
        const auto found = a.temps.constFind(path);
        if (found == a.temps.constEnd())
            return;
        held = found.value();
    }
    removeHeld(path, held);
}

// Waits, without an event loop and without a time limit, for the steps under way of the resizers
// given (all of them for 0) to finish, then removes the hidden files those made and still have,
// each while it is still the file made; one that can't be is tried once more, and logged
void waitAndClean(quint64 key)
{
    Activity &a = activity();
    const auto isMine = [key](quint64 other) { return key == 0 || other == key; };
    QList<QPair<QString, Activity::Held>> mine;
    {
        const QMutexLocker lock(&a.mutex);
        const auto busy = [&a, &isMine]() {
            for (auto it = a.busy.constBegin(); it != a.busy.constEnd(); ++it) {
                if (isMine(it.key()) && it.value() > 0)
                    return true;
            }
            return false;
        };
        while (busy())
            a.changed.wait(&a.mutex);
        for (auto it = a.temps.constBegin(); it != a.temps.constEnd(); ++it) {
            if (isMine(it.value().calls.key))
                mine.append(qMakePair(it.key(), it.value()));
        }
    }
    QStringList stuck;
    for (int round = 0; round < 2 && !mine.isEmpty(); ++round) {
        QList<QPair<QString, Activity::Held>> again;
        for (const auto &held : mine) {
            if (!removeHeld(held.first, held.second))
                again.append(held);
        }
        mine = again;
    }
    for (const auto &held : mine) {
        qWarning("Resize couldn't remove its hidden file %s",
                 qUtf8Printable(QDir::toNativeSeparators(held.first)));
    }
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

QString fileName(const QString &path)
{
    return QFileInfo(path).fileName();
}

QString changedText()
{
    //: Why Resize… left a photo as it was: it changed after the window read it
    return BomResizer::tr("It changed since Resize… read it, so it was left as it is.");
}

QString changingText()
{
    //: Why Resize… couldn't finish a photo: another app changed or moved one of its files while
    //: Resize… was working on it (the message lists what is where)
    return BomResizer::tr("It changed while Resize… was working on it.");
}

// Where something is that couldn't go back to its name, checked to be it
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

QString uncheckedAtText(const QString &name, const QString &path)
{
    //: A file Resize… found where it expected one of its own (the original or the smaller photo),
    //: but that isn't that file as far as Bom can tell: it is never treated as the photo's
    return BomResizer::tr("%1: a file Bom couldn't check is at %2").arg(name, native(path));
}

QString originalUnknownText(const QString &name)
{
    //: Resize… can't tell where the original of this photo is (another app moved or replaced it)
    return BomResizer::tr("%1: its original's location is unknown").arg(name);
}

QString lookInTrashText()
{
    return BomResizer::tr("The original went to the Trash, but which item it is there couldn't be "
                          "told; look for it in the Trash.");
}

QString nameTakenText()
{
    //: Why Undo couldn't put an original back: another file has the photo's name now
    return BomResizer::tr("Another file has its name now.");
}

QString trashElsewhereText()
{
    //: Why Undo couldn't put an original back: the Trash keeps it on another disk, from where Bom
    //: can't move it back; the Trash's own Put Back can
    return BomResizer::tr(
            "Bom can't move it back from where the Trash keeps it; put it back from the Trash.");
}

QString notMovedBackText()
{
    //: Why Undo couldn't put a photo back (no permission, say)
    return BomResizer::tr("It couldn't be moved back.");
}

QString notRemovedText()
{
    //: Why Undo couldn't remove a smaller copy it saved (no permission, say)
    return BomResizer::tr("It couldn't be removed.");
}

QString unsafeCopyText()
{
    //: Why Resize… saved a copy instead of replacing the original: this folder's disk (FAT, exFAT,
    //: some network disks) can't move a file without the risk of replacing another one
    return BomResizer::tr("Files can't be swapped safely in this folder, so a copy was saved.");
}

QString otherCopyText()
{
    //: Why Resize… saved a copy instead of replacing the original: the original couldn't be moved
    //: aside, or the smaller photo couldn't take its name (no permission, say)
    return BomResizer::tr("It couldn't take the original's place, so a copy was saved.");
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

#ifdef Q_OS_UNIX
QString statIdentity(const struct stat &st)
{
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
}
#endif

#ifdef Q_OS_UNIX
// Which file an open file is (the one written, whatever its name has since)
QString openFileIdentity(QFile &file)
{
    struct stat st;
    if (::fstat(file.handle(), &st) != 0 || S_ISDIR(st.st_mode))
        return {};
    return statIdentity(st);
}
#endif

#ifdef Q_OS_WIN
// The extended-length form of a path, as the image core reads files with, so that paths beyond
// MAX_PATH work too; one with a Win32 prefix (\\?\ or \\.\) as it is
std::wstring longPath(const QString &path)
{
    QString text = QDir::toNativeSeparators(path);
    if (!text.startsWith(QLatin1String("\\\\?\\")) && !text.startsWith(QLatin1String("\\\\.\\"))) {
        text = QDir::toNativeSeparators(QDir::cleanPath(QFileInfo(path).absoluteFilePath()));
        if (text.startsWith(QLatin1String("\\\\")))
            text = QLatin1String("\\\\?\\UNC\\") + text.mid(2);
        else
            text = QLatin1String("\\\\?\\") + text;
    }
    return text.toStdWString();
}
#endif

// The system's words for the last file system call that failed on this thread
QString &lastSystemError()
{
    thread_local QString text;
    return text;
}

#ifdef Q_OS_UNIX
FsStatus statusOf(int error)
{
    lastSystemError() = qt_error_string(error);
    if (error == EEXIST || error == ENOTEMPTY)
        return FsStatus::Taken;
    if (error == EXDEV)
        return FsStatus::CrossDevice;
    if (error == ENOTSUP || error == EOPNOTSUPP || error == EINVAL || error == ENOSYS)
        return FsStatus::Unsupported;
    return FsStatus::Failed;
}
#endif

FsStatus systemExclusiveRename(const QString &from, const QString &to)
{
#if defined Q_OS_DARWIN
    if (::renamex_np(QFile::encodeName(from).constData(), QFile::encodeName(to).constData(),
                     RENAME_EXCL)
        == 0)
        return FsStatus::Done;
    return statusOf(errno);
#elif defined Q_OS_LINUX && defined SYS_renameat2
    if (::syscall(SYS_renameat2, AT_FDCWD, QFile::encodeName(from).constData(), AT_FDCWD,
                  QFile::encodeName(to).constData(), 1 /* RENAME_NOREPLACE */)
        == 0)
        return FsStatus::Done;
    return statusOf(errno);
#elif defined Q_OS_WIN
    // Without MOVEFILE_REPLACE_EXISTING it refuses a name that is taken, and without
    // MOVEFILE_COPY_ALLOWED it never copies
    const std::wstring source = longPath(from);
    const std::wstring target = longPath(to);
    if (::MoveFileExW(source.c_str(), target.c_str(), 0))
        return FsStatus::Done;
    const DWORD error = ::GetLastError();
    lastSystemError() = qt_error_string(int(error));
    switch (error) {
    case ERROR_ALREADY_EXISTS:
    case ERROR_FILE_EXISTS:
        return FsStatus::Taken;
    case ERROR_NOT_SAME_DEVICE:
        return FsStatus::CrossDevice;
    default:
        return FsStatus::Failed;
    }
#else
    Q_UNUSED(from)
    Q_UNUSED(to)
    return FsStatus::Unsupported;
#endif
}

FsStatus systemHardLink(const QString &from, const QString &to)
{
#ifdef Q_OS_UNIX
    if (::link(QFile::encodeName(from).constData(), QFile::encodeName(to).constData()) == 0)
        return FsStatus::Done;
    const int error = errno;
    // vfat and others answer a hard link with EPERM
    if (error == EPERM || error == EMLINK)
        return FsStatus::Unsupported;
    return statusOf(error);
#else
    Q_UNUSED(from)
    Q_UNUSED(to)
    return FsStatus::Unsupported;
#endif
}

bool systemRename(const QString &from, const QString &to)
{
#ifdef Q_OS_UNIX
    return ::rename(QFile::encodeName(from).constData(), QFile::encodeName(to).constData()) == 0;
#else
    return QFile::rename(from, to);
#endif
}

// What a move did: nothing (the file is where it was), the file is at to now (checked), or the move
// went through but what is at to now couldn't be checked to be the file (counted as a move: the
// file isn't known to be at from either)
enum class Moved { No, Yes, Unverified };
// Which way a move goes: to a hidden name this transaction just made (unique, so only it could be
// there meanwhile), to a name people see, or to a copy's name where the volume may have no safe way
// (then a look right before and after)
enum class Way { ToHidden, ToVisible, ToVisibleLooking };

// Moves the file at from, of that identity, to to, never over another file: the system's exclusive
// rename where the volume has it; else to a hidden name a look and rename(2), and to a visible one
// a hard link (never over a file) then the hidden name's unlink. A link whose old name can't be
// unlinked is no move: the new name goes again while it still is the file (else both are left, as
// moved but unchecked). Every move ends with a look at to.
Moved moveFile(const Calls &calls, const QString &from, const QString &to, const QString &expected,
               Way way, FsStatus *why = nullptr)
{
    const auto answer = [why](Moved moved, FsStatus status) {
        if (why)
            *why = status;
        return moved;
    };
    const auto looked = [&]() {
        return calls.holds(to, expected) ? answer(Moved::Yes, FsStatus::Done)
                                         : answer(Moved::Unverified, FsStatus::Done);
    };

    FsStatus status = calls.fs.exclusiveRename(from, to);
    if (status == FsStatus::Done)
        return looked();
    if (status != FsStatus::Unsupported)
        return answer(Moved::No, status);

    if (way == Way::ToHidden) {
        if (isTaken(to))
            return answer(Moved::No, FsStatus::Taken);
        if (!calls.fs.rename(from, to))
            return answer(Moved::No, FsStatus::Failed);
        return looked();
    }
    status = calls.fs.hardLink(from, to);
    if (status == FsStatus::Done) {
        if (calls.fs.remove(from))
            return looked();
        if (calls.holds(to, expected) && calls.fs.remove(to))
            return answer(Moved::No, FsStatus::Failed);
        return answer(Moved::Unverified, FsStatus::Failed);
    }
    if (status != FsStatus::Unsupported || way != Way::ToVisibleLooking)
        return answer(Moved::No, status);
    // Neither (FAT, exFAT, some network volumes): a look right before and right after
    if (isTaken(to))
        return answer(Moved::No, FsStatus::Taken);
    if (!calls.fs.rename(from, to))
        return answer(Moved::No, FsStatus::Failed);
    return looked();
}

QString notMovedHereText()
{
    //: Why Resize… couldn't do a photo: a file couldn't be moved in the photo's folder, for a
    //: reason the system didn't give (when it gives one, that is shown instead)
    return BomResizer::tr("A file couldn't be moved in its folder.");
}

// Whether a file can be given a name people see here without ever replacing another file (the
// system's exclusive rename, or a hard link), checked on this transaction's own hidden file (temp,
// of that identity), which may end up under another hidden name (temp then says which). Only a
// volume that has neither is Unsafe; a call that fails otherwise (no permission, the hidden file
// gone, a path the system refuses) is Failed, with the system's words in why.
enum class Safety { Safe, Unsafe, Failed };
Safety canMoveSafely(const Calls &calls, QString &temp, const QString &written, QString *why)
{
    const auto failed = [why]() {
        *why = lastSystemError().isEmpty() ? notMovedHereText() : lastSystemError();
        return Safety::Failed;
    };
    lastSystemError().clear();
    const QString probe = hiddenName(temp, QStringLiteral("probe"));
    if (probe.isEmpty())
        return failed();
    switch (calls.fs.exclusiveRename(temp, probe)) {
    case FsStatus::Done:
        if (calls.fs.exclusiveRename(probe, temp) != FsStatus::Done) {
            releaseTemp(temp);
            temp = probe;
            holdTemp(calls, temp, written);
        }
        return Safety::Safe;
    case FsStatus::Taken:
        return Safety::Safe;
    case FsStatus::Unsupported:
        break;
    default:
        return failed();
    }
    lastSystemError().clear();
    switch (calls.fs.hardLink(temp, probe)) {
    case FsStatus::Done:
        // Another name of the same hidden file: removed now, or when the app quits
        if (!calls.fs.remove(probe))
            holdTemp(calls, probe, written);
        return Safety::Safe;
    case FsStatus::Taken:
        return Safety::Safe;
    case FsStatus::Unsupported:
        return Safety::Unsafe;
    default:
        return failed();
    }
}

// What is left of an original, kept to try again, and where it is (checked, or can't be told)
void keepOriginal(const BomResizeRecord::Original &original, bool checked,
                  BomResizer::UndoResult &result, BomResizeRecord &left)
{
    result.left += 1;
    left.originals.append(original);
    const QString name = fileName(original.source);
    result.recovery << (checked ? originalAtText(name, original.originalAt)
                                : originalUnknownText(name));
    if (!original.outputAt.isEmpty() && original.outputAt != original.output)
        result.recovery << outputAtText(name, original.outputAt);
}

// Puts one original back: only the file it left, from where it left it, and only over nothing;
// the smaller photo Bom wrote steps aside first, and comes back if the original can't
void undoOriginal(BomResizeRecord::Original original, const Calls &calls,
                  BomResizer::UndoResult &result, BomResizeRecord &left)
{
    const QString name = fileName(original.source);
    if (!calls.holds(original.originalAt, original.originalIdentity)) {
        // Gone from there, or another file there now: nothing to bring back
        if (!calls.identity(original.originalAt).isEmpty())
            result.recovery << uncheckedAtText(name, original.originalAt);
        keepOriginal(original, false, result, left);
        return;
    }
    bool ownOutput =
            !original.outputAt.isEmpty() && calls.holds(original.outputAt, original.outputIdentity);
    if (ownOutput && original.outputAt == original.output) {
        const QString aside = hiddenName(original.output, QStringLiteral("aside"));
        const Moved moved = aside.isEmpty()
                ? Moved::No
                : moveFile(calls, original.output, aside, original.outputIdentity, Way::ToHidden);
        if (moved == Moved::No) {
            result.failures << failureLine(name, notMovedBackText());
            keepOriginal(original, true, result, left);
            return;
        }
        if (moved == Moved::Unverified) {
            // It left the photo's name, but what has the hidden one couldn't be checked: not Bom's
            result.recovery << uncheckedAtText(name, aside);
            original.output.clear();
            original.outputIdentity.clear();
            original.outputAt.clear();
            ownOutput = false;
        } else {
            original.outputAt = aside;
        }
    }

    FsStatus why = FsStatus::Failed;
    const Moved back = moveFile(calls, original.originalAt, original.source,
                                original.originalIdentity, Way::ToVisible, &why);
    if (back == Moved::Yes) {
        // The smaller photo, set aside, goes (only while it is still the one Bom wrote)
        if (ownOutput && calls.holds(original.outputAt, original.outputIdentity)
            && !calls.fs.remove(original.outputAt))
            holdTemp(calls, original.outputAt, original.outputIdentity);
        result.undone += 1;
        result.restoredSources << original.source;
        result.removedOutputs << (ownOutput ? original.output : QString());
        return;
    }
    if (back == Moved::Unverified) {
        // It left, but what has the photo's name couldn't be checked to be it
        result.recovery << uncheckedAtText(name, original.source);
        keepOriginal(original, false, result, left);
        return;
    }
    // It can't go back: the smaller photo back to the photo's name too
    if (ownOutput && !original.output.isEmpty() && original.outputAt != original.output) {
        const Moved home = moveFile(calls, original.outputAt, original.output,
                                    original.outputIdentity, Way::ToVisible);
        if (home == Moved::Yes) {
            original.outputAt = original.output;
        } else if (home == Moved::Unverified) {
            result.recovery << uncheckedAtText(name, original.output);
            original.output.clear();
            original.outputIdentity.clear();
            original.outputAt.clear();
        }
    }
    const QString reason = why == FsStatus::Taken ? nameTakenText()
            : why == FsStatus::CrossDevice        ? trashElsewhereText()
                                                  : notMovedBackText();
    result.failures << failureLine(name, reason);
    keepOriginal(original, true, result, left);
}

// A job's Undo, entry by entry: none starts once the app quits (what is left stays in the record)
void undoEntries(const BomResizeRecord &record, const Calls &calls, BomResizer::UndoResult &result,
                 BomResizeRecord &left)
{
    bool stopped = false;
    const auto begin = [&stopped, &calls]() {
        if (!stopped && !beginStep(calls.key))
            stopped = true;
        return !stopped;
    };
    for (const BomResizeRecord::Copy &copy : record.copies) {
        if (!begin()) {
            result.left += 1;
            left.copies.append(copy);
            continue;
        }
        if (!calls.holds(copy.path, copy.identity)) {
            // Changed since (or gone): someone's own now, and stays
            result.left += 1;
        } else if (calls.fs.remove(copy.path)) {
            result.undone += 1;
            result.removedCopies << copy.path;
            result.copySources << copy.source;
        } else {
            result.left += 1;
            left.copies.append(copy);
            result.failures << failureLine(fileName(copy.path), notRemovedText());
        }
        endStep(calls.key);
    }
    for (const BomResizeRecord::Original &original : record.originals) {
        if (!begin()) {
            keepOriginal(original, true, result, left);
            continue;
        }
        undoOriginal(original, calls, result, left);
        endStep(calls.key);
    }
}

} // namespace

struct BomResizer::Run
{
    quint64 id = 0;
    quint64 key = 0;
    Job job;
    EncodeFunction encoder;
    TrashFunction trash;
    Calls calls;
    bool metadataExpected = false;
    QPointer<BomResizer> owner;
    // Stop before the next photo
    QAtomicInt cancelled;
    // Folders where a file can take a visible name without the risk of replacing another
    QHash<QString, bool> safeFolders;

    // Written by the worker, read on the GUI thread once it is done
    Result result;
    std::shared_ptr<BomResizeRecord> record = std::make_shared<BomResizeRecord>();

    void fail(const QString &name, const QString &reason)
    {
        result.failures << failureLine(name, reason);
        result.failedNames << name;
    }
    // An original that stays away from its name, checked to be it there, for Undo, and where
    void keepAside(const BomResizeRecord::Original &original)
    {
        record->originals.append(original);
        const QString name = fileName(original.source);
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
    fileSystem = systemFileSystem();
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

void BomResizer::setFileSystem(const FileSystem &calls)
{
    const FileSystem system = systemFileSystem();
    fileSystem.exclusiveRename =
            calls.exclusiveRename ? calls.exclusiveRename : system.exclusiveRename;
    fileSystem.hardLink = calls.hardLink ? calls.hardLink : system.hardLink;
    fileSystem.rename = calls.rename ? calls.rename : system.rename;
    fileSystem.remove = calls.remove ? calls.remove : system.remove;
    fileSystem.stableIds = calls.stableIds ? calls.stableIds : system.stableIds;
}

void BomResizer::setRename(RenameFunction function)
{
    if (!function) {
        fileSystem.exclusiveRename = systemFileSystem().exclusiveRename;
        return;
    }
    fileSystem.exclusiveRename = [function](const QString &from, const QString &to) {
        if (function(from, to))
            return FsStatus::Done;
        return isTaken(to) ? FsStatus::Taken : FsStatus::Failed;
    };
}

void BomResizer::setMetadataExpected(bool expected)
{
    metadataExpected = expected;
}

BomResizer::FileSystem BomResizer::systemFileSystem()
{
    FileSystem calls;
    calls.exclusiveRename = &systemExclusiveRename;
    calls.hardLink = &systemHardLink;
    calls.rename = &systemRename;
    calls.remove = [](const QString &path) { return QFile::remove(path); };
    calls.stableIds = &BomResizer::hasStableFileIds;
    return calls;
}

QString BomResizer::fileIdentity(const QString &path)
{
#ifdef Q_OS_UNIX
    struct stat st;
    if (::lstat(QFile::encodeName(path).constData(), &st) != 0 || S_ISDIR(st.st_mode))
        return {};
    return statIdentity(st);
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

bool BomResizer::sameFile(const QString &first, const QString &second, bool stableIds)
{
    if (first.isEmpty() || second.isEmpty())
        return false;
    const QString one = first.section(QLatin1Char('|'), 0, 0);
    const QString other = second.section(QLatin1Char('|'), 0, 0);
    if (stableIds)
        return one == other;
    // Device, size and modification time: FAT gives a renamed file another number
    const QStringList a = one.split(QLatin1Char(':'));
    const QStringList b = other.split(QLatin1Char(':'));
    if (a.size() != 4 || b.size() != 4)
        return one == other;
    return a.at(0) == b.at(0) && a.at(2) == b.at(2) && a.at(3) == b.at(3);
}

QString BomResizer::writeHiddenFile(const QString &beside, const QString &suffix,
                                    const QByteArray &data, QFile::Permissions permissions,
                                    QString *path, QString *error)
{
    QString pattern =
            QFileInfo(beside).absoluteDir().filePath(QStringLiteral(".bom-resize-XXXXXX"));
    if (!suffix.isEmpty())
        pattern += QLatin1Char('.') + suffix;
    QTemporaryFile file(pattern);
    file.setAutoRemove(false);
    if (!file.open()) {
        if (error)
            *error = file.errorString();
        return {};
    }
    if (path)
        *path = file.fileName();
    const bool wrote = file.write(data) == data.size() && file.flush();
    file.setPermissions(permissions);
    QString written;
#ifdef Q_OS_UNIX
    // From the open file: the one written, whatever has its name later
    if (wrote)
        written = openFileIdentity(file);
#endif
    const QString writeError = file.errorString();
    file.close();
#ifndef Q_OS_UNIX
    // Windows sets the last write time once the handle that wrote is cleaned up: read it from the
    // name after closing (Bom's own hidden names are outside what it guards against, spec §6.8)
    if (wrote)
        written = fileIdentity(file.fileName());
#endif
    if (written.isEmpty() && error)
        *error = writeError;
    return written;
}

bool BomResizer::exclusiveRename(const QString &from, const QString &to)
{
    return systemExclusiveRename(from, to) == FsStatus::Done;
}

bool BomResizer::hasStableFileIds(const QString &folder)
{
#if defined Q_OS_DARWIN || defined Q_OS_LINUX
    struct statfs volume;
    if (::statfs(QFile::encodeName(folder).constData(), &volume) != 0)
        return true;
#  ifdef Q_OS_DARWIN
    const QByteArray type(volume.f_fstypename);
    return type != "msdos" && type != "exfat";
#  else
    // MSDOS_SUPER_MAGIC (vfat, msdos) and EXFAT_SUPER_MAGIC
    return volume.f_type != 0x4d44 && volume.f_type != 0x2011BAB0;
#  endif
#elif defined Q_OS_WIN
    const std::wstring path = longPath(folder);
    wchar_t root[MAX_PATH + 1] = {};
    wchar_t type[MAX_PATH + 1] = {};
    if (!::GetVolumePathNameW(path.c_str(), root, MAX_PATH + 1)
        || !::GetVolumeInformationW(root, nullptr, 0, nullptr, nullptr, nullptr, type,
                                    MAX_PATH + 1))
        return true;
    const QString name = QString::fromWCharArray(type);
    return !name.startsWith(QLatin1String("FAT"), Qt::CaseInsensitive)
            && name.compare(QLatin1String("exFAT"), Qt::CaseInsensitive) != 0;
#else
    Q_UNUSED(folder)
    return true;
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
    run->calls = { identity, fileSystem, key };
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
    {
        Activity &a = activity();
        const QMutexLocker lock(&a.mutex);
        a.quitting.insert(key);
    }
    if (run)
        run->cancelled.storeRelaxed(1);
    waitAndClean(key);
}

void BomResizer::stopAllForQuit()
{
    {
        Activity &a = activity();
        const QMutexLocker lock(&a.mutex);
        a.allQuitting = true;
    }
    waitAndClean(0);
}

void BomResizer::work(const std::shared_ptr<Run> &run)
{
    const int total = int(run->job.items.size());
    for (int i = 0; i < total; ++i) {
        if (run->cancelled.loadRelaxed() || isQuitting(run->key)) {
            run->result.stopped = true;
            break;
        }
        inPool([&run, i]() { makeSmaller(*run, run->job.items.at(i)); });
        if (run->result.stopped)
            break;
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
    const QString name = fileName(item.source);

    // Only the photo the window read, at the size it read: one that changed since may be another
    // photo, or one the choice would make larger
    const QString identityNow = run.calls.identity(item.source);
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

    // From here on files change: steps quitting waits for, all of them, and none starts once the
    // app quits (nothing has changed yet then)
    if (!beginStep(run.key)) {
        run.result.stopped = true;
        return;
    }
    const auto place = [&]() {
        // Hidden, beside the photo, so taking its name is a rename on the same disk; read and
        // written by whoever could the photo
        QString temp;
        QString writeError;
        const QString written =
                writeHiddenFile(item.source, item.suffix, data,
                                QFileInfo(item.source).permissions(), &temp, &writeError);
        if (temp.isEmpty()) {
            run.fail(name, writeError);
            return;
        }
        holdTemp(run.calls, temp, written.isEmpty() ? fileIdentity(temp) : written);
        if (written.isEmpty()) {
            dropTemp(temp);
            run.fail(name, writeError.isEmpty() ? tr("The copy couldn't be saved.") : writeError);
            return;
        }
        if (run.metadataExpected && !metadataKept) {
            //: A note after Resize…: this photo was saved without its date, place and camera
            run.result.notes << failureLine(
                    name, tr("Saved without when and where it was taken, or the camera."));
        }
        if (run.job.replaceOriginals)
            replaceWith(run, item, temp, written);
        else
            saveCopy(run, item, temp, written, CopyReason::Asked);
    };
    place();
    endStep(run.key);
}

bool BomResizer::saveCopy(Run &run, const Item &item, const QString &temp, const QString &written,
                          CopyReason reason)
{
    const QString name = fileName(item.source);
    const QDir folder = QFileInfo(item.source).absoluteDir();
    QString made;
    for (int number = 1; number < 10000 && made.isEmpty(); ++number) {
        const QString path =
                folder.filePath(PhotoResize::copyFileName(item.baseName, item.suffix, number));
        if (isTaken(path))
            continue;
        FsStatus why = FsStatus::Failed;
        const Moved moved = moveFile(run.calls, temp, path, written, Way::ToVisibleLooking, &why);
        if (moved == Moved::Yes) {
            made = path;
        } else if (moved == Moved::Unverified) {
            // What has the copy's name couldn't be checked to be the smaller photo: never given
            // as its copy
            run.result.recovery << uncheckedAtText(name, path);
            run.fail(name, changingText());
            return false;
        } else if (why != FsStatus::Taken) {
            break;
        }
    }
    if (made.isEmpty()) {
        dropTemp(temp);
        run.fail(name, tr("The copy couldn't be saved."));
        return false;
    }
    releaseTemp(temp);
    run.record->copies.append({ made, written, item.source });
    run.result.copies += 1;
    run.result.copyPaths << made;
    run.result.copySources << item.source;
    if (reason == CopyReason::Trash)
        run.result.trashCopies += 1;
    else if (reason == CopyReason::Unsafe)
        run.result.notes << failureLine(name, unsafeCopyText());
    else if (reason == CopyReason::Other)
        run.result.notes << failureLine(name, otherCopyText());
    return true;
}

void BomResizer::replaceWith(Run &run, const Item &item, QString temp, const QString &written)
{
    const QFileInfo sourceInfo(item.source);
    const QString name = sourceInfo.fileName();
    const QString folderPath = sourceInfo.absolutePath();
    const QDir folder(folderPath);
    const Calls &calls = run.calls;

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

    // 1. Whether a file can take a visible name here without the risk of replacing another (once
    //    per folder, on Bom's own hidden file); before the original is looked at, so that nothing
    //    comes between that look and its move. Another failure is this photo's, with its reason.
    bool safe = false;
    const auto known = run.safeFolders.constFind(folderPath);
    if (known != run.safeFolders.constEnd()) {
        safe = known.value();
    } else {
        QString why;
        const Safety safety = canMoveSafely(calls, temp, written, &why);
        if (safety == Safety::Failed) {
            dropTemp(temp);
            run.fail(name, why);
            return;
        }
        safe = safety == Safety::Safe;
        run.safeFolders.insert(folderPath, safe);
    }

    // 2. Still the photo the window read, to its status change time. From here on this identity
    //    alone is the original, all through.
    const QString original = calls.identity(item.source);
    if (output.isEmpty() || original.isEmpty() || original != item.sourceIdentity) {
        dropTemp(temp);
        run.fail(name, changedText());
        return;
    }
    // Where files can't be swapped safely, a copy, and the original stays as it is
    if (!safe) {
        saveCopy(run, item, temp, written, CopyReason::Unsafe);
        return;
    }

    // The original back to its name from its hidden one: only while that still is it. Says where
    // things are when it can't.
    enum class Back { Done, Kept, Unknown };
    const auto putBack = [&](const QString &backup) {
        if (!calls.holds(backup, original)) {
            run.result.recovery << uncheckedAtText(name, backup) << originalUnknownText(name);
            return Back::Unknown;
        }
        const Moved moved = moveFile(calls, backup, item.source, original, Way::ToVisible);
        if (moved == Moved::Yes)
            return Back::Done;
        if (moved == Moved::Unverified) {
            run.result.recovery << uncheckedAtText(name, item.source) << originalUnknownText(name);
            return Back::Unknown;
        }
        return Back::Kept;
    };

    // 3. The original steps aside to a hidden name beside it. One that can't move (no
    //    permission) stays, and the smaller photo is a copy instead.
    QString backup;
    Moved aside = Moved::No;
    for (int attempt = 0; attempt < 20 && backup.isEmpty(); ++attempt) {
        const QString candidate = hiddenName(item.source, QStringLiteral("orig"));
        if (candidate.isEmpty())
            break;
        FsStatus why = FsStatus::Failed;
        aside = moveFile(calls, item.source, candidate, original, Way::ToHidden, &why);
        if (aside != Moved::No)
            backup = candidate;
        else if (why != FsStatus::Taken)
            break;
    }
    if (aside == Moved::No) {
        saveCopy(run, item, temp, written, CopyReason::Other);
        return;
    }
    if (aside == Moved::Unverified) {
        // It left its name, but the file under the hidden one isn't it: another app stepped in
        dropTemp(temp);
        run.fail(name, changingText());
        run.result.recovery << uncheckedAtText(name, backup) << originalUnknownText(name);
        return;
    }

    // 4. The smaller photo takes the final name, checked to be the file written
    const Moved placed = moveFile(calls, temp, output, written, Way::ToVisible);
    if (placed == Moved::Yes)
        releaseTemp(temp);
    if (placed == Moved::Unverified) {
        // What has the final name couldn't be checked to be the smaller photo: never taken for it.
        // The original goes back to its name if that is free, or stays aside.
        run.fail(name, changingText());
        run.result.recovery << uncheckedAtText(name, output);
        if (putBack(backup) == Back::Kept)
            run.keepAside({ item.source, backup, original, QString(), QString(), QString() });
        return;
    }
    if (placed == Moved::No) {
        // It can't: the original goes back to its name, and the smaller photo is a copy
        const Back back = putBack(backup);
        if (back == Back::Done) {
            saveCopy(run, item, temp, written, CopyReason::Other);
            return;
        }
        dropTemp(temp);
        if (back == Back::Kept) {
            // It stays under its hidden name, said where, and Undo brings it back once its name is
            // free
            run.keepAside({ item.source, backup, original, QString(), QString(), QString() });
            //: Why Resize… couldn't replace a photo: its original, moved aside to a hidden name
            //: beside it, couldn't take its own name again (the message lists where it is)
            run.fail(name, tr("The original couldn't go back to its name. Undo puts it back."));
        } else {
            run.fail(name, changingText());
        }
        return;
    }

    // 5. Still the original under its hidden name: something else there (a sync client's file,
    //    say) never goes to the Trash and is never taken for the original. The smaller photo
    //    keeps the photo's place, said where.
    if (!calls.holds(backup, original)) {
        run.fail(name, changingText());
        run.result.recovery << uncheckedAtText(name, backup) << originalUnknownText(name);
        if (calls.holds(output, written))
            run.result.recovery << outputAtText(name, output);
        return;
    }

    // 6. The original to the Trash
    QVCocoaFunctions::TrashResult trashed;
    if (run.trash)
        trashed = run.trash(backup);
    else
        trashed.errorDescription = tr("There is no Trash here.");
    if (!trashed.success) {
        // Everything back: the smaller photo off the final name (only while it is the one
        // written), the original to its own (only while it is it); the smaller photo is a copy
        QString again;
        if (calls.holds(output, written)) {
            const QString hidden = hiddenName(output, QStringLiteral("new"));
            const Moved off = hidden.isEmpty()
                    ? Moved::No
                    : moveFile(calls, output, hidden, written, Way::ToHidden);
            if (off == Moved::Yes) {
                again = hidden;
                holdTemp(calls, again, written);
            } else if (off == Moved::Unverified) {
                run.result.recovery << uncheckedAtText(name, hidden);
            }
        }
        const Back back = putBack(backup);
        if (back == Back::Done) {
            if (!again.isEmpty()) {
                saveCopy(run, item, again, written, CopyReason::Trash);
            } else if (output != item.source && calls.holds(output, written)) {
                // It stayed at its new name (a.jpg beside a.png): that is its copy
                run.record->copies.append({ output, written, item.source });
                run.result.copies += 1;
                run.result.trashCopies += 1;
                run.result.copyPaths << output;
                run.result.copySources << item.source;
            } else {
                // Another file is where the smaller photo was: the photo is as it was
                run.fail(name, changingText());
            }
            return;
        }
        // The original can't go back to its name: the smaller photo goes back to the final name
        // (it holds the photo's place meanwhile)
        QString outputAt = output;
        if (!again.isEmpty()) {
            const Moved home = moveFile(calls, again, output, written, Way::ToVisible);
            if (home == Moved::Yes) {
                releaseTemp(again);
            } else if (home == Moved::Unverified) {
                releaseTemp(again);
                run.result.recovery << uncheckedAtText(name, output);
                outputAt.clear();
            } else {
                // Kept where it is, for Undo
                releaseTemp(again);
                outputAt = again;
            }
        } else if (!calls.holds(output, written)) {
            outputAt.clear();
        }
        if (back == Back::Kept) {
            run.keepAside({ item.source, backup, original, outputAt.isEmpty() ? QString() : output,
                            outputAt.isEmpty() ? QString() : written, outputAt });
            //: Why Resize… couldn't replace a photo: the Trash refused its original, which couldn't
            //: take its own name again either (the message lists where it is)
            run.fail(
                    name,
                    tr("The Trash couldn't take the original, and it couldn't go back to its name. "
                       "Undo puts it back."));
        } else {
            // The original's place is unknown: where the smaller photo is, checked, wherever it is
            run.fail(name, changingText());
            if (!outputAt.isEmpty())
                run.result.recovery << outputAtText(name, outputAt);
        }
        return;
    }

    // 7. Which item it is in the Trash: the original, checked, so that only it ever comes back
    run.result.replaced += 1;
    run.result.replacedSources << item.source;
    run.result.replacedOutputs << output;
    if (!trashed.pathInTrash.isEmpty() && calls.holds(trashed.pathInTrash, original)) {
        run.record->originals.append(
                { item.source, trashed.pathInTrash, original, output, written, output });
        return;
    }
    // The Trash took it but can't say where, or what is at the place it gave can't be checked to
    // be it: the smaller photo stays in its place, the original is in the Trash for the person to
    // find, and no Undo
    run.result.notes << failureLine(name, lookInTrashText());
    if (!trashed.pathInTrash.isEmpty())
        run.result.recovery << uncheckedAtText(name, trashed.pathInTrash);
}

void BomResizer::finish(const std::shared_ptr<Run> &doneRun)
{
    if (run != doneRun)
        return;
    run.reset();
    Result result = doneRun->result;
    result.id = doneRun->id;
    if (!doneRun->record->isEmpty()) {
        records.append(doneRun->record);
        result.undoable = true;
    }
    BOM_TRACE("resizer finished: emitting (copies=" << result.copies
                                                    << " replaced=" << result.replaced << ")");
    emit finished(result);
    BOM_TRACE("resizer finished: emitted");
}

bool BomResizer::canUndo(quint64 id) const
{
    if (undoing)
        return false;
    for (const std::shared_ptr<BomResizeRecord> &record : records) {
        if (record->id == id)
            return true;
    }
    return false;
}

void BomResizer::undo(quint64 id)
{
    if (!canUndo(id))
        return;
    std::shared_ptr<BomResizeRecord> record;
    for (int i = 0; i < records.size(); ++i) {
        if (records.at(i)->id == id) {
            record = records.takeAt(i);
            break;
        }
    }
    undoing = true;
    const Calls calls{ identity, fileSystem, key };
    const QPointer<BomResizer> owner(this);
    runInBackground([record, calls, owner]() {
        UndoResult result;
        // Whatever isn't undone stays, to try again; never dropped
        auto left = std::make_shared<BomResizeRecord>();
        inPool([&]() { undoEntries(*record, calls, result, *left); });
        postToGui([owner, result, left]() mutable {
            if (!owner)
                return;
            owner->undoing = false;
            if (!left->isEmpty()) {
                left->id = owner->nextId++;
                owner->records.append(left);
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
        if (result.trashCopies == result.copies) {
            if (result.copies == 1) {
                //: The note when the Trash couldn't take the original, so a smaller copy was saved
                //: beside it instead (nothing is replaced for good)
                return tr("Couldn't use the Trash, so saved a copy");
            }
            //: The same for several photos
            return tr("Couldn't use the Trash, so saved %1 copies").arg(result.copies);
        }
        if (result.copies == 1) {
            //: The note when the original couldn't be replaced for another reason than the Trash
            //: (a folder that can't swap files safely, no permission), so a smaller copy was saved
            return tr("Couldn't replace it, so saved a copy");
        }
        //: The same for several photos
        return tr("Couldn't replace them, so saved %1 copies").arg(result.copies);
    }
    //: The note when some photos were made smaller in place of their originals and others, whose
    //: originals couldn't be replaced, were saved as copies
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

void BomResizer::showUndoFailures(const UndoResult &result, QWidget *parent)
{
    // Where things are first, then why
    const QStringList lines = result.recovery + result.failures;
    if (!lines.isEmpty())
        showDetails(undoLeftText(result), lines, parent);
}

#ifdef QV_TEST_IDENTITY
BomResizer::UndoResult BomResizer::posedUndoLeft(const QString &photo, const QStringList &folder)
{
    // Three photos: the one showing, then others of its folder (or its name again)
    QStringList names = { fileName(photo) };
    for (const QString &path : folder) {
        if (names.size() < 3 && path != photo)
            names << fileName(path);
    }
    while (names.size() < 3)
        names << names.constFirst();
    const QString here = QFileInfo(photo).absolutePath();
#  ifdef Q_OS_MACOS
    const QString trash = QDir::homePath() + QStringLiteral("/.Trash");
#  else
    const QString trash = QDir::homePath() + QStringLiteral("/.local/share/Trash/files");
#  endif
    const auto hidden = [&here](const QString &name, const char *what, const char *tag) {
        return QDir(here).filePath(QStringLiteral(".%1.bom-resize-%2-%3")
                                           .arg(name, QLatin1String(what), QLatin1String(tag)));
    };

    // As undoEntries answers: one put back; then an original under its hidden name whose name
    // another file has, its smaller photo set aside; one whose place in the Trash holds another
    // file; one the Trash keeps where Bom can't move it back from
    UndoResult result;
    result.undone = 1;
    result.left = 3;
    // An id no record has: Try Again shows, and does nothing
    result.retryId = ~quint64(0);
    result.recovery << originalAtText(names.at(0), hidden(names.at(0), "orig", "1a2b3c4d"))
                    << outputAtText(names.at(0), hidden(names.at(0), "aside", "5e6f7a8b"));
    result.failures << failureLine(names.at(0), nameTakenText());
    result.recovery << uncheckedAtText(names.at(1), QDir(trash).filePath(names.at(1)))
                    << originalUnknownText(names.at(1));
    result.recovery << originalAtText(names.at(2), QDir(trash).filePath(names.at(2)));
    result.failures << failureLine(names.at(2), trashElsewhereText());
    return result;
}
#endif
