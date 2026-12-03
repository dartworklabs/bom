#ifndef BOMRESIZER_H
#define BOMRESIZER_H

#include "photoresize.h"
#include "qvcocoafunctions.h"

#include <QList>
#include <QObject>
#include <QStringList>

#include <functional>
#include <memory>

class QWidget;

// Resize…'s work (spec §6.15), on a thread of its own, one photo after another: check the photo is
// still the one the window read, make it smaller into a hidden file beside it, and put that in
// place. A copy takes its name ("IMG_4203 (smaller).jpg"). Replace the Original puts the original
// in the Trash, as deleting does, and the smaller photo at its name (a.jpg for a.png made a JPEG);
// nothing is ever replaced for good: where the Trash can't take an original (or can't say which
// item it made), the smaller photo is saved as a copy instead. Stop ends the work before the next
// photo; the ones done stay done and are in its Undo. Undo, also on that thread, removes the copies
// it made and puts the originals back, while each is still the file it left; what it couldn't put
// back yet stays to try again.
class BomResizer : public QObject
{
    Q_OBJECT

public:
    // A photo to make smaller, as the window read it
    struct Item
    {
        QString source;
        // Which file the window read (see setTrash), and its size as it shows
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
        // What else to know: photos saved without their metadata, an original left in the Trash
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
        // What it couldn't put back: changed since, or no longer in the Trash, or in the way
        int left = 0;
        // The copies removed and their photos
        QStringList removedCopies;
        QStringList copySources;
        // The originals put back, and the smaller photos removed from their places
        QStringList restoredSources;
        QStringList removedOutputs;
        // An Undo for what is left and may still go back (an original still in the Trash), or 0
        quint64 retryId = 0;
    };

    using EncodeFunction =
            std::function<QByteArray(const QString &source, const PhotoResize::Output &output,
                                     QString *error, bool *metadataKept)>;
    using TrashFunction = std::function<QVCocoaFunctions::TrashResult(const QString &path)>;
    using IdentityFunction = std::function<QString(const QString &path)>;
    using RenameFunction = std::function<bool(const QString &from, const QString &to)>;

    explicit BomResizer(QObject *parent = nullptr);
    // A job under way stops before its next photo, and the hidden file of the one it is on goes
    ~BomResizer() override;

    // What makes the smaller photos (PhotoResize::encode unless set)
    void setEncoder(EncodeFunction encoder);
    EncodeFunction encoderFunction() const { return encoder; }
    // The Trash and which file is where, as deleting has them (MainWindow sets its own). They
    // run on the worker thread.
    void setTrash(TrashFunction trash, IdentityFunction fileIdentity,
                  IdentityFunction trashItemIdentity);
    IdentityFunction identityFunction() const { return fileIdentity; }
    // For tests: how a file takes another name (QFile::rename unless set); runs on the worker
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

    // The app is quitting: the job ends now, waiting a moment for a photo it is putting in place,
    // and the hidden file of the one it is on goes. MainWindow's app calls it on aboutToQuit.
    void stopForQuit();

    // The note after a job: "Saved a Copy", "Resized %1 Photos", "Couldn't use the Trash, so saved
    // a copy"… and the one when Undo couldn't put everything back
    static QString doneText(const Result &result);
    static QString undoLeftText(const UndoResult &result);
    // "Try Again", for what Undo couldn't put back yet
    static QString tryAgainText();
    // The error after a job that couldn't do some photos (all of them when nothing was done), and
    // what else it says, over parent
    static QString failedText(const Result &result);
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
    // saved, said in the result)
    static void work(const std::shared_ptr<Run> &run);
    static void makeSmaller(Run &run, const Item &item);
    static void replaceWith(Run &run, const Item &item, const QString &temp,
                            const QString &identity);
    static bool saveCopy(Run &run, const Item &item, const QString &temp);
    // Back on the GUI thread
    void finish(const std::shared_ptr<Run> &doneRun);

    EncodeFunction encoder;
    TrashFunction trash;
    IdentityFunction fileIdentity;
    IdentityFunction trashItemIdentity;
    RenameFunction rename;
    bool metadataExpected = PhotoResize::keepsMetadata();

    std::shared_ptr<Run> run;
    std::shared_ptr<Record> lastRecord;
    bool undoing = false;
    quint64 nextId = 1;
};

Q_DECLARE_METATYPE(BomResizer::Result)
Q_DECLARE_METATYPE(BomResizer::UndoResult)

#endif // BOMRESIZER_H
