#include "bomrotationsaver.h"

#ifdef COCOA_LOADED
#  include "qvcocoafunctions.h"
#endif

#include <QDebug>
#include <QScopeGuard>
#include <QtConcurrent/QtConcurrentRun>

namespace {

using SaveResult = PhotoRotation::SaveResult;

// Every window's saver, for loads in any window
QList<BomRotationSaver *> &savers()
{
    static QList<BomRotationSaver *> list;
    return list;
}

int normalizedTurns(int quarterTurns)
{
    return (quarterTurns % 4 + 4) % 4;
}

#ifdef QV_BUILDING_TESTS
BomRotationSaver::Writer &writerForTests()
{
    static BomRotationSaver::Writer writer;
    return writer;
}
#endif

// What a new saver writes with
BomRotationSaver::Writer initialWriter()
{
#ifdef QV_BUILDING_TESTS
    return writerForTests();
#else
    return BomRotationSaver::platformWriter();
#endif
}

} // namespace

#ifdef QV_BUILDING_TESTS
void BomRotationSaver::setWriterForTests(Writer writer)
{
    writerForTests() = std::move(writer);
}
#endif

BomRotationSaver::BomRotationSaver(QObject *parent) : QObject(parent), writer(initialWriter())
{
    // One write at a time, in the order asked
    pool.setMaxThreadCount(1);

    coalesceTimer.setSingleShot(true);
    coalesceTimer.setInterval(DefaultCoalesceMsec);
    connect(&coalesceTimer, &QTimer::timeout, this, [this]() {
        const QString path = coalescingPath;
        coalescingPath.clear();
        dispatch(path);
    });

    savers().append(this);
    QVImageCore::setFileWriteWaiter(&BomRotationSaver::settleEverywhere);
}

BomRotationSaver::~BomRotationSaver()
{
    savers().removeAll(this);
    // Turns still waiting are written all the same; the window is going, so nobody is told
    blockSignals(true);
    settleAll();
}

BomRotationSaver::Writer BomRotationSaver::platformWriter()
{
#ifdef COCOA_LOADED
    return &QVCocoaFunctions::saveOrientation;
#else
    return {};
#endif
}

void BomRotationSaver::setWriter(Writer newWriter)
{
    writer = std::move(newWriter);
}

void BomRotationSaver::setCoalesceMsec(int msec)
{
    coalesceTimer.setInterval(msec);
}

void BomRotationSaver::turned(const QString &path, const QVImageCore::FileVersion &version,
                              int quarterTurns, bool continuing)
{
    if (!writer || path.isEmpty())
        return;

    Photo &photo = photos[path];
    const bool busy = photo.hasPending || photo.inFlight;
    // What shows is the file as it is, unless a write of it is still on its way (a photo is read
    // only once its writes are done, so meanwhile it shows as they leave it). Shown as the last
    // write left it, it keeps that write's change time: these turns may end where they began and
    // write nothing, and the Undo still up must still find that file (turns themselves are written
    // without the change time, takeJob). Shown as another version (another program changed it and
    // it was read again), its change time isn't known, and nothing of its group is about this file.
    const bool otherFile = !busy && photo.identity.version != version;
    if (otherFile) {
        photo.identity.version = version;
        photo.identity.changeTime = -1;
    }

    // A group goes on while its note is up, or while its turns are still on their way; never into
    // another version of the file, note or not: its Undo would put back the orientation the file
    // had before the earlier turns, over what the other program did, and turn the screen back
    // by turns that file never had
    const bool goesOn = photo.group != 0 && !photo.undone && !otherFile && (continuing || busy);
    if (!goesOn) {
        photo.group = ++lastGroup;
        photo.groupTurns = 0;
        photo.groupOrigin = 0;
        photo.undone = false;
        // An Undo still waiting: these turns start from the orientation it puts back, in the
        // same write, and the new group's Undo puts that orientation back again
        if (photo.hasPending && photo.pendingIsUndo) {
            photo.groupOrigin = photo.pendingOrientation;
            photo.pendingIsUndo = false;
        }
    }

    photo.groupTurns = normalizedTurns(photo.groupTurns + quarterTurns);
    if (photo.hasPending && photo.pendingOrientation != 0)
        photo.pendingOrientation = PhotoRotation::turned(photo.pendingOrientation, quarterTurns);
    else
        photo.pendingTurns = normalizedTurns(photo.pendingTurns + quarterTurns);
    photo.hasPending = true;

    // Another photo's turns don't wait for these
    if (!coalescingPath.isEmpty() && coalescingPath != path)
        dispatch(coalescingPath);
    coalescingPath = path;
    coalesceTimer.start();
}

quint64 BomRotationSaver::group(const QString &path) const
{
    return photos.value(path).group;
}

int BomRotationSaver::undo(const QString &path, quint64 group, bool *photoChanged)
{
    if (photoChanged)
        *photoChanged = false;
    const auto it = photos.find(path);
    // Only the group still standing, once its first write told the orientation before it
    if (it == photos.end() || it->group != group || group == 0 || it->undone
        || it->groupOrigin == 0)
        return -1;

    Photo &photo = *it;
    photo.undone = true;
    // Only the file its last write left there, exactly: device, inode, size, modification and
    // change times. Not one another program wrote since, even in place with its modification time
    // put back, nor another file put there, even one with the same bytes; an unknown file (the save
    // couldn't tell its file afterwards) matches none. With a write on its way the file can't be
    // told yet; the Undo's own write checks it.
    if (!photo.hasPending && !photo.inFlight
        && (photo.identity.changeTime < 0
            || !photo.identity.matches(PhotoRotation::identityOf(path)))) {
        if (photoChanged)
            *photoChanged = true;
        return -1;
    }
    // Turns not written yet are dropped; whatever is being written is put back after it
    photo.hasPending = true;
    photo.pendingTurns = 0;
    photo.pendingOrientation = photo.groupOrigin;
    photo.pendingIsUndo = true;
    photo.pendingNeedsSavedFile = true;
    dispatch(path);
    return photo.groupTurns;
}

void BomRotationSaver::flushOthers(const QString &path)
{
    QStringList waiting;
    for (auto it = photos.constBegin(); it != photos.constEnd(); ++it) {
        if (it->hasPending && it.key() != path)
            waiting.append(it.key());
    }
    for (const QString &other : waiting)
        dispatch(other);
}

void BomRotationSaver::dispatch(const QString &path)
{
    if (coalescingPath == path) {
        coalesceTimer.stop();
        coalescingPath.clear();
    }
    const auto it = photos.constFind(path);
    if (it == photos.constEnd() || !it->hasPending)
        return;
    if (!ready.contains(path))
        ready.append(path);
    startNext();
}

void BomRotationSaver::startNext()
{
    if (inFlight)
        return;
    while (!ready.isEmpty()) {
        const QString path = ready.takeFirst();
        Job job;
        if (!takeJob(path, &job))
            continue;

        QVImageCore::beginFileWrite(path);
        photos[path].inFlight = true;
        inFlightJob = job;
        auto *watcher = new QFutureWatcher<SaveResult>(this);
        inFlight = watcher;
        connect(watcher, &QFutureWatcher<SaveResult>::finished, this, [this, watcher]() {
            // Unless settle waited for it and finished it already
            if (watcher == inFlight)
                finishInFlight();
            watcher->deleteLater();
        });
        const Writer write = writer;
        watcher->setFuture(QtConcurrent::run(&pool, [write, job]() {
            return write(job.path, job.expected, job.quarterTurns, job.orientation);
        }));
        return;
    }
}

bool BomRotationSaver::takeJob(const QString &path, Job *job)
{
    const auto it = photos.find(path);
    if (it == photos.end() || !it->hasPending || !writer)
        return false;

    Photo &photo = *it;
    job->path = path;
    job->expected = photo.identity;
    job->quarterTurns = photo.pendingTurns;
    job->orientation = photo.pendingOrientation;
    job->group = photo.group;
    job->isUndo = photo.pendingIsUndo;
    // An Undo writes only to the very file the last write left, and so do turns given while it
    // waited, written with it; turns alone, to the version shown (its change time also moves with
    // things that don't change the photo, such as a Finder tag)
    if (!photo.pendingNeedsSavedFile)
        job->expected.changeTime = -1;
    photo.hasPending = false;
    photo.pendingTurns = 0;
    photo.pendingOrientation = 0;
    photo.pendingIsUndo = false;
    photo.pendingNeedsSavedFile = false;
    // Four turns one way: nothing to write
    return job->orientation != 0 || job->quarterTurns != 0;
}

void BomRotationSaver::finishInFlight()
{
    QFutureWatcher<SaveResult> *watcher = inFlight;
    inFlight = nullptr;
    if (!watcher)
        return;
    const Job job = inFlightJob;
    inFlightJob = Job();
    finish(job, watcher->result());
    startNext();
}

void BomRotationSaver::finish(const Job &job, const SaveResult &result)
{
    Photo &photo = photos[job.path];
    photo.inFlight = false;
    QVImageCore::endFileWrite(job.path);

    // Writes of a group whose Undo was asked for say nothing: the Undo speaks for them. An Undo
    // that fails says so, as the screen is back as it was and the file isn't.
    const bool speaks = job.isUndo ? !result.isSaved() : job.group == photo.group && !photo.undone;
    // What waited after a write that couldn't be made, and whether an Undo was in it
    bool droppedWaiting = false;
    bool droppedUndo = false;

    if (result.isSaved()) {
        photo.identity.version = result.version;
        photo.identity.changeTime = result.changeTime;
        // The orientation before the group: the one its first write found
        if (!job.isUndo && job.group == photo.group && photo.groupOrigin == 0)
            photo.groupOrigin = result.previousOrientation;
    } else {
        qInfo().noquote() << "Couldn't save the rotation of" << job.path << "-" << result.detail;
        // A write that couldn't be made ends its photo's group. Whatever waits was given on top of
        // what it would have left (turns, an Undo, turns joined to one): none of it is written, the
        // screen keeps it, on screen only, and nothing of the group can be undone. The next turn
        // starts a group of its own, whose Undo puts back what its own first write finds. The
        // file's change time isn't known until a write tells it.
        droppedWaiting = photo.hasPending;
        droppedUndo = photo.hasPending && photo.pendingNeedsSavedFile;
        photo.hasPending = false;
        photo.pendingTurns = 0;
        photo.pendingOrientation = 0;
        photo.pendingIsUndo = false;
        photo.pendingNeedsSavedFile = false;
        photo.group = 0;
        photo.groupTurns = 0;
        photo.groupOrigin = 0;
        photo.undone = false;
        photo.identity.changeTime = -1;
        ready.removeAll(job.path);
        if (coalescingPath == job.path) {
            coalesceTimer.stop();
            coalescingPath.clear();
        }
    }

    // Nothing of photo is used below: those told may turn photos again
    if (result.isSaved())
        emit fileWritten(job.path, result.turns(), result.version);
    else if (result.status != SaveResult::Status::Changed)
        emit fileWritten(job.path, 0, job.expected.version); // as it was
    if (speaks) {
        if (job.isUndo)
            emit undoNotSaved(job.path, job.group, result.status);
        else if (result.isSaved())
            emit rotationSaved(job.path, job.group);
        else
            emit rotationNotSaved(job.path, job.group, result.status);
    } else if (droppedWaiting) {
        // This write was one the Undo or a newer group spoke for, but what waited is not written
        // either: that is said once, as for the Undo it held, or for turns
        if (droppedUndo)
            emit undoNotSaved(job.path, job.group, result.status);
        else
            emit rotationNotSaved(job.path, job.group, result.status);
    }
}

void BomRotationSaver::settle(const QString &path)
{
    if (settling || path.isEmpty())
        return;
    settling = true;
    const auto done = qScopeGuard([this]() { settling = false; });

    for (;;) {
        if (inFlight && inFlightJob.path == path) {
            inFlight->waitForFinished();
            finishInFlight();
            continue;
        }
        const auto it = photos.constFind(path);
        if (it == photos.constEnd() || !it->hasPending)
            break;

        // Nothing of it is being written: write it here, now
        ready.removeAll(path);
        if (coalescingPath == path) {
            coalesceTimer.stop();
            coalescingPath.clear();
        }
        Job job;
        if (!takeJob(path, &job))
            continue;
        QVImageCore::beginFileWrite(path);
        photos[path].inFlight = true;
        finish(job, writer(job.path, job.expected, job.quarterTurns, job.orientation));
    }
}

void BomRotationSaver::settleAll()
{
    QStringList paths = photos.keys();
    if (inFlight && !paths.contains(inFlightJob.path))
        paths.append(inFlightJob.path);
    for (const QString &path : paths)
        settle(path);
}

void BomRotationSaver::forget(const QString &path)
{
    if (isBusy(path))
        return;
    photos.remove(path);
    ready.removeAll(path);
    if (coalescingPath == path) {
        coalesceTimer.stop();
        coalescingPath.clear();
    }
}

void BomRotationSaver::retryCopyRemovals()
{
    if (!PhotoRotation::hasCopiesToRemove())
        return;
    // On the writes' own thread, after any write under way
    const QFuture<int> retry = QtConcurrent::run(&pool, &PhotoRotation::retryRemovingCopies);
    Q_UNUSED(retry)
}

bool BomRotationSaver::isBusy(const QString &path) const
{
    const auto it = photos.constFind(path);
    return it != photos.constEnd() && (it->hasPending || it->inFlight);
}

bool BomRotationSaver::isBusyAnywhere(const QString &path)
{
    const auto all = savers();
    for (const BomRotationSaver *saver : all) {
        if (saver->isBusy(path))
            return true;
    }
    return false;
}

void BomRotationSaver::settleEverywhere(const QString &path)
{
    const auto all = savers();
    for (BomRotationSaver *saver : all)
        saver->settle(path);
}
