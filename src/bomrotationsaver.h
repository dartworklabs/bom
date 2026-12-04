#ifndef BOMROTATIONSAVER_H
#define BOMROTATIONSAVER_H

#include "photorotation.h"
#include "qvimagecore.h"

#include <QFutureWatcher>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>

#include <functional>

// Saves the turns a person gives a photo on screen into its file (spec §6.13): turns in a row are
// written together, a moment after the last, one write at a time on a thread of its own, as a
// cloud or network folder can keep a write waiting. The window says what happened ("Rotated ·
// Undo", or that the photo turned on screen only) and turns the screen back on Undo.
//
// Turns belong to a group, which one Undo takes back: the turns given while the note for the last
// ones is still up, or before it comes. Undo writes the orientation the file had before the group.
// A write that can't be made ends its group: what waits after it (turns, an Undo) is not written
// and stays on screen only, nothing of the group can be undone, and the next turn starts anew.
//
// Where there is no way to write (Windows, Linux, builds without Cocoa) nothing is saved and
// nothing is said: photos turn on screen only, as before.
class BomRotationSaver : public QObject
{
    Q_OBJECT

public:
    // Turns the file at path by quarterTurns clockwise, or to orientation when that is 1–8, if it
    // is still the file expected (its version, and for an Undo, with any turns that joined it, its
    // change time too). On the saver's thread, or the GUI thread while it waits.
    using Writer = std::function<PhotoRotation::SaveResult(
            const QString &path, const PhotoRotation::FileIdentity &expected, int quarterTurns,
            int orientation)>;

    explicit BomRotationSaver(QObject *parent = nullptr);
    ~BomRotationSaver() override;

    // ImageIO's on macOS with Cocoa; none elsewhere
    static Writer platformWriter();

#ifdef QV_BUILDING_TESTS
    // What new savers write with in builds of the tests, instead of platformWriter(): nothing
    // unless a test gives one, so no test writes to a file by chance
    static void setWriterForTests(Writer writer);
#endif

    void setWriter(Writer writer);
    bool canSave() const { return bool(writer); }

    // How long after the last turn the turns are written (400 ms)
    void setCoalesceMsec(int msec);

    // The photo at path, read as version, was just turned by quarterTurns clockwise on screen.
    // Unless continuing (the note for its group's last write is still up), a turn that has
    // nothing of its group still waiting starts a new group; so does a turn of the file read as
    // another version than its group's (changed by another program and read again), note or not.
    void turned(const QString &path, const QVImageCore::FileVersion &version, int quarterTurns,
                bool continuing);

    // The group path's turns belong to now (0 for none)
    quint64 group(const QString &path) const;

    // Takes back the turns of that group: the file gets the orientation it had before them back.
    // Returns how many quarter turns clockwise (0–3) the group turned the photo, for the screen to
    // take back, or -1 when that group can't be undone any more. Undo only ever writes to the file
    // its group's last write left (its device, inode, size, modification and change times): when
    // the file at path is no longer exactly that one (another program wrote it, even in place, or
    // put another file there, even one with the same bytes), nothing is written, -1 is returned
    // and photoChanged set; the group is over. (A write still on its way is checked when the Undo
    // is written.)
    int undo(const QString &path, quint64 group, bool *photoChanged = nullptr);

    // Starts writing what waits for files other than path, without waiting for it
    void flushOthers(const QString &path);

    // Writes what waits for path and waits until its writes are done, so the file is as its turns
    // leave it: before it is read, moved to the Trash or renamed. The writes happen on this
    // thread meanwhile, and their signals come before this returns.
    void settle(const QString &path);
    void settleAll();
    // Every window's saver's settle: before a photo is read, moved to the Trash, renamed or made
    // smaller, as turns of it may wait in another window too
    static void settleEverywhere(const QString &path);
    // Some window's turns of path are waiting, or being written
    static bool isBusyAnywhere(const QString &path);

    // The file is gone (deleted) or no longer the saver's business: nothing more is written for it
    // and its group is over. Settle it first.
    void forget(const QString &path);

    // Turns of path are waiting, or being written
    bool isBusy(const QString &path) const;

    // Tries again to remove the turned copies this run made that couldn't be removed when their
    // save failed (PhotoRotation::retryRemovingCopies), off the GUI thread; nothing else is ever
    // removed. Called as photos show.
    void retryCopyRemovals();

    enum : int { DefaultCoalesceMsec = 400 };

signals:
    // A write ended with the file as the saver now knows it: turned by quarterTurns clockwise
    // (0–3; 0 when it couldn't be written and is as it was) and at version. Not when the file
    // turned out to be another version than the one shown.
    void fileWritten(const QString &path, int quarterTurns,
                     const QVImageCore::FileVersion &version);
    // The turns of a group are saved: the note offers Undo
    void rotationSaved(const QString &path, quint64 group);
    // Turns couldn't be saved: they are on screen only
    void rotationNotSaved(const QString &path, quint64 group,
                          PhotoRotation::SaveResult::Status status);
    // An Undo couldn't put the file back (Changed: the file is no longer the one saved)
    void undoNotSaved(const QString &path, quint64 group, PhotoRotation::SaveResult::Status status);

private:
    struct Photo
    {
        // The file as the saver knows it: as shown (its version), then as its last write left it
        // (with its change time, which an Undo must find)
        PhotoRotation::FileIdentity identity;
        // Turned on screen and not written yet (0–3), or an orientation to write (an Undo, or the
        // turns given after one); then turns is 0
        int pendingTurns = 0;
        int pendingOrientation = 0;
        bool pendingIsUndo = false;
        // What waits holds an Undo (turns given after it may have joined it): it is written only
        // to the very file the last write left, its change time too
        bool pendingNeedsSavedFile = false;
        bool hasPending = false;
        bool inFlight = false;

        quint64 group = 0;
        // The group's turns on screen (0–3), and the file's orientation before it (0 until its
        // first write is back)
        int groupTurns = 0;
        int groupOrigin = 0;
        // Its Undo was asked for: its writes say nothing more, and turns start a new group
        bool undone = false;
    };

    struct Job
    {
        QString path;
        PhotoRotation::FileIdentity expected;
        int quarterTurns = 0;
        int orientation = 0;
        quint64 group = 0;
        bool isUndo = false;
    };

    // The waiting turns of path go to be written now
    void dispatch(const QString &path);
    // Starts the next write if none is under way
    void startNext();
    // Takes path's waiting turns as a write to make; false when there is nothing to write
    bool takeJob(const QString &path, Job *job);
    void finish(const Job &job, const PhotoRotation::SaveResult &result);
    void finishInFlight();

    Writer writer;
    QHash<QString, Photo> photos;
    // The paths whose turns are to be written next, oldest first
    QStringList ready;
    QTimer coalesceTimer;
    QString coalescingPath;
    quint64 lastGroup = 0;

    // The write under way, on pool's one thread
    QThreadPool pool;
    QPointer<QFutureWatcher<PhotoRotation::SaveResult>> inFlight;
    Job inFlightJob;
    bool settling = false;
};

#endif // BOMROTATIONSAVER_H
