#ifndef BOMRESIZER_H
#define BOMRESIZER_H

#include "photoresize.h"
#include "qvcocoafunctions.h"

#include <QList>
#include <QObject>
#include <QPointer>
#include <QStringList>

#include <functional>
#include <memory>

class QWidget;

// Resize…'s work (spec §6.15). First, on a thread of its own, each photo is made smaller into a
// hidden file beside it, with progress; stopping then removes every one of those, so nothing is
// left half done. Then, at once: a copy takes its name ("IMG_4203 (smaller).jpg"), or for Replace
// the Original, the original goes to the Trash (as deleting does, its item there recorded) and the
// smaller photo takes its place. Where the Trash can't take it (a Synology Drive folder), it asks
// first, as deleting does, and then replaces without Undo. Undo removes the copies it made, or puts
// the originals back, as long as each is still the file it left.
class BomResizer : public QObject
{
    Q_OBJECT

public:
    // A photo to make smaller
    struct Item
    {
        QString source;
        PhotoResize::Output output;
        // For the copy's name: the photo's name without its extension, and the copy's extension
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
        // Stopped before anything changed
        bool cancelled = false;
        // Replaced originals (or saved copies)
        bool replaced = false;
        // Copies saved or originals replaced
        int done = 0;
        // Its Undo can put back what it did (copies made, or originals in the Trash)
        bool undoable = false;
        // The photos it couldn't do, as "IMG_1.jpg: why", and their names
        QStringList failures;
        QStringList failedNames;
        // The files it made (copies) or replaced (originals), and for copies, their photos
        QStringList paths;
        QStringList sources;
    };

    struct UndoResult
    {
        int undone = 0;
        // What it couldn't put back: changed since, or no longer in the Trash
        int left = 0;
        // The copies removed or the originals put back, and for copies, their photos
        QStringList paths;
        QStringList sources;
    };

    using EncodeFunction = std::function<QByteArray(
            const QString &source, const PhotoResize::Output &output, QString *error)>;
    using TrashFunction = std::function<QVCocoaFunctions::TrashResult(const QString &path)>;
    using IdentityFunction = std::function<QString(const QString &path)>;

    explicit BomResizer(QObject *parent = nullptr);
    // A job still making photos stops; its hidden files are removed
    ~BomResizer() override;

    // What makes the smaller photos (PhotoResize::encode unless set)
    void setEncoder(EncodeFunction encoder);
    EncodeFunction encoderFunction() const { return encoder; }
    // The Trash and which file is where, as deleting has them (MainWindow sets its own). Identity
    // functions run on the worker thread too.
    void setTrash(TrashFunction trash, IdentityFunction fileIdentity,
                  IdentityFunction trashItemIdentity);

    bool isRunning() const { return bool(run); }
    // Starts a job; its question (no Trash) and its errors show over dialogParent
    void start(const Job &job, QWidget *dialogParent);
    // Stops the job: before anything changed, nothing does; while asking, as if told not to
    void cancel();

    // Undoes the last job, if it is the one with this id and nothing undid it yet
    UndoResult undo(quint64 id);
    bool canUndo(quint64 id) const;

    // The note after a job: "Saved a Copy", "Saved %1 Copies", "Resized", "Resized %1 Photos"
    static QString doneText(const Result &result);
    // The note when Undo couldn't put everything back
    static QString undoLeftText(const UndoResult &result);
    // The error after a job that couldn't do some photos (all of them when done is 0), over parent
    static QString failedText(const Result &result);
    static void showFailures(const Result &result, QWidget *parent);

    // Runs work on the threads Resize… uses (never waited for when the app quits), and its answer
    // on the GUI thread, unless the app is quitting
    static void runInBackground(std::function<void()> work);
    static void postToGui(std::function<void()> answer);

signals:
    void progressed(int done, int total);
    void finished(const BomResizer::Result &result);

private:
    struct Run;
    struct Record;

    // The worker made what it could: now the names change, at once
    void workerDone(const std::shared_ptr<Run> &doneRun);
    // Renames the copies into place, or replaces the originals from the next one on; stops to ask
    // when the Trash can't take one
    void apply();
    void askWithoutTrash(const QString &fileName, const QString &reason);
    void finish();
    static void removeTemps(const Run &run, int from = 0);

    EncodeFunction encoder;
    TrashFunction trash;
    IdentityFunction fileIdentity;
    IdentityFunction trashItemIdentity;

    std::shared_ptr<Run> run;
    QPointer<QWidget> dialogParent;
    std::unique_ptr<Record> lastRecord;
    quint64 nextId = 1;
};

Q_DECLARE_METATYPE(BomResizer::Result)

#endif // BOMRESIZER_H
