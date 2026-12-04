#include "bomresizewindow.h"

#include "bomcontrols.h"
#include "bomtheme.h"
#include "qvapplication.h"

#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

using PhotoResize::Photo;
using PhotoResize::Preset;

namespace {

const Preset presetOrder[] = { Preset::Long2048, Preset::Long1080, Preset::Half, Preset::Custom };

// The sheet's width, as captured (spec §6.15 PoC A)
constexpr int SheetWidth = 460;
constexpr int ThumbnailSide = 44;
// The widest a copy's name may show on its row before it is shortened in the middle
constexpr int CopyNameWidth = 230;

QString presetTitle(Preset preset)
{
    switch (preset) {
    case Preset::Long2048:
        //: A size choice: the photo's long edge becomes 2048 pixels
        return BomResizeWindow::tr("Long Edge 2048");
    case Preset::Long1080:
        //: A size choice: the photo's long edge becomes 1080 pixels
        return BomResizeWindow::tr("Long Edge 1080");
    case Preset::Half:
        //: A size choice: half as wide and half as high
        return BomResizeWindow::tr("Half Size");
    case Preset::Custom:
        //: A size choice with a number field: a long edge in pixels, or a percentage
        return BomResizeWindow::tr("Custom");
    }
    return {};
}

// The photo cut to a square of side pixels, its middle kept
QImage squareImage(const QImage &image, int side)
{
    if (image.isNull())
        return {};
    const QImage scaled =
            image.scaled(side, side, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    return scaled.copy((scaled.width() - side) / 2, (scaled.height() - side) / 2, side, side);
}

// The photo, or a small stack of photos for a folder, with rounded corners and a fine edge
class Thumbnail : public QWidget
{
public:
    explicit Thumbnail(int side, QWidget *parent = nullptr) : QWidget(parent), side(side)
    {
        setFixedSize(side + 6, side + 6);
    }

    void setImage(const QImage &image)
    {
        picture = image;
        update();
    }

    void setStacked(bool stack)
    {
        if (stacked == stack)
            return;
        stacked = stack;
        update();
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        Q_UNUSED(event)
        const BomTheme::Palette t = BomTheme::palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const QRectF front(0.5, 5.5, side, side);
        if (stacked) {
            // Two photos behind it, up and to the right
            for (int i = 2; i >= 1; --i) {
                const QRectF behind = front.translated(3 * i, -2.5 * i);
                painter.setPen(QPen(t.wellEdge, 1));
                painter.setBrush(i == 2 ? t.softHover : t.soft);
                painter.drawRoundedRect(behind, 8, 8);
            }
        }
        QPainterPath clip;
        clip.addRoundedRect(front, 8, 8);
        painter.save();
        painter.setClipPath(clip);
        if (!picture.isNull())
            painter.drawImage(front, picture);
        else
            painter.fillRect(front, t.soft);
        painter.restore();
        painter.setPen(QPen(t.wellEdge, 1));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(front, 8, 8);
    }

private:
    int side;
    QImage picture;
    bool stacked = false;
};

QString uiLanguage()
{
    return qvApp ? qvApp->getSettingsManager().getLoadedLanguage() : QStringLiteral("en");
}

} // namespace

BomResizeWindow::BomResizeWindow(QWidget *parent, const Source &source, BomResizer *resizer)
    : BomEdit::Window(parent), photo(source.photo), folderPaths(source.folder), resizer(resizer)
{
    setObjectName(QStringLiteral("resizeWindow"));
    // Its title where the system shows one, in its main button's words
    setWindowTitle(tr("Resize"));
    if (!folderPaths.contains(photo.path))
        folderPaths.prepend(photo.path);
    thumbnailImage = squareImage(source.thumbnail, ThumbnailSide * 2);

    // The first size that makes the photo smaller
    for (const Preset preset : { Preset::Long2048, Preset::Long1080, Preset::Half }) {
        PhotoResize::Settings trial = current;
        trial.preset = preset;
        if (PhotoResize::shrinks(photo, trial)) {
            current.preset = preset;
            break;
        }
    }

    // The photo
    auto *thumbnail = new Thumbnail(ThumbnailSide);
    thumbnail->setImage(thumbnailImage);
    thumb = thumbnail;
    nameLabel = new QLabel;
    nameLabel->setFont(BomTheme::font(17, 600, -0.02));
    nameLabel->setTextFormat(Qt::PlainText);
    metaLabel = new QLabel;
    metaLabel->setFont(BomTheme::font(12, 400, 0, true));
    metaLabel->setProperty("bomMuted", true);
    auto *names = new QVBoxLayout;
    names->setContentsMargins(0, 0, 0, 0);
    names->setSpacing(2);
    names->addStretch(1);
    names->addWidget(nameLabel);
    names->addWidget(metaLabel);
    names->addStretch(1);
    auto *header = new QHBoxLayout;
    header->setContentsMargins(0, 0, 0, 0);
    header->setSpacing(12);
    header->addWidget(thumb);
    header->addLayout(names, 1);

    // This photo, or all of the folder's
    //: The Resize window's choice between the photo showing and all photos in its folder
    scope = new BomEdit::Segmented(
            { tr("This Photo"), tr("All %1 in Folder").arg(folderPaths.size()) });
    scope->setObjectName(QStringLiteral("scope"));
    scope->setAccessibleName(tr("Photos"));
    scope->setVisible(folderPaths.size() > 1);
    scope->onChanged = [this](int index) {
        if (!syncing)
            setFolderMode(index == 1);
    };

    // Size: one row per choice, what it gives on the right
    QVBoxLayout *sizeRows = nullptr;
    BomCard *sizeCard = BomEdit::card(&sizeRows);
    for (const Preset preset : presetOrder) {
        auto *row = new BomEdit::ChoiceRow(presetTitle(preset));
        row->setObjectName(QStringLiteral("preset%1").arg(int(preset)));
        sizeRows->addWidget(row);
        rows.insert(int(preset), row);
        connect(row, &QAbstractButton::toggled, this, [this, preset](bool on) {
            if (on && !syncing)
                setPreset(preset);
        });
    }
    customValue = BomEdit::spinBox(1, 20000, current.customValue);
    customValue->setObjectName(QStringLiteral("customValue"));
    customValue->setFixedWidth(84);
    //: The number field of the size typed in (accessible name)
    customValue->setAccessibleName(tr("Custom Size"));
    //: Units of the custom size: pixels
    unitBox = BomEdit::popup({ tr("px"), QStringLiteral("%") });
    unitBox->setObjectName(QStringLiteral("unit"));
    //: The custom size's unit, pixels or percent
    unitBox->setAccessibleName(tr("Unit"));
    BomEdit::ChoiceRow *customRow = rows.value(int(Preset::Custom));
    customRow->addControl(customValue);
    customRow->addControl(unitBox);
    connect(customValue, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int value) {
        if (!syncing)
            setCustom(value, current.unit);
    });
    connect(unitBox, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        const PhotoResize::Unit unit =
                index == 1 ? PhotoResize::Unit::Percent : PhotoResize::Unit::Pixels;
        if (unit != current.unit)
            setCustom(unit == PhotoResize::Unit::Percent ? 50 : 1600, unit);
    });

    // Kind of file: only when a photo isn't a JPEG already; the quality for what is lossy
    QVBoxLayout *formatRows = nullptr;
    BomCard *formatCard = BomEdit::card(&formatRows);
    //: The kind of file a smaller photo is saved as: as the photo is, or JPEG
    formatBox = BomEdit::popup({ tr("Original"), QStringLiteral("JPEG") });
    formatBox->setObjectName(QStringLiteral("format"));
    formatRow = BomEdit::controlRow(tr("File Type"), formatBox);
    //: JPEG quality: 95, 85 and 70
    qualityBox = BomEdit::popup({ tr("Best"), tr("High"), tr("Medium") });
    qualityBox->setObjectName(QStringLiteral("quality"));
    qualityRow = BomEdit::controlRow(tr("Quality"), qualityBox);
    formatRows->addWidget(formatRow);
    formatRows->addWidget(qualityRow);
    connect(formatBox, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        // The last item is JPEG (the only one for a photo whose own kind Bom can't write)
        setToJpeg(index == formatBox->count() - 1);
    });
    formatNote = BomEdit::caption(QString());
    formatNote->setObjectName(QStringLiteral("formatNote"));
    formatNote->setContentsMargins(BomControls::RowInset, 6, BomControls::RowInset, 0);
    connect(qualityBox, QOverload<int>::of(&QComboBox::activated), this,
            [this](int index) { setQuality(static_cast<PhotoResize::Quality>(index)); });

    // Save: a copy beside it (the default), or in place of the original
    QVBoxLayout *saveRows = nullptr;
    BomCard *saveCard = BomEdit::card(&saveRows);
    copyRow = new BomEdit::ChoiceRow(tr("Save a Copy"));
    copyRow->setObjectName(QStringLiteral("copy"));
    replaceRow = new BomEdit::ChoiceRow(tr("Replace the Original"));
    replaceRow->setObjectName(QStringLiteral("replace"));
#ifdef Q_OS_WIN
    //: The original photo, replaced by a smaller one, goes to the Recycle Bin (Windows)
    replaceRow->setValue(tr("Original goes to Recycle Bin"));
#else
    //: The original photo, replaced by a smaller one, goes to the Trash
    replaceRow->setValue(tr("Original goes to Trash"));
#endif
    saveRows->addWidget(copyRow);
    saveRows->addWidget(replaceRow);
    connect(replaceRow, &QAbstractButton::toggled, this, [this](bool on) {
        if (!syncing)
            setReplaceOriginal(on);
    });
    replaceNote = BomEdit::caption(
            //: Under the Save choices while Replace the Original is chosen: nothing is ever
            //: replaced for good
            tr("Where the Trash can't take an original, it stays and a copy is saved instead."));
    replaceNote->setObjectName(QStringLiteral("replaceNote"));
    replaceNote->setContentsMargins(BomControls::RowInset, 6, BomControls::RowInset, 0);
    metadataNote = BomEdit::caption(QString());
    metadataNote->setObjectName(QStringLiteral("metadataNote"));
    metadataNote->setContentsMargins(BomControls::RowInset, 6, BomControls::RowInset, 0);

    // The bytes before and after, or the progress, and the buttons
    beforeLabel = new QLabel;
    beforeLabel->setObjectName(QStringLiteral("bytesBefore"));
    beforeLabel->setFont(BomEdit::valueFont());
    beforeLabel->setProperty("bomMuted", true);
    afterLabel = new QLabel;
    afterLabel->setObjectName(QStringLiteral("bytesAfter"));
    afterLabel->setFont(BomTheme::font(13, 600, -0.005, true));
    progressLine = new BomEdit::ProgressLine;
    progressLabel = new QLabel;
    progressLabel->setFont(BomEdit::valueFont());
    progressLabel->setProperty("bomMuted", true);
    QHBoxLayout *buttons = BomEdit::footerButtons(&cancel, &primary, tr("Cancel"), QString());
    buttons->insertWidget(0, beforeLabel);
    buttons->insertWidget(1, afterLabel);
    buttons->insertWidget(2, progressLine);
    buttons->insertWidget(3, progressLabel);
    connect(cancel, &QPushButton::clicked, this, [this]() {
        // Working, it stops and stays; otherwise it closes
        if (working && this->resizer)
            this->resizer->cancel();
        else
            reject();
    });
    connect(primary, &QPushButton::clicked, this, [this]() { start(); });

    sizeNote = BomEdit::caption(QString());
    sizeNote->setObjectName(QStringLiteral("sizeNote"));
    sizeNote->setContentsMargins(BomControls::RowInset, 6, BomControls::RowInset, 0);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 20, 20, 16);
    layout->setSpacing(0);
    layout->setSizeConstraint(QLayout::SetFixedSize);
    layout->addLayout(header);
    layout->addSpacing(16);
    layout->addWidget(scope);
    if (folderPaths.size() > 1)
        layout->addSpacing(18);
    //: Headings of the Resize window's sections
    layout->addWidget(BomEdit::heading(tr("Size")));
    layout->addWidget(sizeCard);
    layout->addWidget(sizeNote);
    layout->addSpacing(16);
    layout->addWidget(BomEdit::heading(tr("Format")));
    layout->addWidget(formatCard);
    layout->addWidget(formatNote);
    layout->addSpacing(16);
    layout->addWidget(BomEdit::heading(tr("Save As")));
    layout->addWidget(saveCard);
    layout->addWidget(replaceNote);
    layout->addWidget(metadataNote);
    layout->addSpacing(18);
    auto *rule = BomEdit::hairline();
    rule->setFixedWidth(SheetWidth - 40);
    layout->addWidget(rule);
    layout->addSpacing(14);
    layout->addLayout(buttons);

    if (resizer) {
        connect(resizer, &BomResizer::progressed, this, [this](int done, int total) {
            if (!working)
                return;
            progressLine->setProgress(done, total);
            //: The Resize window while it works on several photos: "3 of 10"
            progressLabel->setText(total <= 1 ? tr("Making it smaller…")
                                              : tr("%1 of %2").arg(done).arg(total));
        });
        connect(resizer, &BomResizer::finished, this, [this](const BomResizer::Result &result) {
            if (!working)
                return;
            working = false;
            if (closing)
                return;
            // Something done (or an original to bring back): the photo window says what, with
            // Undo, and what it couldn't do
            if (result.done() > 0 || result.undoable) {
                accept();
                return;
            }
            // Nothing done: stopped before the first photo, or none could be
            refresh();
            BomResizer::showFailures(result, this);
        });
    }

    applyTheme();
    refresh();
    readSource();
}

BomResizeWindow::~BomResizeWindow()
{
    if (folderStop)
        folderStop->storeRelaxed(1);
}

BomResizer::IdentityFunction BomResizeWindow::identityFunction() const
{
    return resizer ? resizer->identityFunction() : BomResizer::IdentityFunction();
}

void BomResizeWindow::readSource()
{
    // The photo again, as a file: which one it is and its header (what the window shows came from
    // the photo window), and the names in its folder for the copy's name. Until then the main
    // button waits.
    const QString path = photo.path;
    const BomResizer::IdentityFunction identity = identityFunction();
    const QPointer<BomResizeWindow> window(this);
    BomResizer::runInBackground([path, identity, window]() {
        const Photo read = PhotoResize::readPhoto(path, identity);
        const QStringList names = PhotoResize::namesIn(QFileInfo(path).absolutePath());
        BomResizer::postToGui([window, read, names]() {
            if (!window)
                return;
            window->takenNames.clear();
            for (const QString &name : names)
                window->takenNames.insert(name.toLower());
            const QSize shownBefore = window->photo.size;
            window->photo = read;
            window->photoRead = true;
            // Read as another size than it showed (changed since): the first size that makes it
            // smaller again
            if (read.size != shownBefore)
                window->pickUsefulPreset();
            window->refresh();
        });
    });
}

void BomResizeWindow::applyTheme()
{
    BomEdit::Window::applyTheme();
    QPalette ink = afterLabel->palette();
    ink.setColor(QPalette::WindowText, BomTheme::palette().ink);
    afterLabel->setPalette(ink);
    refresh();
}

QList<Photo> BomResizeWindow::scopePhotos() const
{
    if (!folderMode)
        return { photo };
    return folderRead ? folderPhotos : QList<Photo>();
}

bool BomResizeWindow::changes(const Photo &each) const
{
    return PhotoResize::shrinks(each, current);
}

int BomResizeWindow::changedCount() const
{
    int count = 0;
    const QList<Photo> photos = scopePhotos();
    for (const Photo &each : photos) {
        if (changes(each))
            ++count;
    }
    return count;
}

QString BomResizeWindow::photosText(int count) const
{
    if (count == 1) {
        //: One photo, as in "1 photo in “Jeju Trip”"
        return tr("1 photo");
    }
    //: A number of photos, as in "10 photos in “Jeju Trip”"
    return tr("%1 photos").arg(QLocale(uiLanguage()).toString(count));
}

QString BomResizeWindow::bytesText(qint64 bytes) const
{
    return QLocale(uiLanguage()).formattedDataSize(bytes, 1, QLocale::DataSizeSIFormat);
}

QString BomResizeWindow::sizeText(const QSize &size) const
{
    return QStringLiteral("%1 × %2").arg(size.width()).arg(size.height());
}

QString BomResizeWindow::presetValue(Preset preset) const
{
    if (folderMode && !folderRead)
        return QStringLiteral("…");
    PhotoResize::Settings trial = current;
    trial.preset = preset;
    QSize largest;
    bool any = false;
    bool resizable = false;
    const QList<Photo> photos = scopePhotos();
    for (const Photo &each : photos) {
        resizable = resizable || each.resizable;
        if (!PhotoResize::shrinks(each, trial))
            continue;
        // The one with the most pixels
        const QSize target = PhotoResize::targetSize(each.size, trial);
        if (!any
            || qint64(target.width()) * target.height()
                    > qint64(largest.width()) * largest.height())
            largest = target;
        any = true;
    }
    if (!resizable)
        return {};
    if (!any) {
        //: A size choice that wouldn't make the photo smaller (it is never made larger)
        return tr("Already smaller");
    }
    if (!folderMode)
        return sizeText(largest);
    //: The largest size a choice gives the folder's photos: "Up to 2048 × 1152"
    return tr("Up to %1").arg(sizeText(largest));
}

bool BomResizeWindow::isPresetEnabled(Preset preset) const
{
    PhotoResize::Settings trial = current;
    trial.preset = preset;
    const QList<Photo> photos = scopePhotos();
    for (const Photo &each : photos) {
        if (preset == Preset::Custom ? each.resizable : PhotoResize::shrinks(each, trial))
            return true;
    }
    return false;
}

void BomResizeWindow::pickUsefulPreset()
{
    if (current.preset == Preset::Custom || isPresetEnabled(current.preset))
        return;
    for (const Preset preset : { Preset::Long2048, Preset::Long1080, Preset::Half }) {
        if (isPresetEnabled(preset)) {
            current.preset = preset;
            return;
        }
    }
}

QString BomResizeWindow::copyValue() const
{
    if (folderMode)
        return folderRead ? photosText(changedCount()) : QStringLiteral("…");
    // From the folder's names as read in the background (the job checks again as it saves)
    const QString name = PhotoResize::copyName(photo, current, [this](const QString &each) {
        return takenNames.contains(each.toLower());
    });
    return QFontMetrics(BomEdit::valueFont()).elidedText(name, Qt::ElideMiddle, CopyNameWidth);
}

QString BomResizeWindow::bytesBeforeText() const
{
    if (folderMode && !folderRead)
        return {};
    qint64 changing = 0;
    qint64 all = 0;
    const QList<Photo> photos = scopePhotos();
    for (const Photo &each : photos) {
        all += each.bytes;
        if (changes(each))
            changing += each.bytes;
    }
    return bytesText(changedCount() > 0 ? changing : all) + QStringLiteral("  →");
}

QString BomResizeWindow::bytesAfterText() const
{
    if (folderMode && !folderRead)
        return QStringLiteral("…");
    if (changedCount() == 0)
        return tr("Already smaller");
    // One photo: its bytes made in memory (while they are being made, "about …"); a folder's
    // from each photo's bytes per pixel
    QString amount;
    const auto exact = exactBytes.constFind(exactKey());
    if (!folderMode && exact == exactBytes.constEnd()) {
        amount = QStringLiteral("…");
    } else if (!folderMode && exact.value() > 0) {
        amount = bytesText(exact.value());
    } else {
        qint64 after = 0;
        const QList<Photo> photos = scopePhotos();
        for (const Photo &each : photos) {
            if (changes(each))
                after += PhotoResize::estimatedBytes(each, current);
        }
        amount = bytesText(after);
    }
    //: About how big the smaller photo (or photos) will be: "about 250.3 kB"
    return tr("about %1").arg(amount);
}

QString BomResizeWindow::mainText() const
{
    const int count = changedCount();
    if (current.replaceOriginal) {
        if (!folderMode || count == 1) {
            //: The Resize window's main button, making the photo smaller in place of the original
            return tr("Resize");
        }
        //: The main button for several photos, made smaller in place of their originals
        return tr("Resize %1").arg(count);
    }
    if (!folderMode || count == 1) {
        //: The Resize window's main button, saving a smaller copy beside the photo
        return tr("Save Copy");
    }
    //: The main button for several photos, each saved as a smaller copy beside it
    return tr("Save %1 Copies").arg(count);
}

QString BomResizeWindow::exactKey() const
{
    const PhotoResize::Output output = PhotoResize::outputFor(photo, current);
    return QStringLiteral("%1x%2|%3|%4")
            .arg(output.size.width())
            .arg(output.size.height())
            .arg(QString::fromLatin1(output.format))
            .arg(output.quality);
}

void BomResizeWindow::requestExactBytes()
{
    if (folderMode || working || !changes(photo) || !exactPending.isEmpty())
        return;
    const QString key = exactKey();
    if (exactBytes.contains(key))
        return;
    exactPending = key;
    const BomResizer::EncodeFunction encoder =
            resizer ? resizer->encoderFunction() : BomResizer::EncodeFunction(&PhotoResize::encode);
    const PhotoResize::Output output = PhotoResize::outputFor(photo, current);
    const QString path = photo.path;
    const QPointer<BomResizeWindow> window(this);
    BomResizer::runInBackground([encoder, output, path, key, window]() {
        // In memory only: the same writer as saving, so the bytes are what the file will have
        QString error;
        bool metadataKept = false;
        const QByteArray data = encoder(path, output, &error, &metadataKept);
        const qint64 bytes = data.isEmpty() ? -1 : data.size();
        BomResizer::postToGui([window, key, bytes, metadataKept]() {
            if (!window)
                return;
            window->exactBytes.insert(key, bytes);
            window->exactPending.clear();
            // The writer that ran didn't keep the metadata (ImageIO couldn't read it)
            if (bytes > 0 && !metadataKept)
                window->estimateLostMetadata = true;
            // The choice may have moved on meanwhile: that one next
            window->refresh();
        });
    });
}

void BomResizeWindow::readFolder()
{
    if (folderRead || folderReading)
        return;
    // Turns still waiting go into the photos' files first, so they are read as they show
    if (settle)
        settle(folderPaths);
    folderReading = true;
    folderStop = std::make_shared<QAtomicInt>(0);
    const std::shared_ptr<QAtomicInt> stop = folderStop;
    const QStringList paths = folderPaths;
    const BomResizer::IdentityFunction identity = identityFunction();
    const QPointer<BomResizeWindow> window(this);
    BomResizer::runInBackground([paths, identity, stop, window]() {
        // Each photo's header (its size and kind, never its pixels) and which file it is
        QList<Photo> photos;
        for (const QString &path : paths) {
            if (stop->loadRelaxed())
                return;
            photos << PhotoResize::readPhoto(path, identity);
        }
        BomResizer::postToGui([photos, window]() {
            if (!window)
                return;
            window->folderPhotos = photos;
            window->folderRead = true;
            window->folderReading = false;
            window->pickUsefulPreset();
            window->refresh();
        });
    });
}

void BomResizeWindow::readAgain(const QStringList &changed)
{
    // Until then the main button waits, and then the window shows the photos as they are now
    if (changed.contains(photo.path)) {
        photoRead = false;
        readSource();
    }
    if (folderMode) {
        folderRead = false;
        readFolder();
    }
    refresh();
}

void BomResizeWindow::setFolderMode(bool folder)
{
    if (working || checking)
        return;
    folderMode = folder && folderPaths.size() > 1;
    if (folderMode)
        readFolder();
    if (!folderMode || folderRead)
        pickUsefulPreset();
    refresh();
}

void BomResizeWindow::setPreset(Preset preset)
{
    current.preset = preset;
    refresh();
}

void BomResizeWindow::setCustom(int value, PhotoResize::Unit unit)
{
    current.unit = unit;
    current.customValue = value;
    current.preset = Preset::Custom;
    refresh();
}

void BomResizeWindow::setToJpeg(bool toJpeg)
{
    current.toJpeg = toJpeg;
    refresh();
}

void BomResizeWindow::setQuality(PhotoResize::Quality quality)
{
    current.quality = quality;
    refresh();
}

void BomResizeWindow::setReplaceOriginal(bool replace)
{
    current.replaceOriginal = replace;
    refresh();
}

void BomResizeWindow::setMetadataKept(bool kept)
{
    metadataForced = kept ? 1 : 0;
    refresh();
}

void BomResizeWindow::setSettle(Settle function)
{
    settle = std::move(function);
}

bool BomResizeWindow::isReady() const
{
    return photoRead && (!folderMode || folderRead);
}

void BomResizeWindow::start()
{
    if (working || checking || !resizer || resizer->isRunning() || !isReady())
        return;
    // The job as the choices are at this press: nothing chosen afterwards changes it
    const BomResizer::Job job = jobForChoices();
    if (job.items.isEmpty())
        return;
    const QList<Photo> photos = scopePhotos();
    // No write of a turn comes between the job and these files: those still waiting, in any
    // window, go in now
    if (settle) {
        QStringList paths;
        for (const Photo &each : photos)
            paths << each.path;
        settle(paths);
    }
    const BomResizer::IdentityFunction identity = identityFunction();
    if (!identity) {
        startJob(job);
        return;
    }
    // Then each photo is checked to still be the file read, off this thread (a cloud or network
    // drive can be slow to answer). One changed since (by a turn another window saved, or another
    // app) is read again, its new size and which file it is now, and the next press makes it
    // smaller as it is: the job would leave it as changed on every press. Meanwhile the choices
    // rest, as while the job works.
    QList<QPair<QString, QString>> read;
    for (const Photo &each : photos)
        read.append({ each.path, each.identity });
    checking = true;
    refresh();
    const QPointer<BomResizeWindow> window(this);
    BomResizer::runInBackground([read, identity, window, job]() {
        QStringList changed;
        for (const auto &each : read) {
            if (identity(each.first) != each.second)
                changed << each.first;
        }
        BomResizer::postToGui([window, changed, job]() {
            if (!window)
                return;
            window->checking = false;
            // Closed meanwhile: nothing starts
            if (!window->isVisible()) {
                window->refresh();
                return;
            }
            if (!changed.isEmpty())
                window->readAgain(changed);
            else
                window->startJob(job);
        });
    });
}

BomResizer::Job BomResizeWindow::jobForChoices() const
{
    BomResizer::Job job;
    job.replaceOriginals = current.replaceOriginal;
    const QList<Photo> photos = scopePhotos();
    for (const Photo &each : photos) {
        if (!changes(each))
            continue;
        // As the window read it: the job leaves it if it is another file or size by then
        job.items.append({ each.path, each.identity, each.size,
                           PhotoResize::outputFor(each, current), each.baseName,
                           PhotoResize::outputSuffix(each, current) });
    }
    return job;
}

void BomResizeWindow::startJob(const BomResizer::Job &job)
{
    if (working || !resizer || resizer->isRunning() || job.items.isEmpty()) {
        refresh();
        return;
    }
    working = true;
    progressLine->setProgress(0, int(job.items.size()));
    progressLabel->setText(job.items.size() <= 1 ? tr("Making it smaller…")
                                                 : tr("%1 of %2").arg(0).arg(job.items.size()));
    refresh();
    resizer->start(job);
}

void BomResizeWindow::reject()
{
    // Closing while it works stops the work; nothing is left half done
    if (working && resizer) {
        closing = true;
        resizer->cancel();
    }
    if (folderStop)
        folderStop->storeRelaxed(1);
    BomEdit::Window::reject();
}

void BomResizeWindow::refresh()
{
    if (!primary)
        return;
    syncing = true;
    const QList<Photo> photos = scopePhotos();
    const bool ready = !folderMode || folderRead;
    const int changed = changedCount();

    // The photo, or the folder
    static_cast<Thumbnail *>(thumb)->setStacked(folderMode);
    const int nameWidth = SheetWidth - 40 - thumb->width() - 12;
    if (folderMode) {
        const QString folderName = QFileInfo(photo.path).absoluteDir().dirName();
        //: The Resize window's header for a folder: "10 photos in “Jeju Trip”"
        nameLabel->setText(nameLabel->fontMetrics().elidedText(
                tr("%1 in “%2”").arg(photosText(int(folderPaths.size())), folderName),
                Qt::ElideMiddle, nameWidth));
        qint64 bytes = 0;
        for (const Photo &each : photos)
            bytes += each.bytes;
        metaLabel->setText(ready ? bytesText(bytes) : QStringLiteral("…"));
    } else {
        nameLabel->setText(
                nameLabel->fontMetrics().elidedText(photo.fileName, Qt::ElideMiddle, nameWidth));
        metaLabel->setText(
                QStringLiteral("%1 · %2").arg(sizeText(photo.size), bytesText(photo.bytes)));
    }
    scope->setCurrent(folderMode ? 1 : 0);
    // The choices rest while the job works, and while the photos are checked before it
    const bool resting = working || checking;
    scope->setEnabled(!resting);

    // Size
    for (const Preset preset : presetOrder) {
        BomEdit::ChoiceRow *row = rows.value(int(preset));
        row->setValue(preset == Preset::Custom && current.preset != Preset::Custom
                              ? QString()
                              : presetValue(preset));
        row->setEnabled(!resting && (!ready || isPresetEnabled(preset)));
        row->setChecked(preset == current.preset);
    }
    customValue->setEnabled(!resting && rows.value(int(Preset::Custom))->isEnabled());
    unitBox->setEnabled(customValue->isEnabled());
    const bool percent = current.unit == PhotoResize::Unit::Percent;
    customValue->setRange(1, percent ? 99 : 20000);
    if (customValue->value() != current.customValue)
        customValue->setValue(current.customValue);
    unitBox->setCurrentIndex(percent ? 1 : 0);

    QStringList notes;
    if (!folderMode && !photo.resizable) {
        //: Under the sizes, for an animated image or a drawing (SVG), whose size can't change
        notes << tr("Moving pictures and drawings can't be resized.");
    } else if (folderMode && ready) {
        int small = 0;
        int unresizable = 0;
        for (const Photo &each : photos) {
            if (!each.resizable)
                ++unresizable;
            else if (!changes(each))
                ++small;
        }
        if (small > 0) {
            //: Under the sizes, for the folder's photos the choice wouldn't make smaller
            notes << tr("%1 already small enough, left as is").arg(small);
        }
        if (unresizable > 0) {
            //: Under the sizes, for the folder's animated images and drawings (SVG)
            notes << tr("%1 can't be resized, left as is").arg(unresizable);
        }
    }
    sizeNote->setText(notes.join(QStringLiteral(" · ")));
    sizeNote->setVisible(!notes.isEmpty());

    // Kind of file and quality: the row shows for any photo that isn't a JPEG. A kind Bom can't
    // write (WebP, GIF…) is saved as JPEG, and the window says so.
    bool notJpeg = false;
    bool keepable = false;
    int unkeepable = 0;
    bool lossy = false;
    bool anyResizable = false;
    for (const Photo &each : photos) {
        if (!each.resizable)
            continue;
        anyResizable = true;
        if (PhotoResize::isJpeg(each.format))
            continue;
        notJpeg = true;
        if (PhotoResize::canKeepFormat(each.format))
            keepable = true;
        else if (changes(each))
            ++unkeepable;
    }
    for (const Photo &each : photos) {
        if (each.resizable)
            lossy = lossy || PhotoResize::isLossy(PhotoResize::outputFormat(each, current));
    }
    const QString kind = QString::fromLatin1(photo.format.toUpper());
    // Original (the photo's kind) and JPEG, or JPEG alone for one photo whose kind can't be kept
    const bool onlyJpeg = !folderMode && !keepable;
    QStringList kinds;
    if (!onlyJpeg) {
        //: The first kind-of-file choice: as the photo is ("Original (PNG)" for one photo)
        kinds << (folderMode ? tr("Original") : tr("Original (%1)").arg(kind));
    }
    kinds << QStringLiteral("JPEG");
    bool sameKinds = formatBox->count() == kinds.size();
    for (int i = 0; sameKinds && i < kinds.size(); ++i)
        sameKinds = formatBox->itemText(i) == kinds.at(i);
    if (!sameKinds) {
        formatBox->clear();
        formatBox->addItems(kinds);
    }
    formatBox->setCurrentIndex(onlyJpeg || current.toJpeg ? formatBox->count() - 1 : 0);
    formatBox->setEnabled(!resting && !onlyJpeg);
    formatRow->setVisible(notJpeg);
    QString formatText;
    if (onlyJpeg && notJpeg) {
        //: Under the kind of file, for one photo of a kind Bom can't write ("WEBP")
        formatText = tr("Bom can't save %1 files, so it's saved as JPEG.").arg(kind);
    } else if (folderMode && unkeepable > 0 && !current.toJpeg) {
        //: Under the kind of file, for the folder's photos of kinds Bom can't write
        formatText = tr("%1 can't be saved in their own format, so they're saved as JPEG.")
                             .arg(unkeepable);
    }
    formatNote->setText(formatText);
    formatNote->setVisible(!formatText.isEmpty());
    qualityBox->setCurrentIndex(int(current.quality));
    qualityBox->setEnabled(!resting);
    qualityRow->setVisible(lossy || !anyResizable);

    // Save
    copyRow->setValue(copyValue());
    copyRow->setChecked(!current.replaceOriginal);
    replaceRow->setChecked(current.replaceOriginal);
    copyRow->setEnabled(!resting);
    replaceRow->setEnabled(!resting);
    replaceNote->setVisible(current.replaceOriginal);
    // What the smaller photos lose: everything where only Qt writes them, or the photos ImageIO
    // can't read (their writer is Qt's then)
    int metadataLost = 0;
    for (const Photo &each : photos) {
        if (changes(each) && !each.metadataKept)
            ++metadataLost;
    }
    if (!folderMode && estimateLostMetadata)
        metadataLost = qMax(metadataLost, 1);
    const bool expected = resizer ? resizer->isMetadataExpected() : PhotoResize::keepsMetadata();
    QString metadataText;
    if (metadataForced == 0 || (metadataForced < 0 && !expected)) {
        //: Under the Save choices on Windows and Linux, whose image writer keeps no metadata
        metadataText = tr("On this system, smaller photos don't keep when and where they were "
                          "taken, or the camera.");
    } else if (metadataForced < 0 && metadataLost > 0 && isReady()) {
        metadataText = folderMode
                //: Under the Save choices, for the folder's photos whose metadata ImageIO can't
                //: read (macOS)
                ? tr("%1 won't keep when and where they were taken, or the camera.")
                          .arg(metadataLost)
                //: The same for one photo
                : tr("This photo won't keep when and where it was taken, or the camera.");
    }
    metadataNote->setText(metadataText);
    metadataNote->setVisible(!metadataText.isEmpty());

    // Footer
    beforeLabel->setVisible(!working);
    afterLabel->setVisible(!working);
    progressLine->setVisible(working);
    progressLabel->setVisible(working);
    if (!working) {
        beforeLabel->setText(bytesBeforeText());
        afterLabel->setText(bytesAfterText());
    }
    primary->setText(mainText());
    primary->setEnabled(!resting && isReady() && changed > 0);
    //: Stops the resizing under way, leaving every photo as it was
    cancel->setText(working ? tr("Stop") : tr("Cancel"));
    syncing = false;

    requestExactBytes();
    if (layout())
        layout()->activate();
}
