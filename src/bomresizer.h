#ifndef BOMRESIZER_H
#define BOMRESIZER_H

#include "photoresize.h"
#include "qvcocoafunctions.h"

#include <QList>
#include <QObject>
#include <QStringList>

#include <functional>
#include <memory>

class QMessageBox;
class QWidget;

// Resize…'s work (spec §6.15), on a thread of its own, one photo after another: check the photo is
// still the one the window read, make it smaller into a hidden file beside it, and put that in
// place. A copy takes its name ("IMG_4203 (smaller).jpg").
//
// Replace the Original never lets the original leave its folder before the smaller photo is in
// place: the original steps aside to a hidden name beside it, the smaller photo takes the final
// name (a.jpg for a.png made a JPEG), and only then does the original, checked to be the same file
// still, go to the Trash, whose item is checked too. Where the Trash refuses, everything goes back
// and the smaller photo is saved as a copy. Whatever can't go back stays where it is (an original
// under its hidden name, say), said where, and its Undo tries again. Nothing is replaced for good.
//
// Stop ends the work before the next photo; the ones done stay done and are in its Undo. Undo, also
// on that thread, removes the copies it made and puts the originals back, while each is still the
// file it left; what it couldn't put back stays to try again.
//
// Every rename is exclusive (never over another file), and only files this session made are ever
// removed.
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
        // Stop came before every photo was done
        bool stopped = false;
        // Replace the Original was chosen (else copies)
        bool replaceJob = false;
        // Copies saved (in a replace job, those saved where the Trash couldn't take the original),
        // and originals replaced
        int copies = 0;
        int replaced = 0;
        int done() const { return copies + replaced; }
        // Its Undo can put back something
        bool undoable = false;
        // The photos it couldn't do, as "IMG_1.jpg: why", and their names
        QStringList failures;
        QStringList failedNames;
        // Where originals (or smaller photos) are that couldn't go back to their names
        QStringList recovery;
        // What else to know: photos saved without their metadata, an original the Trash took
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
        // Where what is left is now
        QStringList recovery;
        // An Undo for what is left, to try again, or 0
        quint64 retryId = 0;
    };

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
    // For tests: how a file takes another name (exclusiveRename() unless set); on the worker
    void setRename(RenameFunction rename);
    // Whether the writer is expected to keep the photos' metadata (PhotoResize::keepsMetadata()
    // unless set): a photo that loses it then is said to, by the window and after the job
    void setMetadataExpected(bool expected);
    bool isMetadataExpected() const { return metadataExpected; }

    bool isRunning() const { return bool(run); }
    void start(const Job &job);
    // Ends the job before its next photo
    void cancel();

    // Undoes a finished job (or what is left of one), if nothing undid it yet; undone() follows
    void undo(quint64 id);
    bool canUndo(quint64 id) const;
    bool isUndoing() const { return undoing; }

    // Quitting, for this resizer's work: no new photo starts, the one under way finishes its steps
    // on the worker while this waits, at most msec (5 s), without an event loop, and then the
    // hidden files this resizer made and still has are removed (only those, and only while each is
    // still the file it wrote). A photo whose steps couldn't finish keeps its original in its
    // folder, under its own name or its hidden one.
    void stopForQuit(int msec = 5000);
    // The same for every resizer's work, a job left going by a window closed earlier among it: done
    // once on the app's aboutToQuit (the first resizer made connects it)
    static void stopAllForQuit(int msec = 5000);

    // Which file is at a path: device, inode, size and modification time, then (after "|") the
    // status change time, from lstat; the volume, file ID, size and write time on Windows. Empty
    // for nothing there or a folder.
    static QString fileIdentity(const QString &path);
    // Whether two identities are the same file, its content untouched; the status change time
    // aside, which a rename changes
    static bool sameFile(const QString &first, const QString &second);
    // Renames from to to, never over a file at to and never by copying: macOS's RENAME_EXCL,
    // Linux's RENAME_NOREPLACE (or a hard link), Windows's MoveFileEx without replacing
    static bool exclusiveRename(const QString &from, const QString &to);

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
    struct Record;

    // On the worker thread: the job, a photo, a replacement, a copy (false when it couldn't be
    // saved, said in the result), and Undo
    static void work(const std::shared_ptr<Run> &run);
    static void makeSmaller(Run &run, const Item &item);
    static void replaceWith(Run &run, const Item &item, const QString &temp);
    static bool saveCopy(Run &run, const Item &item, const QString &temp);
    // Back on the GUI thread
    void finish(const std::shared_ptr<Run> &doneRun);

    EncodeFunction encoder;
    TrashFunction trash;
    IdentityFunction identity;
    RenameFunction rename;
    bool metadataExpected = PhotoResize::keepsMetadata();
    // Which resizer this is, for the work of its own that quitting waits on
    quint64 key;

    std::shared_ptr<Run> run;
    std::shared_ptr<Record> lastRecord;
    bool undoing = false;
    quint64 nextId = 1;
};

Q_DECLARE_METATYPE(BomResizer::Result)
Q_DECLARE_METATYPE(BomResizer::UndoResult)

#endif // BOMRESIZER_H
