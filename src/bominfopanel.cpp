#include "bominfopanel.h"
#include "bomglyphs.h"
#include "bompillbutton.h"
#include "bomtheme.h"
#include "qvapplication.h"

#ifdef COCOA_LOADED
#  include "qvcocoafunctions.h"
#endif

#include <QAbstractButton>
#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QFocusEvent>
#include <QFontMetricsF>
#include <QHelpEvent>
#include <QHoverEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QAction>
#include <QAtomicInt>
#include <QPainter>
#include <QPointer>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScreen>
#include <QThreadPool>
#include <QWindow>
#include <QtMath>

namespace {

// The type scale (spec §6.1): the title 17/600 −0.02em, labels 12/500, values 14/400 −0.01em with
// tabular digits; "Show in Maps" is a label's size, underlined in ink
QFont titleFont(const QWidget *widget)
{
    return BomTheme::font(widget, 17, 600, -0.02);
}

QFont labelFont(const QWidget *widget)
{
    return BomTheme::font(widget, 12, 500);
}

QFont valueFont(const QWidget *widget)
{
    return BomTheme::font(widget, 14, 400, -0.01, true);
}

QFont linkFont(const QWidget *widget)
{
    QFont font = labelFont(widget);
    font.setUnderline(true);
    return font;
}

// The close button's glyph box, and how far its × reaches from the middle: the Close glyph's
// strokes run from 5.04 to 12.96 of 18, and the pen adds half its 1.6 width
constexpr qreal CloseGlyphSize = 16;
constexpr qreal CloseInkReach = (12.96 - 5.04) / 18 * CloseGlyphSize / 2 + 0.8;

// Room around "Show in Maps" that still clicks it, and its focus ring's
constexpr int LinkPaddingX = 4;
constexpr int LinkPaddingY = 3;

// The metadata reads run here: threads of their own, so a read that waits on a cloud drive holds
// up neither the GUI nor the image loads on Qt's global pool. Never deleted: a pool's destructor
// waits for its reads, and quitting must not wait for one stuck on a cloud drive.
QThreadPool *metadataPool()
{
    static QThreadPool *const pool = []() {
        auto *threads = new QThreadPool;
        // Every panel's reads (BomInfoPanel::MaxReads each) in a couple of windows
        threads->setMaxThreadCount(2 * BomInfoPanel::MaxReads);
        return threads;
    }();
    return pool;
}

// Set once the app quits (or goes): a read that ends after that hands nothing back
QAtomicInt &quitting()
{
    static QAtomicInt flag;
    return flag;
}

// What a finished read hands its result to, on the GUI thread: made there before the first read
// (by the first panel) and never deleted, so a read that ends late always has somewhere to post to
QObject *metadataReceiver()
{
    static QObject *const receiver = []() {
        auto *object = new QObject;
        if (QCoreApplication *app = QCoreApplication::instance()) {
            const auto stop = []() { quitting().storeRelaxed(1); };
            QObject::connect(app, &QCoreApplication::aboutToQuit, object, stop);
            QObject::connect(app, &QObject::destroyed, object, stop);
        }
        return object;
    }();
    return receiver;
}

// Korean, Japanese and Chinese count big numbers in ten thousands (만, 万, 萬)
bool countsInTenThousands(const QString &language)
{
    const QString base = language.left(2);
    return base == QLatin1String("ko") || base == QLatin1String("ja")
            || base == QLatin1String("zh");
}

#ifndef COCOA_LOADED
// The locale's long date without the day of the week: "MMMM d, yyyy", "yyyy년 MMMM d일"
QString longDatePattern(const QLocale &locale)
{
    QString pattern = locale.dateFormat(QLocale::LongFormat);
    static const QRegularExpression weekday(QStringLiteral("[\\s,]*dddd[\\s,]*"));
    const QRegularExpressionMatch match = weekday.match(pattern);
    if (match.hasMatch()) {
        const bool atEdge = match.capturedStart() == 0 || match.capturedEnd() == pattern.size();
        pattern.replace(match.capturedStart(), match.capturedLength(),
                        atEdge ? QString() : QStringLiteral(" "));
    }
    return pattern.trimmed();
}
#endif

// Keyboard focus that came from the keyboard, which shows a focus ring
bool isKeyboardReason(Qt::FocusReason reason)
{
    return reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason
            || reason == Qt::ShortcutFocusReason;
}

QPointF hoverPosition(const QEvent *event)
{
    const auto *hoverEvent = static_cast<const QHoverEvent *>(event);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return hoverEvent->position();
#else
    return hoverEvent->posF();
#endif
}

} // namespace

// One line of text with its baseline at an exact height, whatever fonts its characters fall back
// to, shortened with an ellipsis where it doesn't fit; the whole text stays its accessible text
// (and its tooltip when shortened)
class BomInfoLine : public QLabel
{
public:
    enum class Tone { Ink, Muted };

    explicit BomInfoLine(QWidget *parent) : QLabel(parent) { setTextFormat(Qt::PlainText); }

    void setLine(const QString &text, const QFont &font, Tone newTone, Qt::TextElideMode mode)
    {
        setFont(font);
        setText(text);
        tone = newTone;
        elide = mode;
    }

    // Its baseline at y = baseline in the parent, from x = left, shortened to width
    void place(int left, int baseline, int width)
    {
        const QFontMetricsF metrics(font(), this);
        drawn = metrics.elidedText(text(), elide, qMax(0, width));
        // Room above and below the baseline for any script, also from a fallback font
        const int above = qCeil(metrics.ascent()) + 4;
        const int below = qCeil(metrics.descent()) + 3;
        baselineOffset = above;
        setGeometry(left, baseline - above, qMax(0, width), above + below);
        setToolTip(drawn != text() ? text() : QString());
        update();
    }

    QString drawnText() const { return drawn; }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        Q_UNUSED(event)
        const BomTheme::Palette colors = BomTheme::palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::TextAntialiasing);
        painter.setFont(font());
        painter.setPen(tone == Tone::Ink ? colors.ink : colors.muted);
        painter.drawText(QPointF(0, baselineOffset), drawn);
    }

private:
    Tone tone = Tone::Ink;
    Qt::TextElideMode elide = Qt::ElideRight;
    QString drawn;
    int baselineOffset = 0;
};

// The × at the top right: muted, in ink on the hover circle; Tab reaches it, Space and Return
// press it
class BomInfoCloseButton : public QAbstractButton
{
public:
    explicit BomInfoCloseButton(QWidget *parent) : QAbstractButton(parent)
    {
        setAttribute(Qt::WA_Hover);
        // Tab reaches it (on macOS with full keyboard access); a click leaves the focus with the
        // photo, whose keys page through the folder
        setFocusPolicy(Qt::TabFocus);
        resize(BomInfoPanel::CloseSize, BomInfoPanel::CloseSize);
    }

    bool isHovered() const { return hovered; }

protected:
    bool hitButton(const QPoint &pos) const override { return isOnCircle(pos); }

    bool event(QEvent *event) override
    {
        switch (event->type()) {
        case QEvent::HoverEnter:
        case QEvent::HoverMove:
            setHovered(isOnCircle(hoverPosition(event)));
            break;
        case QEvent::HoverLeave:
            setHovered(false);
            break;
        case QEvent::Hide:
            setDown(false);
            setHovered(false);
            break;
        case QEvent::ToolTip:
            if (!isOnCircle(static_cast<QHelpEvent *>(event)->pos())) {
                event->ignore();
                return true;
            }
            break;
        case QEvent::FocusOut:
            update();
            break;
        default:
            break;
        }
        return QAbstractButton::event(event);
    }

    void paintEvent(QPaintEvent *event) override
    {
        Q_UNUSED(event)
        const BomTheme::Palette colors = BomTheme::palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF circle = rect();
        const bool active = hovered || isDown();
        if (active) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(colors.hover);
            painter.drawEllipse(circle);
            // Held down: a step darker (or lighter, in dark)
            if (isDown())
                painter.drawEllipse(circle);
        }
        if (hasFocus() && focusFromKeyboard) {
            painter.setPen(QPen(palette().color(QPalette::Highlight), 2));
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(circle.adjusted(1, 1, -1, -1));
        }
        const QPointF centre = circle.center();
        drawGlyph(painter, BomGlyph::Close,
                  QRectF(centre.x() - CloseGlyphSize / 2, centre.y() - CloseGlyphSize / 2,
                         CloseGlyphSize, CloseGlyphSize),
                  active ? colors.ink : colors.muted);
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
            && !event->isAutoRepeat()) {
            click();
            event->accept();
            return;
        }
        QAbstractButton::keyPressEvent(event);
    }

    void focusInEvent(QFocusEvent *event) override
    {
        if (isKeyboardReason(event->reason()))
            focusFromKeyboard = true;
        else if (event->reason() != Qt::ActiveWindowFocusReason
                 && event->reason() != Qt::PopupFocusReason
                 && event->reason() != Qt::MenuBarFocusReason)
            focusFromKeyboard = false;
        QAbstractButton::focusInEvent(event);
        update();
    }

private:
    bool isOnCircle(const QPointF &pos) const
    {
        const QPointF offset = pos - QRectF(rect()).center();
        const qreal radius = width() / 2.0;
        return offset.x() * offset.x() + offset.y() * offset.y() <= radius * radius;
    }

    void setHovered(bool newHovered)
    {
        if (newHovered == hovered)
            return;
        hovered = newHovered;
        update();
    }

    bool hovered = false;
    bool focusFromKeyboard = false;
};

// "Show in Maps": a label-sized link in ink, underlined (no accent colour on controls, spec §6.1),
// on the Location label's line. Tab reaches it, Space and Return open it.
class BomInfoLink : public QAbstractButton
{
public:
    explicit BomInfoLink(QWidget *parent) : QAbstractButton(parent)
    {
        setFocusPolicy(Qt::TabFocus);
        setCursor(Qt::PointingHandCursor);
    }

    // The end of its words at x = right, their baseline at y = baseline, in the parent
    void place(int right, int baseline)
    {
        setFont(linkFont(this));
        const QFontMetricsF metrics(font(), this);
        const int textWidth = qCeil(metrics.horizontalAdvance(text()));
        const int above = qCeil(metrics.ascent()) + LinkPaddingY;
        const int below = qCeil(metrics.descent()) + LinkPaddingY;
        baselineOffset = above;
        setGeometry(right - textWidth - LinkPaddingX, baseline - above,
                    textWidth + 2 * LinkPaddingX, above + below);
        update();
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        Q_UNUSED(event)
        const BomTheme::Palette colors = BomTheme::palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::TextAntialiasing);
        if (hasFocus() && focusFromKeyboard) {
            painter.setPen(QPen(palette().color(QPalette::Highlight), 2));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 4, 4);
        }
        painter.setFont(font());
        painter.setPen(isDown() ? colors.muted : colors.ink);
        painter.drawText(QPointF(LinkPaddingX, baselineOffset), text());
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
            && !event->isAutoRepeat()) {
            click();
            event->accept();
            return;
        }
        QAbstractButton::keyPressEvent(event);
    }

    void focusInEvent(QFocusEvent *event) override
    {
        if (isKeyboardReason(event->reason()))
            focusFromKeyboard = true;
        else if (event->reason() != Qt::ActiveWindowFocusReason
                 && event->reason() != Qt::PopupFocusReason
                 && event->reason() != Qt::MenuBarFocusReason)
            focusFromKeyboard = false;
        QAbstractButton::focusInEvent(event);
        update();
    }

    void focusOutEvent(QFocusEvent *event) override
    {
        QAbstractButton::focusOutEvent(event);
        update();
    }

private:
    int baselineOffset = 0;
    bool focusFromKeyboard = false;
};

bool BomInfoPanel::Photo::operator==(const Photo &other) const
{
    return path == other.path && size == other.size && modified == other.modified
            && dimensions == other.dimensions && format == other.format && failed == other.failed;
}

BomInfoPanel::BomInfoPanel(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("infoPanel"));
    // It paints all of itself
    setAttribute(Qt::WA_OpaquePaintEvent);
    hide();
    // Where reads hand back their results, made here on the GUI thread
    metadataReceiver();

    uiLanguage = qvApp ? qvApp->getSettingsManager().getLoadedLanguage() : QStringLiteral("en");
#ifdef COCOA_LOADED
    metadataReader = &QVCocoaFunctions::readPhotoMetadata;
    geocoder = &QVCocoaFunctions::reverseGeocode;
#endif

    // At most a moment with the last photo's details while the new one's metadata is read
    holdTimer.setSingleShot(true);
    holdTimer.setInterval(HoldMsec);
    connect(&holdTimer, &QTimer::timeout, this, [this]() {
        waiting = false;
        if (!open || !room || currentPhoto.path.isEmpty())
            return;
        rebuild();
        setShown(true);
    });
    // A photo looked at for a moment, not one paged past, has its place looked up
    geocodeTimer.setSingleShot(true);
    geocodeTimer.setInterval(GeocodeDelayMsec);
    connect(&geocodeTimer, &QTimer::timeout, this, &BomInfoPanel::geocodeNow);

    title = new BomInfoLine(this);
    title->setObjectName(QStringLiteral("infoTitle"));

    close = new BomInfoCloseButton(this);
    close->setObjectName(QStringLiteral("infoClose"));
    connect(close, &QAbstractButton::clicked, this, &BomInfoPanel::closeRequested);

    link = new BomInfoLink(this);
    link->setObjectName(QStringLiteral("infoMapsLink"));
    link->hide();
    // Each acts on the photo the panel shows, which for a moment while it waits for the next
    // photo's metadata is still the last one, not the one on the canvas
    connect(link, &QAbstractButton::clicked, this, [this]() {
        if (shownHasLocation)
            emit showInMapsRequested(mapsUrl(shownLatitude, shownLongitude));
    });

    folderPill = new BomPillButton(BomPillButton::Style::Soft, this);
    folderPill->setObjectName(QStringLiteral("infoFolderPill"));
    sharePill = new BomPillButton(BomPillButton::Style::Soft, this);
    sharePill->setObjectName(QStringLiteral("infoSharePill"));
    for (BomPillButton *pill : { folderPill, sharePill }) {
        pill->setLabelPointSize(13);
        pill->setPillHeight(PillHeight, PillPadding);
        // Like the bar's buttons: a click leaves the keys with the photo
        pill->setFocusPolicy(Qt::TabFocus);
    }
    connect(folderPill, &QAbstractButton::clicked, this,
            [this]() { emit showInFolderRequested(shownFor.path); });
    connect(sharePill, &QAbstractButton::clicked, this,
            [this]() { emit shareRequested(shownFor.path, sharePill); });

    setTabOrder(close, link);
    setTabOrder(link, folderPill);
    setTabOrder(folderPill, sharePill);

    connect(BomTheme::notifier(), &BomThemeNotifier::changed, this, &BomInfoPanel::repaintAll);

    retranslate();
}

BomInfoPanel::~BomInfoPanel()
{
    cancelLookups();
}

void BomInfoPanel::setPhoto(const Photo &photo)
{
    if (photo == currentPhoto)
        return;
    // Places looked up for another photo aren't wanted any more
    if (photo.path != currentPhoto.path)
        cancelLookups();
    currentPhoto = photo;
    geocodeTimer.stop();
    refresh();
}

void BomInfoPanel::setHasRoom(bool hasRoom)
{
    if (hasRoom == room)
        return;
    room = hasRoom;
    refresh();
}

void BomInfoPanel::setOpen(bool newOpen)
{
    if (newOpen == open)
        return;
    open = newOpen;
    refresh();
}

void BomInfoPanel::setTopInset(int inset)
{
    inset = qMax(0, inset);
    if (inset == insetTop)
        return;
    insetTop = inset;
    layoutContent();
}

void BomInfoPanel::setLanguage(const QString &language)
{
    if (language == uiLanguage)
        return;
    uiLanguage = language;
    if (shown)
        rebuild();
}

void BomInfoPanel::setMetadataReader(MetadataReader reader)
{
    metadataReader = std::move(reader);
    known.clear();
    knownOrder.clear();
    if (open)
        refresh();
}

void BomInfoPanel::setGeocoder(Geocoder newGeocoder)
{
    cancelLookups();
    geocoder = std::move(newGeocoder);
    places.clear();
}

void BomInfoPanel::setTimings(int holdMsec, int geocodeDelayMsec)
{
    holdTimer.setInterval(holdMsec);
    geocodeTimer.setInterval(geocodeDelayMsec);
}

void BomInfoPanel::setCloseShortcut(const QKeySequence &shortcut)
{
    closeShortcut = shortcut;
    retranslate();
}

QString BomInfoPanel::titleText() const
{
    return title->drawnText();
}

QAbstractButton *BomInfoPanel::closeButton() const
{
    return close;
}

QAbstractButton *BomInfoPanel::mapsLink() const
{
    return link;
}

QAbstractButton *BomInfoPanel::folderButton() const
{
    return folderPill;
}

QAbstractButton *BomInfoPanel::shareButton() const
{
    return sharePill;
}

bool BomInfoPanel::event(QEvent *event)
{
    switch (event->type()) {
    // Clicks, the wheel and trackpad gestures on the panel are the panel's: they don't pan or zoom
    // the photo, and a double click doesn't go full screen
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::MouseButtonDblClick:
    case QEvent::MouseMove:
    case QEvent::Wheel:
#ifndef QT_NO_GESTURES
    case QEvent::NativeGesture:
#endif
        event->accept();
        return true;
    // Another font (the app's, or this widget's): every text is measured again, and the pills fit
    // again where the panel keeps its size
    case QEvent::FontChange:
    case QEvent::ApplicationFontChange: {
        const bool handled = QWidget::event(event);
        refitText();
        return handled;
    }
    default:
        break;
    }
    return QWidget::event(event);
}

void BomInfoPanel::refitText()
{
    if (shown)
        rebuild();
    else
        layoutContent();
}

void BomInfoPanel::watchScreen(QScreen *screen)
{
    // Its window on another screen, or the screen's logical DPI changed: points measure another
    // number of pixels, so every text is measured again
    if (screen == watchedScreen)
        return;
    if (watchedScreen)
        disconnect(watchedScreen, nullptr, this, nullptr);
    watchedScreen = screen;
    if (screen) {
        connect(screen, &QScreen::logicalDotsPerInchChanged, this, &BomInfoPanel::refitText);
    }
}

void BomInfoPanel::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    const BomTheme::Palette colors = BomTheme::palette();
    QPainter painter(this);
    painter.fillRect(rect(), colors.canvas);
    // The hairline down its left edge, between it and the photo
    painter.fillRect(QRect(0, 0, 1, height()), colors.hairline);
}

void BomInfoPanel::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(event);
}

void BomInfoPanel::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    // What no longer fits, or fits again, below
    layoutContent();
}

void BomInfoPanel::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    // Its window's minimizing, and its native window being covered, count as leaving the screen
    QWidget *topLevel = window();
    if (topLevel != this && topLevel != watchedWindow) {
        if (watchedWindow)
            watchedWindow->removeEventFilter(this);
        watchedWindow = topLevel;
        topLevel->installEventFilter(this);
    }
    QWindow *handle = topLevel != this ? topLevel->windowHandle() : nullptr;
    if (handle != watchedHandle) {
        if (watchedHandle)
            watchedHandle->removeEventFilter(this);
        watchedHandle = handle;
        if (handle) {
            handle->installEventFilter(this);
            connect(handle, &QWindow::screenChanged, this, [this](QScreen *screen) {
                watchScreen(screen);
                refitText();
            });
        }
    }
    watchScreen(handle ? handle->screen() : nullptr);
    scheduleGeocode();
}

bool BomInfoPanel::eventFilter(QObject *watched, QEvent *event)
{
    const bool stateChanged =
            watched == watchedWindow && event->type() == QEvent::WindowStateChange;
    const bool exposureChanged = watched == watchedHandle && event->type() == QEvent::Expose;
    if (stateChanged || exposureChanged) {
        // Back on the screen: the lookup it waits for; off it: nothing under way or due
        if (isOnScreen()) {
            if (!geocodeTimer.isActive())
                scheduleGeocode();
        } else {
            geocodeTimer.stop();
            cancelLookups();
        }
    }
    return QWidget::eventFilter(watched, event);
}

void BomInfoPanel::hideEvent(QHideEvent *event)
{
    // Off the screen, also with its window: no place lookups
    geocodeTimer.stop();
    cancelLookups();
    QWidget::hideEvent(event);
}

void BomInfoPanel::refresh()
{
    if (!open || !room || currentPhoto.path.isEmpty()) {
        holdTimer.stop();
        geocodeTimer.stop();
        waiting = false;
        setShown(false);
        return;
    }

    if (needsMetadata() && !knownMetadata()) {
        startRead();
        // Already showing what is known of this photo: its rows follow when the read is in
        if (shown && shownFor == currentPhoto)
            return;
        // Else keep what shows (the last photo's details, or nothing yet) until the read is in or
        // the moment is up
        if (!waiting) {
            waiting = true;
            holdTimer.start();
        }
        return;
    }

    holdTimer.stop();
    waiting = false;
    rebuild();
    setShown(true);
}

bool BomInfoPanel::needsMetadata() const
{
    // A photo that couldn't be opened shows only what the file system says
    return metadataReader && !currentPhoto.failed && !currentPhoto.path.isEmpty();
}

const PhotoMetadata *BomInfoPanel::knownMetadata() const
{
    if (!needsMetadata())
        return nullptr;
    const auto found = known.constFind(currentPhoto.path);
    if (found == known.constEnd() || found->size != currentPhoto.size
        || found->modified != currentPhoto.modified)
        return nullptr;
    return &found->metadata;
}

void BomInfoPanel::startRead()
{
    // The photo shown now, once, beside up to two older reads that may still be waiting (on a
    // cloud drive): the newest photo doesn't wait for them, and with all three busy it is read as
    // soon as one is done. An older read's result is kept for its photo but not shown.
    const QString path = currentPhoto.path;
    if (!metadataReader || reading.contains(path) || reading.size() >= MaxReads)
        return;
    reading.insert(path);

    const MetadataReader reader = metadataReader;
    const QPointer<BomInfoPanel> guard(this);
    const qint64 size = currentPhoto.size;
    const QDateTime modified = currentPhoto.modified;
    metadataPool()->start([reader, guard, path, size, modified]() {
        if (quitting().loadRelaxed())
            return;
        const PhotoMetadata metadata = reader(path);
        if (quitting().loadRelaxed())
            return;
        // Back on the GUI thread, to a panel that may be gone by then
        QMetaObject::invokeMethod(
                metadataReceiver(),
                [guard, path, size, modified, metadata]() {
                    if (guard)
                        guard->readFinished(path, size, modified, metadata);
                },
                Qt::QueuedConnection);
    });
}

void BomInfoPanel::readFinished(const QString &path, qint64 size, const QDateTime &modified,
                                const PhotoMetadata &metadata)
{
    reading.remove(path);

    // Kept for when the photo shows again; only the latest few
    known.insert(path, { size, modified, metadata });
    knownOrder.removeAll(path);
    knownOrder.append(path);
    while (knownOrder.size() > 64)
        known.remove(knownOrder.takeFirst());

    // The photo shown now gets its rows, or its own read if this one was for a photo paged past
    // (whose details don't show)
    if (open && room && !currentPhoto.path.isEmpty())
        refresh();
}

QList<BomInfoPanel::Row> BomInfoPanel::rowsNow() const
{
    QList<Row> rows;
    const PhotoMetadata *metadata = knownMetadata();

    if (metadata && metadata->taken.isValid())
        rows.append({ tr("Date Taken"), formatDateTime(metadata->taken, uiLanguage) });
    else if (currentPhoto.modified.isValid())
        rows.append({ tr("Date Modified"), formatDateTime(currentPhoto.modified, uiLanguage) });

    if (!currentPhoto.failed) {
        const QString dimensions = dimensionsText(currentPhoto.dimensions, uiLanguage);
        if (!dimensions.isEmpty())
            rows.append({ tr("Dimensions"), dimensions });
        const QString file = fileText(currentPhoto.format, currentPhoto.size, uiLanguage);
        if (!file.isEmpty())
            rows.append({ tr("File"), file });
    }

    if (metadata && !metadata->camera.isEmpty())
        rows.append({ tr("Camera"), metadata->camera });

    if (metadata && metadata->hasLocation) {
        const QString place = places.value(placeKey());
        rows.append({ tr("Location"),
                      place.isEmpty() ? coordinatesText(metadata->latitude, metadata->longitude)
                                      : place,
                      true });
    }

    const QFileInfo file(currentPhoto.path);
    QString folder = file.dir().dirName();
    if (folder.isEmpty())
        folder = QDir::toNativeSeparators(file.absolutePath());
    rows.append({ tr("Folder"), folder });
    return rows;
}

void BomInfoPanel::rebuild()
{
    shownFor = currentPhoto;
    shownRows = rowsNow();
    const PhotoMetadata *metadata = knownMetadata();
    shownHasLocation = metadata && metadata->hasLocation;
    shownLatitude = shownHasLocation ? metadata->latitude : 0;
    shownLongitude = shownHasLocation ? metadata->longitude : 0;

    title->setLine(QFileInfo(currentPhoto.path).fileName(), titleFont(this), BomInfoLine::Tone::Ink,
                   Qt::ElideMiddle);

    while (labelLines.size() < shownRows.size()) {
        auto *label = new BomInfoLine(this);
        auto *value = new BomInfoLine(this);
        labelLines.append(label);
        valueLines.append(value);
    }
    for (int i = 0; i < shownRows.size(); ++i) {
        const Row &row = shownRows.at(i);
        // The folder's name is cut in the middle, like the title; anything else at its end
        const bool isFolder = i == shownRows.size() - 1;
        labelLines.at(i)->setLine(row.label, labelFont(this), BomInfoLine::Tone::Muted,
                                  Qt::ElideRight);
        valueLines.at(i)->setLine(row.value, valueFont(this), BomInfoLine::Tone::Ink,
                                  isFolder ? Qt::ElideMiddle : Qt::ElideRight);
    }

    // What shows of it is up to layoutContent, by the room there is
    layoutContent();
    scheduleGeocode();
    emit contentChanged();
}

void BomInfoPanel::layoutContent()
{
    const int right = Width - Padding;

    // The title's capitals start 24 below the top, like the 24 on the left; the × sits on their
    // middle, its strokes ending at the right padding
    const QFont heading = titleFont(this);
    const qreal capHeight = QFontMetricsF(heading, this).capHeight();
    titleBaselineY = insetTop + Padding + qRound(capHeight);
    const qreal closeCentreX = right - CloseInkReach;
    const qreal closeCentreY = titleBaselineY - capHeight / 2;
    close->move(qRound(closeCentreX - CloseSize / 2.0), qRound(closeCentreY - CloseSize / 2.0));
    title->place(Padding, titleBaselineY, close->x() - PillGap - Padding);

    labelBaselineYs.clear();
    valueBaselineYs.clear();
    // In a short window what doesn't fit whole below isn't shown at all, rather than cut
    const auto fits = [this](const QWidget *widget) {
        return widget->geometry().bottom() < height();
    };
    bool hasLink = false;
    int labelBaseline = titleBaselineY + TitleToFirstLabel;
    for (int i = 0; i < labelLines.size(); ++i) {
        BomInfoLine *label = labelLines.at(i);
        BomInfoLine *value = valueLines.at(i);
        if (i >= shownRows.size()) {
            label->hide();
            value->hide();
            continue;
        }
        int labelWidth = contentWidth();
        const bool rowHasLink = shownRows.at(i).hasMapsLink;
        if (rowHasLink) {
            link->place(right, labelBaseline);
            labelWidth = link->x() - PillGap - Padding;
        }
        label->place(Padding, labelBaseline, labelWidth);
        value->place(Padding, labelBaseline + LabelToValue, contentWidth());
        const bool rowFits = fits(value);
        label->setVisible(rowFits);
        value->setVisible(rowFits);
        hasLink = hasLink || (rowHasLink && rowFits);
        labelBaselineYs.append(labelBaseline);
        valueBaselineYs.append(labelBaseline + LabelToValue);
        labelBaseline += RowPitch;
    }
    link->setVisible(hasLink);

    // The pills under the last value, side by side, or one above the other where both don't fit.
    // A photo that couldn't be opened can't be shown in the Finder or shared.
    const int lastBaseline = valueBaselineYs.isEmpty() ? titleBaselineY : valueBaselineYs.last();
    const int pillsTop = lastBaseline + ValueToPills;
    fitPill(folderPill, folderWords, contentWidth());
    fitPill(sharePill, shareWords, contentWidth());
    const int folderWidth = qMin(folderPill->sizeHint().width(), contentWidth());
    const int shareWidth = qMin(sharePill->sizeHint().width(), contentWidth());
    folderPill->setGeometry(Padding, pillsTop, folderWidth, PillHeight);
    if (Padding + folderWidth + PillGap + shareWidth <= right)
        sharePill->setGeometry(Padding + folderWidth + PillGap, pillsTop, shareWidth, PillHeight);
    else
        sharePill->setGeometry(Padding, pillsTop + PillHeight + PillGap, shareWidth, PillHeight);
    folderPill->setVisible(!shownFor.failed && fits(folderPill));
    sharePill->setVisible(!shownFor.failed && fits(sharePill));
}

void BomInfoPanel::fitPill(BomPillButton *pill, const QString &words, int room)
{
    // The words whole where they can be: 13pt with 15 inside; where that is wider than the room
    // (a long menu wording, a wide font, 96 DPI), less inside, down to 10, then smaller, down to
    // 10pt. Measured in the font the pill paints with, so what is measured is what is drawn.
    int padding = PillPadding;
    qreal size = 13;
    pill->setText(words);
    pill->setLabelPointSize(size);
    pill->setPillHeight(PillHeight, padding);
    while (pill->labelledSizeHint().width() > room && padding > MinimumPillPadding)
        pill->setPillHeight(PillHeight, --padding);
    while (pill->labelledSizeHint().width() > room && size > MinimumPillPointSize) {
        size -= 0.5;
        pill->setLabelPointSize(size);
    }
    // Past that, shortened at the end, the whole words in the tooltip
    if (pill->labelledSizeHint().width() > room) {
        const QFontMetricsF metrics(pill->labelFont(), pill);
        pill->setText(metrics.elidedText(words, Qt::ElideRight, room - 2 * padding - 1));
        pill->setToolTip(words);
    } else {
        pill->setToolTip(QString());
    }
    // Screen readers read them whole
    pill->setAccessibleName(words);
}

void BomInfoPanel::setShown(bool newShown)
{
    if (newShown == shown)
        return;
    shown = newShown;
    setVisible(shown);
    if (!shown) {
        geocodeTimer.stop();
        cancelLookups();
    }
    emit shownChanged(shown);
}

void BomInfoPanel::scheduleGeocode()
{
    geocodeTimer.stop();
    if (!geocoder || !open)
        return;
    const PhotoMetadata *metadata = knownMetadata();
    if (!metadata || !metadata->hasLocation)
        return;
    const QString key = placeKey();
    if (places.contains(key) || lookingUp.contains(key))
        return;
    geocodeTimer.start();
}

bool BomInfoPanel::isOnScreen() const
{
    if (!open || !shown || !isVisible())
        return false;
    const QWidget *topLevel = window();
    if (topLevel->isMinimized())
        return false;
    const QWindow *handle = topLevel->windowHandle();
    return !handle || handle->isExposed();
}

void BomInfoPanel::geocodeNow()
{
    // Only while the panel is open and on the screen with this photo: not while its window is
    // hidden, minimized or covered. Minimized or covered, the window's state change or exposure
    // schedules it again when it is back (eventFilter); nothing waits meanwhile.
    if (!geocoder || !isOnScreen())
        return;
    const PhotoMetadata *metadata = knownMetadata();
    if (!metadata || !metadata->hasLocation)
        return;
    const QString key = placeKey();
    if (places.contains(key) || lookingUp.contains(key))
        return;
    const QPointer<BomInfoPanel> guard(this);
    const quint64 token = ++lastLookupToken;
    // Inserted first: a lookup that answers at once (with nothing) still finds itself
    lookingUp.insert(key, { token, {} });
    const std::function<void()> cancel =
            geocoder(metadata->latitude, metadata->longitude, uiLanguage,
                     [guard, key, token](const QString &place) {
                         if (guard)
                             guard->placeFound(key, token, place);
                     });
    const auto lookup = lookingUp.find(key);
    if (lookup != lookingUp.end() && lookup->token == token)
        lookup->cancel = cancel;
}

void BomInfoPanel::cancelLookups()
{
    const QHash<QString, Lookup> underWay = lookingUp;
    lookingUp.clear();
    for (const Lookup &lookup : underWay) {
        if (lookup.cancel)
            lookup.cancel();
    }
}

void BomInfoPanel::placeFound(const QString &key, quint64 token, const QString &place)
{
    // Only the answer to the lookup under way for that place: one dropped (closed, hidden,
    // minimized, another photo) answers into nothing, even after the same place is asked again
    const auto lookup = lookingUp.find(key);
    if (lookup == lookingUp.end() || lookup->token != token)
        return;
    lookingUp.erase(lookup);
    // Kept by photo and point, also when that photo isn't the one shown any more; a failed lookup
    // is tried again when the photo shows again
    if (!place.isEmpty())
        places.insert(key, place);
    // Shown only for the photo it is for
    if (open && shown && !place.isEmpty() && key == placeKey())
        rebuild();
}

QString BomInfoPanel::placeKey() const
{
    const PhotoMetadata *metadata = knownMetadata();
    if (!metadata || !metadata->hasLocation)
        return {};
    return QStringLiteral("%1\n%2,%3\n%4")
            .arg(currentPhoto.path)
            .arg(metadata->latitude, 0, 'f', 6)
            .arg(metadata->longitude, 0, 'f', 6)
            .arg(uiLanguage);
}

void BomInfoPanel::retranslate()
{
    setAccessibleName(tr("Info"));
    const QString closeText = tr("Close");
    close->setText(closeText);
    close->setAccessibleName(closeText);
    const QString shortcut = closeShortcut.toString(QKeySequence::NativeText);
    close->setToolTip(shortcut.isEmpty() ? closeText
                                         : QStringLiteral("%1 (%2)").arg(closeText, shortcut));
    link->setText(tr("Show in Maps"));
    link->setAccessibleName(link->text());
    folderWords = showInFolderText();
    shareWords = tr("Share…");
    if (shown)
        rebuild();
    else
        layoutContent();
}

void BomInfoPanel::repaintAll()
{
    update();
    const auto children = findChildren<QWidget *>();
    for (QWidget *child : children)
        child->update();
}

QString BomInfoPanel::showInFolderText()
{
    // The same words as the menu item, in the same language, on every system
    if (qvApp) {
        if (const QAction *action = qvApp->getActionManager().getAction("opencontainingfolder"))
            return withoutMnemonic(action->text());
    }
#if defined Q_OS_MACOS
    return QStringLiteral("Show in Finder");
#elif defined Q_OS_WIN
    return QStringLiteral("Show in Explorer");
#else
    return QStringLiteral("Open Containing Folder");
#endif
}

QString BomInfoPanel::withoutMnemonic(const QString &text)
{
    // "(&F)" after the words, as Korean, Japanese and Chinese menus write it, then any other "&"
    static const QRegularExpression bracketed(QStringLiteral("\\s*\\(&[^)&]\\)"));
    QString words = text;
    words.remove(bracketed);
    QString plain;
    for (int i = 0; i < words.size(); ++i) {
        if (words.at(i) == QLatin1Char('&')) {
            // "&&" is a "&" of its own
            if (i + 1 < words.size() && words.at(i + 1) == QLatin1Char('&')) {
                plain += QLatin1Char('&');
                ++i;
            }
            continue;
        }
        plain += words.at(i);
    }
    return plain.trimmed();
}

QString BomInfoPanel::formatDateTime(const QDateTime &dateTime, const QString &language)
{
    if (!dateTime.isValid())
        return {};
#ifdef COCOA_LOADED
    return QVCocoaFunctions::formatDateTime(dateTime, language);
#else
    // The clock time the date holds, in its own zone or offset, in the language's long date (less
    // the weekday) and short time
    const QLocale locale(language);
    const QString date = locale.toString(dateTime.date(), longDatePattern(locale));
    const QString time = locale.toString(dateTime.time(), QLocale::ShortFormat);
    //: How a date and a time of day go together, as in "December 2, 2026 at 7:39 PM"
    return tr("%1 at %2").arg(date, time);
#endif
}

QString BomInfoPanel::dimensionsText(const QSize &size, const QString &language)
{
    if (!size.isValid() || size.isEmpty())
        return {};
    QLocale locale(language);
    locale.setNumberOptions(QLocale::OmitGroupSeparator);
    QString text = QStringLiteral("%1 × %2").arg(locale.toString(size.width()),
                                                 locale.toString(size.height()));

    // Megapixels to one decimal, or in ten thousands of pixels where the language counts so;
    // left out for an image too small to make one tenth
    const qint64 pixels = qint64(size.width()) * size.height();
    QString count;
    if (countsInTenThousands(language)) {
        const qint64 tenThousands = qRound64(pixels / 10000.0);
        if (tenThousands > 0)
            count = locale.toString(tenThousands);
    } else if (qRound64(pixels / 100000.0) > 0) {
        count = locale.toString(pixels / 1000000.0, 'f', 1);
    }
    if (!count.isEmpty()) {
        //: Megapixels, as in "4.8 MP": %1 is millions of pixels with one decimal. In Korean,
        //: Japanese and Chinese %1 is a whole number of ten thousands of pixels instead, as in
        //: "476만 화소" for 4,761,600 pixels.
        text += QStringLiteral(" · ") + tr("%1 MP").arg(count);
    }
    return text;
}

QString BomInfoPanel::fileText(const QByteArray &format, qint64 bytes, const QString &language)
{
    const QString name = formatName(format);
    const QString size = bytes >= 0
            ? QLocale(language).formattedDataSize(bytes, 1, QLocale::DataSizeSIFormat)
            : QString();
    if (name.isEmpty())
        return size;
    if (size.isEmpty())
        return name;
    return name + QStringLiteral(" · ") + size;
}

QString BomInfoPanel::formatName(const QByteArray &format)
{
    const QByteArray key = format.toLower();
    if (key.isEmpty())
        return {};
    static const struct
    {
        const char *format;
        const char *name;
    } names[] = { { "jpeg", "JPEG" },   { "jpg", "JPEG" },      { "webp", "WebP" },
                  { "jxl", "JPEG XL" }, { "jp2", "JPEG 2000" }, { "j2k", "JPEG 2000" },
                  { "tif", "TIFF" },    { "svgz", "SVG" } };
    for (const auto &entry : names) {
        if (key == entry.format)
            return QString::fromLatin1(entry.name);
    }
    return QString::fromLatin1(key).toUpper();
}

QString BomInfoPanel::coordinatesText(double latitude, double longitude)
{
    return QStringLiteral("%1° %2, %3° %4")
            .arg(qAbs(latitude), 0, 'f', 4)
            .arg(latitude < 0 ? QLatin1Char('S') : QLatin1Char('N'))
            .arg(qAbs(longitude), 0, 'f', 4)
            .arg(longitude < 0 ? QLatin1Char('W') : QLatin1Char('E'));
}

QUrl BomInfoPanel::mapsUrl(double latitude, double longitude)
{
    // The Maps app's own scheme, with a pin at the point
    return QUrl(
            QStringLiteral("maps://?ll=%1,%2").arg(latitude, 0, 'f', 6).arg(longitude, 0, 'f', 6));
}
