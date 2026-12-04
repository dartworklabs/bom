#ifndef BOMRESIZER_H
#define BOMRESIZER_H

#include "photoresize.h"
#include "qvcocoafunctions.h"

#include <QFile>
#include <QList>
#include <QObject>
#include <QStringList>

#include <functional>
#include <memory>

class QMessageBox;
class QWidget;
// What a job's Undo puts back (bomresizer.cpp)
struct BomResizeRecord;

// Resize…'s work (spec §6.15), on a thread of its own, one photo after another: check the photo is
// still the one the window read, make it smaller into a hidden file beside it, and put that in
// place. A copy takes its name ("IMG_4203 (smaller).jpg").
//
// Replace the Original sends the original, checked to be the file the window read, to the Trash
// from its own name (so the Trash keeps that name, and its folder as the place to put it back to),
// checks the Trash's item is it, and then gives the smaller photo, written beside it under a hidden
// name, the final name (a.jpg for a.png made a JPEG). Where the Trash refuses, nothing has changed
// and the smaller photo is saved as a copy; where the smaller photo can't take the name, it is a
// copy, and the original is in the Trash, said where, for Undo to bring back. Nothing is replaced
// for good. In a folder whose files can't be moved without the risk of replacing another (no
// exclusive rename and no hard links: FAT, exFAT, some network volumes) the original stays and a
// copy is saved.
//
// What the threat model covers (spec §6.8): Bom's own failures, and files another app changed up to
// the moment Bom touches them. Every step checks the file right before (device, number, size,
// modification and status change time) and again right after; only what is checked to be a file
// is ever given as it, kept for Undo or acted on. The original is the file the photo was when its
// turn came, and the smaller photo is the file Bom wrote, by their identities then, all through.
//
// Stop ends the work before the next photo; the ones done stay done and are in its Undo. Undo, also
// on that thread, removes the copies it made and puts the originals back, while each is still the
// file it left; what it couldn't put back stays to try again, every job's on its own.
//
// Only files this session made are ever removed.
class BomResizer : public QObject
{
    Q_OBJECT

public:
    // A photo to make smaller, as the window read it
    struct Item
    {
        QString source;
        // Which file the window read (identityFunction()), and its size as it shows
        QString sourceIdentity;
        QSize sourceSize;
        PhotoResize::Output output;
        // The photo's name without its extension, and the extension of what it is saved as
        QString baseName;
        QString suffix;
    };

    struct Job
    {
        QList<Item> items;
        bool replaceOriginals = false;
    };

    struct Result
    {
        quint64 id = 0;
        // Stop (or quitting) came before every photo was done
        bool stopped = false;
        // Replace the Original was chosen (else copies)
        bool replaceJob = false;
        // Copies saved (in a replace job, those saved where an original couldn't be replaced), of
        // them those saved because the Trash couldn't take the original, and originals replaced
        int copies = 0;
        int trashCopies = 0;
        int replaced = 0;
        int done() const { return copies + replaced; }
        // Its Undo can put back something
        bool undoable = false;
        // The photos it couldn't do, as "IMG_1.jpg: why", and their names
        QStringList failures;
        QStringList failedNames;
        // Where originals (or smaller photos) are that couldn't go back to their names, files that
        // couldn't be checked, and originals whose place is unknown
        QStringList recovery;
        // What else to know: photos saved without their metadata, an original the Trash took, why
        // a copy was saved instead
        QStringList notes;
        // The copies made, and their photos
        QStringList copyPaths;
        QStringList copySources;
        // The originals replaced, and the smaller photos now in their place (a.png → a.jpg)
        QStringList replacedSources;
        QStringList replacedOutputs;
    };

    struct UndoResult
    {
        int undone = 0;
        // What it couldn't put back: changed since, no longer in the Trash, or its name taken
        int left = 0;
        // The copies removed and their photos
        QStringList removedCopies;
        QStringList copySources;
        // The originals put back, and the smaller photos removed from their places (empty where
        // there was none, or it changed)
        QStringList restoredSources;
        QStringList removedOutputs;
        // Where what is left is now (or that it can't be told)
        QStringList recovery;
        // Why it couldn't, as "IMG_1.jpg: why"
        QStringList failures;
        // An Undo for what is left, to try again, or 0
        quint64 retryId = 0;
    };

    // What a file system call did
    enum class FsStatus { Done, Taken, Unsupported, CrossDevice, Failed };
    // The file system calls the work makes, for tests to stand in for (unset ones are the system's)
    struct FileSystem
    {
        // Renames from to to in one step that never replaces a file at to (renamex_np RENAME_EXCL,
        // renameat2 RENAME_NOREPLACE, MoveFileEx without replacing); Unsupported where the volume
        // (or system) has no such step
        std::function<FsStatus(const QString &from, const QString &to)> exclusiveRename;
        // Gives the file at from the name to as well, never over a file at to
        std::function<FsStatus(const QString &from, const QString &to)> hardLink;
        // rename(2), which would replace a file at to
        std::function<bool(const QString &from, const QString &to)> rename;
        // Removes the name path
        std::function<bool(const QString &path)> remove;
        // Whether the volume of folder keeps a file's number when it is renamed (FAT and exFAT
        // don't; there a file is told by its device, size and modification time)
        std::function<bool(const QString &folder)> stableIds;
    };
    static FileSystem systemFileSystem();

    using EncodeFunction =
            std::function<QByteArray(const QString &source, const PhotoResize::Output &output,
                                     QString *error, bool *metadataKept)>;
    using TrashFunction = std::function<QVCocoaFunctions::TrashResult(const QString &path)>;
    using IdentityFunction = std::function<QString(const QString &path)>;
    using RenameFunction = std::function<bool(const QString &from, const QString &to)>;

    explicit BomResizer(QObject *parent = nullptr);
    // A job under way stops before its next photo
    ~BomResizer() override;

    // What makes the smaller photos (PhotoResize::encode unless set)
    void setEncoder(EncodeFunction encoder);
    EncodeFunction encoderFunction() const { return encoder; }
    // The Trash, as deleting has it (MainWindow sets its own); called on the worker thread
    void setTrash(TrashFunction trash);
    // Which file is at a path (fileIdentity() unless set): the window reads photos with it, and the
    // job checks them again with it; called on the worker thread
    void setIdentity(IdentityFunction identity);
    IdentityFunction identityFunction() const { return identity; }
    // For tests: the file system calls (on the worker), and just the exclusive rename (true:
    // renamed; false: something is at to, or it failed)
    void setFileSystem(const FileSystem &calls);
    void setRename(RenameFunction rename);
    // Whether the writer is expected to keep the photos' metadata (PhotoResize::keepsMetadata()
    // unless set): a photo that loses it then is said to, by the window and after the job
    void setMetadataExpected(bool expected);
    bool isMetadataExpected() const { return metadataExpected; }

    bool isRunning() const { return bool(run); }
    void start(const Job &job);
    // Ends the job before its next photo
    void cancel();

    // Undoes a finished job (or what is left of one), if nothing undid it yet; undone() follows.
    // Every job's Undo (and Try Again) is kept until it is used: a later job leaves it.
    void undo(quint64 id);
    bool canUndo(quint64 id) const;
    bool isUndoing() const { return undoing; }
    // The photos a job's Undo acts on at their names: each copy and its photo, each original's
    // name and the smaller photo's (empty if no such Undo is waiting)
    QStringList undoPaths(quint64 id) const;

    // Quitting, for every resizer's work, a job left going by a window closed earlier among it:
    // done once on the app's aboutToQuit (the first resizer made connects it). No new photo (or
    // Undo entry) starts, and this waits, without an event loop and without a time limit, for the
    // ones under way to finish all their steps (a volume that hangs hangs quitting, as for any app
    // writing to it). Then the hidden files the resizers made and still have are removed, only
    // while each is still the file it wrote; one that can't be is tried once more, kept track of
    // and logged.
    static void stopAllForQuit();
#ifdef QV_BUILDING_TESTS
    // For tests: the same for this resizer's work only (quitting the app's way can't be undone)
    void stopForQuit();
#endif

    // Which file is at a path: device, inode, size and modification time, then (after "|") the
    // status change time, from lstat; the volume, file ID, size and write time on Windows. Empty
    // for nothing there or a folder.
    static QString fileIdentity(const QString &path);
    // Whether two identities are the same file, its content untouched; the status change time
    // aside, which a rename changes. Where the volume doesn't keep file numbers (stableIds false),
    // by device, size and modification time.
    static bool sameFile(const QString &first, const QString &second, bool stableIds = true);
    // Renames from to to with the system's step that never replaces a file at to (see FileSystem)
    static bool exclusiveRename(const QString &from, const QString &to);
    // Writes data to a new hidden file beside the file at beside (".bom-resize-XXXXXX.<suffix>"),
    // with those permissions, and returns which file was written (see fileIdentity): on Unix from
    // the open file, elsewhere from its name once closed (Windows sets the write time then). path
    // gets its name when it was made; empty, with error, when it couldn't be written.
    static QString writeHiddenFile(const QString &beside, const QString &suffix,
                                   const QByteArray &data, QFile::Permissions permissions,
                                   QString *path, QString *error);
    // Whether the volume of folder keeps a file's number when it is renamed (not FAT, exFAT)
    static bool hasStableFileIds(const QString &folder);

    // The note after a job: "Saved a Copy", "Resized %1 Photos", "Couldn't use the Trash, so saved
    // a copy"… and the one when Undo couldn't put everything back
    static QString doneText(const Result &result);
    static QString undoLeftText(const UndoResult &result);
    // "Try Again", for what Undo couldn't put back yet
    static QString tryAgainText();
    // The error after a job that couldn't do some photos (all of them when nothing was done)
    static QString failedText(const Result &result);
    // A message over parent with every line: where things are first, then what failed and what
    // else to know; past a few lines, all of them in its scrolling details
    static QMessageBox *showDetails(const QString &text, const QStringList &lines, QWidget *parent);
    static void showFailures(const Result &result, QWidget *parent);
    static void showUndoFailures(const UndoResult &result, QWidget *parent);
#ifdef QV_TEST_IDENTITY
    // Builds for manual testing only: what an Undo that couldn't put everything back answers, in
    // its own words, posed on photo and others of its folder (nothing is read or moved)
    static UndoResult posedUndoLeft(const QString &photo, const QStringList &folder);
#endif

    // Runs work on the threads Resize… uses (never waited for when the app quits), and its answer
    // on the GUI thread, unless the app is quitting
    static void runInBackground(std::function<void()> work);
    static void postToGui(std::function<void()> answer);

signals:
    void progressed(int done, int total);
    void finished(const BomResizer::Result &result);
    void undone(const BomResizer::UndoResult &result);

private:
    struct Run;

    // On the worker thread: the job, a photo, a replacement (temp is the hidden file written, of
    // that identity), and a copy (false when it couldn't be saved, said in the result)
    static void work(const std::shared_ptr<Run> &run);
    static void makeSmaller(Run &run, const Item &item);
    static void replaceWith(Run &run, const Item &item, QString temp, const QString &written);
    // Why a copy is saved: asked for, the Trash couldn't take the original, the folder can't swap
    // files safely, or the original couldn't be replaced otherwise
    enum class CopyReason { Asked, Trash, Unsafe, Other };
    static bool saveCopy(Run &run, const Item &item, const QString &temp, const QString &written,
                         CopyReason reason);
    // Back on the GUI thread
    void finish(const std::shared_ptr<Run> &doneRun);

    EncodeFunction encoder;
    TrashFunction trash;
    IdentityFunction identity;
    FileSystem fileSystem;
    bool metadataExpected = PhotoResize::keepsMetadata();
    // Which resizer this is, for the work of its own that quitting waits on
    quint64 key;

    std::shared_ptr<Run> run;
    // Every job's Undo not used yet, and what is left of one to try again
    QList<std::shared_ptr<BomResizeRecord>> records;
    bool undoing = false;
    quint64 nextId = 1;
};

Q_DECLARE_METATYPE(BomResizer::Result)
Q_DECLARE_METATYPE(BomResizer::UndoResult)

#endif // BOMRESIZER_H
