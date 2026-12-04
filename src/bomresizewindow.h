#ifndef BOMRESIZEWINDOW_H
#define BOMRESIZEWINDOW_H

#include "bomeditcontrols.h"
#include "bomresizer.h"
#include "photoresize.h"

#include <QAtomicInt>
#include <QHash>
#include <QSet>
#include <QImage>
#include <QPointer>

#include <memory>

class BomPopup;
class QLabel;
class QPushButton;
class QSpinBox;

// Resize… (spec §6.15, the owner's candidate A of 2026-12-03): a sheet of rows on the photo window,
// as Preview's Adjust Size is. The photo (its picture, name, size and bytes), this photo or all of
// the folder's, the size (long edge 2048, long edge 1080, half, or a size typed in, in pixels or
// percent) with what each gives on the right, the kind of file (only when a photo isn't a JPEG) and
// the quality, a copy beside it or the original replaced, and "1.0 MB → about 250.3 kB". Its main
// button starts the resizer and shows its progress; Stop (or closing) stops it with nothing
// changed. It never makes a photo larger: a choice that wouldn't make one smaller says so, and a
// folder's photos that are small already are left as they are.
class BomResizeWindow : public BomEdit::Window
{
    Q_OBJECT

public:
    // What the photo window knows: the photo showing (nothing is read from it again), a picture of
    // it for the header and the folder's photos in the app's order (the photo among them)
    struct Source
    {
        PhotoResize::Photo photo;
        QImage thumbnail;
        QStringList folder;
    };

    BomResizeWindow(QWidget *parent, const Source &source, BomResizer *resizer);
    ~BomResizeWindow() override;

    void applyTheme() override;

    PhotoResize::Settings settings() const { return current; }
    bool isFolderMode() const { return folderMode; }
    // The photo (or the folder's photos) read again as files, in the background; until then the
    // main button waits
    bool isFolderRead() const { return folderRead; }
    bool isReady() const;
    bool isWorking() const { return working; }

    // The choices, as the rows make them
    void setFolderMode(bool folder);
    void setPreset(PhotoResize::Preset preset);
    void setCustom(int value, PhotoResize::Unit unit);
    void setToJpeg(bool toJpeg);
    void setQuality(PhotoResize::Quality quality);
    void setReplaceOriginal(bool replace);

    // For captures: whether it tells that the smaller photos lose their metadata, whatever the
    // writer (it says so on its own where only Qt writes, or ImageIO can't read a photo)
    void setMetadataKept(bool kept);

    // What makes the photos' files as they show before they are read or resized: the photo windows
    // write the turns still waiting for them (spec §6.13), and wait for that. Called on this
    // thread before the folder's photos are read and before the job starts; the photo window
    // settles the photo itself before it opens this window.
    using Settle = std::function<void(const QStringList &paths)>;
    void setSettle(Settle settle);

    // The photos that change with the choices now (in this photo's or the folder's)
    int changedCount() const;

    QPushButton *mainButton() const { return primary; }
    QPushButton *cancelButton() const { return cancel; }
    // A size row's value ("2048 × 1101", "Up to …", "Already smaller")
    QString presetValue(PhotoResize::Preset preset) const;
    bool isPresetEnabled(PhotoResize::Preset preset) const;
    // The copy row's value: the copy's name, or the number of photos
    QString copyValue() const;
    // "1.0 MB →" and "about 250.3 kB"
    QString bytesBeforeText() const;
    QString bytesAfterText() const;

    void reject() override;

private:
    QList<PhotoResize::Photo> scopePhotos() const;
    bool changes(const PhotoResize::Photo &photo) const;
    // The first size that makes the photos in scope smaller, if the chosen one doesn't
    void pickUsefulPreset();
    QString photosText(int count) const;
    QString bytesText(qint64 bytes) const;
    QString sizeText(const QSize &size) const;
    QString mainText() const;

    BomResizer::IdentityFunction identityFunction() const;
    // The photo as a file, and its folder's names, in the background
    void readSource();
    void readFolder();
    // The photos in scope read again, where their files changed after they were read
    void readAgain(const QStringList &changed);
    // The one photo's exact bytes, made in the background
    void requestExactBytes();
    QString exactKey() const;

    // The main button: the turns waiting written, each photo checked to be the file read, then
    // the job (startJob), or the photos changed since read again
    void start();
    // The job the choices now make: the photos in scope that change, as the window read them
    BomResizer::Job jobForChoices() const;
    void startJob(const BomResizer::Job &job);
    void refresh();

    PhotoResize::Photo photo;
    bool photoRead = false;
    // The names in the photo's folder, in lower case, for the copy's name
    QSet<QString> takenNames;
    QImage thumbnailImage;
    QStringList folderPaths;
    Settle settle;
    QList<PhotoResize::Photo> folderPhotos;
    bool folderRead = false;
    bool folderReading = false;
    std::shared_ptr<QAtomicInt> folderStop;

    PhotoResize::Settings current;
    bool folderMode = false;
    // The metadata note as captures want it (-1: as the photos say), and whether the one photo's
    // size estimate went through Qt's writer
    int metadataForced = -1;
    bool estimateLostMetadata = false;
    bool working = false;
    // Checking that the photos are still the files read, before the job
    bool checking = false;
    bool closing = false;
    bool syncing = false;

    QPointer<BomResizer> resizer;
    QHash<QString, qint64> exactBytes;
    QString exactPending;

    QWidget *thumb = nullptr;
    QLabel *nameLabel = nullptr;
    QLabel *metaLabel = nullptr;
    BomEdit::Segmented *scope = nullptr;
    QHash<int, BomEdit::ChoiceRow *> rows;
    QSpinBox *customValue = nullptr;
    BomPopup *unitBox = nullptr;
    QLabel *sizeNote = nullptr;
    BomPopup *formatBox = nullptr;
    QWidget *formatRow = nullptr;
    BomPopup *qualityBox = nullptr;
    QWidget *qualityRow = nullptr;
    BomEdit::ChoiceRow *copyRow = nullptr;
    BomEdit::ChoiceRow *replaceRow = nullptr;
    QLabel *metadataNote = nullptr;
    QLabel *formatNote = nullptr;
    QLabel *replaceNote = nullptr;
    QLabel *beforeLabel = nullptr;
    QLabel *afterLabel = nullptr;
    BomEdit::ProgressLine *progressLine = nullptr;
    QLabel *progressLabel = nullptr;
    QPushButton *cancel = nullptr;
    QPushButton *primary = nullptr;
};

#endif // BOMRESIZEWINDOW_H
