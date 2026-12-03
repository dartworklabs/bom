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
#include <QPainter>
#include <QPointer>
#include <QRegularExpression>
#include <QThreadPool>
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

// The metadata reads run here: a few threads of their own, so a read that waits on a cloud drive
// holds up neither the GUI nor the image loads on Qt's global pool
QThreadPool *metadataPool()
{
    static QPointer<QThreadPool> pool;
    if (!pool) {
        pool = new QThreadPool(QCoreApplication::instance());
        pool->setMaxThreadCount(2);
    }
    return pool;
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
        if (!open || currentPhoto.path.isEmpty())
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
    connect(link, &QAbstractButton::clicked, this, [this]() {
        const PhotoMetadata *metadata = knownMetadata();
        if (metadata && metadata->hasLocation)
            emit showInMapsRequested(mapsUrl(metadata->latitude, metadata->longitude));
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
    connect(folderPill, &QAbstractButton::clicked, this, &BomInfoPanel::showInFolderRequested);
    connect(sharePill, &QAbstractButton::clicked, this,
            [this]() { emit shareRequested(sharePill); });

    setTabOrder(close, link);
    setTabOrder(link, folderPill);
    setTabOrder(folderPill, sharePill);

    connect(BomTheme::notifier(), &BomThemeNotifier::changed, this, &BomInfoPanel::repaintAll);

    retranslate();
}

BomInfoPanel::~BomInfoPanel() = default;

void BomInfoPanel::setPhoto(const Photo &photo)
{
    if (photo == currentPhoto)
        return;
    currentPhoto = photo;
    geocodeTimer.stop();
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
    default:
        break;
    }
    return QWidget::event(event);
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

void BomInfoPanel::refresh()
{
    if (!open || currentPhoto.path.isEmpty()) {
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
    // One read at a time, for the photo shown when it starts; when it is in, the photo shown then
    // is read if it still needs to be (so paging fast reads only where it stops)
    if (reading || !metadataReader)
        return;
    reading = true;

    const MetadataReader reader = metadataReader;
    const QPointer<BomInfoPanel> guard(this);
    const QString path = currentPhoto.path;
    const qint64 size = currentPhoto.size;
    const QDateTime modified = currentPhoto.modified;
    metadataPool()->start([reader, guard, path, size, modified]() {
        const PhotoMetadata metadata = reader(path);
        // Back on the GUI thread, to a panel that may be gone by then
        QMetaObject::invokeMethod(
                QCoreApplication::instance(),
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
    reading = false;

    // Kept for when the photo shows again; only the latest few
    known.insert(path, { size, modified, metadata });
    knownOrder.removeAll(path);
    knownOrder.append(path);
    while (knownOrder.size() > 64)
        known.remove(knownOrder.takeFirst());

    // The photo shown now gets its rows, or its own read if this one was for a photo paged past
    // (whose details don't show)
    if (open && !currentPhoto.path.isEmpty())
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

    title->setLine(QFileInfo(currentPhoto.path).fileName(), titleFont(this), BomInfoLine::Tone::Ink,
                   Qt::ElideMiddle);

    while (labelLines.size() < shownRows.size()) {
        auto *label = new BomInfoLine(this);
        auto *value = new BomInfoLine(this);
        labelLines.append(label);
        valueLines.append(value);
    }
    bool hasLink = false;
    for (int i = 0; i < labelLines.size(); ++i) {
        const bool used = i < shownRows.size();
        labelLines.at(i)->setVisible(used);
        valueLines.at(i)->setVisible(used);
        if (!used)
            continue;
        const Row &row = shownRows.at(i);
        // The folder's name is cut in the middle, like the title; anything else at its end
        const bool isFolder = i == shownRows.size() - 1;
        labelLines.at(i)->setLine(row.label, labelFont(this), BomInfoLine::Tone::Muted,
                                  Qt::ElideRight);
        valueLines.at(i)->setLine(row.value, valueFont(this), BomInfoLine::Tone::Ink,
                                  isFolder ? Qt::ElideMiddle : Qt::ElideRight);
        hasLink = hasLink || row.hasMapsLink;
    }
    link->setVisible(hasLink);

    // A photo that couldn't be opened can't be shown in the Finder or shared
    folderPill->setVisible(!currentPhoto.failed);
    sharePill->setVisible(!currentPhoto.failed);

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
    int labelBaseline = titleBaselineY + TitleToFirstLabel;
    for (int i = 0; i < shownRows.size() && i < labelLines.size(); ++i) {
        int labelWidth = contentWidth();
        if (shownRows.at(i).hasMapsLink) {
            link->place(right, labelBaseline);
            labelWidth = link->x() - PillGap - Padding;
        }
        labelLines.at(i)->place(Padding, labelBaseline, labelWidth);
        valueLines.at(i)->place(Padding, labelBaseline + LabelToValue, contentWidth());
        labelBaselineYs.append(labelBaseline);
        valueBaselineYs.append(labelBaseline + LabelToValue);
        labelBaseline += RowPitch;
    }

    // The pills under the last value, side by side, or one above the other where both don't fit
    const int lastBaseline = valueBaselineYs.isEmpty() ? titleBaselineY : valueBaselineYs.last();
    const int pillsTop = lastBaseline + ValueToPills;
    const int folderWidth = qMin(folderPill->sizeHint().width(), contentWidth());
    const int shareWidth = qMin(sharePill->sizeHint().width(), contentWidth());
    folderPill->setGeometry(Padding, pillsTop, folderWidth, PillHeight);
    if (Padding + folderWidth + PillGap + shareWidth <= right)
        sharePill->setGeometry(Padding + folderWidth + PillGap, pillsTop, shareWidth, PillHeight);
    else
        sharePill->setGeometry(Padding, pillsTop + PillHeight + PillGap, shareWidth, PillHeight);
}

void BomInfoPanel::setShown(bool newShown)
{
    if (newShown == shown)
        return;
    shown = newShown;
    setVisible(shown);
    if (!shown)
        geocodeTimer.stop();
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

void BomInfoPanel::geocodeNow()
{
    // Only while the panel shows the photo
    if (!geocoder || !open || !shown)
        return;
    const PhotoMetadata *metadata = knownMetadata();
    if (!metadata || !metadata->hasLocation)
        return;
    const QString key = placeKey();
    if (places.contains(key) || lookingUp.contains(key))
        return;
    lookingUp.insert(key);
    const QPointer<BomInfoPanel> guard(this);
    geocoder(metadata->latitude, metadata->longitude, uiLanguage,
             [guard, key](const QString &place) {
                 if (guard)
                     guard->placeFound(key, place);
             });
}

void BomInfoPanel::placeFound(const QString &key, const QString &place)
{
    lookingUp.remove(key);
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
    // The words the menus use for it on each system
#if defined Q_OS_MACOS
    folderPill->setText(tr("Show in Finder"));
#elif defined Q_OS_WIN
    folderPill->setText(tr("Show in Explorer"));
#else
    folderPill->setText(tr("Open Containing Folder"));
#endif
    sharePill->setText(tr("Share…"));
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
