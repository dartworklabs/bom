#include "bomemptyview.h"
#include "bomglyphs.h"
#include "bompillbutton.h"
#include "bomshadow.h"
#include "bomtheme.h"
#include "qvapplication.h"
#include "qvcocoafunctions.h"

#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QImage>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QSvgRenderer>
#include <QWindow>
#include <QtMath>

namespace {

// Room around the block for the shadows, which fade out about 1.5 x their blur past the shape
constexpr int ShadowRoom = 28;
// The block sits this much above the middle of the free area, where it looks centred
constexpr int OpticalLift = 24;

// The flower's tile fills 824 of the icon's 1024 units, with corners of about 22.5% of its size
// (the macOS icon grid). The shadow follows the tile, not the transparent margin.
constexpr qreal IconTileInset = 100.0 / 1024.0;
constexpr qreal IconTileRadius = 0.225;

// Shadows of floating things (spec §6.1): down 6-7, blur 12-16, black 25-30% in light and 50-60%
// in dark
constexpr int LightShadowAlpha = 72; // 28%
constexpr int DarkShadowAlpha = 140; // 55%
constexpr qreal IconShadowBlur = 14;
constexpr qreal IconShadowOffset = 7;
constexpr qreal PillShadowBlur = 12;
constexpr qreal PillShadowOffset = 6;

// On a background of the user's own, the second line and the formats line take the first colour
// that stands out from it this much (WCAG's minimum for large text)
constexpr qreal MinimumContrast = 3.0;

// WCAG 2 relative luminance of an opaque colour
qreal relativeLuminance(const QColor &color)
{
    const auto linear = [](qreal channel) {
        return channel <= 0.04045 ? channel / 12.92 : qPow((channel + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF())
            + 0.0722 * linear(color.blueF());
}

qreal contrastRatio(const QColor &first, const QColor &second)
{
    const qreal a = relativeLuminance(first);
    const qreal b = relativeLuminance(second);
    return (qMax(a, b) + 0.05) / (qMin(a, b) + 0.05);
}

// Half, rounded down also below zero, so a centred thing that doesn't fit is cut off evenly
int halfDown(int value)
{
    return value >= 0 ? value / 2 : -((1 - value) / 2);
}

// The first of the colours that reads on the background, or the last one
QColor firstReadable(std::initializer_list<QColor> colors, const QColor &background)
{
    QColor chosen;
    for (const QColor &color : colors) {
        chosen = color;
        if (contrastRatio(color, background) >= MinimumContrast)
            break;
    }
    return chosen;
}

// Type (spec §6.1): the sentence 26pt/600/-0.024em, small text 12.5pt/400
QFont sentenceFont(const QPaintDevice *device)
{
    return BomTheme::font(device, 26, 600, -0.024);
}

QFont formatsFont(const QPaintDevice *device)
{
    return BomTheme::font(device, 12.5, 400);
}

} // namespace

BomEmptyView::BomEmptyView(QWidget *parent) : QWidget(parent)
{
    // Clicks, drags and drops on the guide go to what is underneath, as on the canvas. Only the
    // pills, which are not children of this widget, take them.
    setAttribute(Qt::WA_TransparentForMouseEvents);

    QWidget *pillParent = parent ? parent : this;
    openPill = new BomPillButton(BomPillButton::Style::Ink, pillParent);
    openPill->setLeadingGlyph(BomGlyph::Photo);
    connect(openPill, &QAbstractButton::clicked, this, &BomEmptyView::openRequested);

    recentPill = new BomPillButton(BomPillButton::Style::Soft, pillParent);
    recentPill->setTrailingGlyph(BomGlyph::ChevronDown);
    connect(recentPill, &QAbstractButton::clicked, this, &BomEmptyView::showRecentMenu);

    // A drop on a pill counts as a drop on the window
    for (BomPillButton *pill : { openPill.data(), recentPill.data() }) {
        pill->setAcceptDrops(true);
        pill->installEventFilter(this);
    }

    menu = new QMenu(this);
    connect(menu, &QMenu::triggered, this, [this](QAction *action) {
        const QString filePath = action->data().toString();
        if (!filePath.isEmpty())
            emit recentRequested(filePath);
    });

    if (parent)
        parent->installEventFilter(this);
    connect(BomTheme::notifier(), &BomThemeNotifier::changed, this,
            QOverload<>::of(&QWidget::update));

    retranslate();
}

BomEmptyView::~BomEmptyView()
{
    // The pills belong to the parent, so they would outlive the guide
    delete openPill.data();
    delete recentPill.data();
}

void BomEmptyView::setTopInset(int inset)
{
    if (inset == topInset)
        return;
    topInset = inset;
    relayout();
}

void BomEmptyView::setBackgroundColor(const QColor &color)
{
    if (color == backgroundColor)
        return;
    backgroundColor = color;

    const BomPillButton::Tone tone = !backgroundColor.isValid() ? BomPillButton::Tone::Theme
            : usesDarkPalette()                                 ? BomPillButton::Tone::Dark
                                                                : BomPillButton::Tone::Light;
    openPill->setTone(tone);
    recentPill->setTone(tone);
    update();
}

void BomEmptyView::setOpenShortcut(const QKeySequence &shortcut)
{
    openShortcut = shortcut;
    updateOpenToolTip();
}

QAbstractButton *BomEmptyView::openButton() const
{
    return openPill;
}

QAbstractButton *BomEmptyView::recentButton() const
{
    return recentPill;
}

void BomEmptyView::fillRecentMenu()
{
    menu->clear();

    QList<ActionManager::SRecent> recents;
    if (qvApp) {
        // Read it again, as other windows add to it, and drop files that have gone since. Reading
        // is skipped while a save is pending, so check the files either way.
        auto &actionManager = qvApp->getActionManager();
        actionManager.loadRecentsList();
        actionManager.auditRecentsList();
        recents = actionManager.getRecentsList();
    }

    for (int i = 0; i < recents.size() && i < MaxRecents; ++i) {
        QString name = recents.at(i).fileName;
        // A file name is not a mnemonic
        name.replace(QLatin1Char('&'), QLatin1String("&&"));
        QAction *action = menu->addAction(name);
        action->setData(recents.at(i).filePath);
    }

    if (menu->isEmpty())
        menu->addAction(tr("No recent photos"))->setEnabled(false);
}

QString BomEmptyView::formatsText()
{
    // The copy the owner approved in the PoC (2026-12-02), word for word. Format names read the
    // same in every language, so it isn't translated.
    return QStringLiteral(
            "JPEG \u00B7 HEIC \u00B7 PNG \u00B7 GIF \u00B7 WebP \u00B7 AVIF \u00B7 RAW");
}

void BomEmptyView::relayout()
{
    const QWidget *host = parentWidget();
    const QSize area = host ? host->size() : size();
    // The area below the titlebar
    const int freeHeight = area.height() - topInset;
    const auto fitsInside = [&](int width, int height, int margin) {
        return width <= area.width() - 2 * margin && height <= freeHeight - 2 * margin;
    };

    // The first way of setting the pills that fits: side by side with their words, one above the
    // other, or round icon-only buttons side by side (their words stay in the tooltips and for
    // screen readers). If even those don't fit, they stay centred.
    const int openWidth = openPill->labelledSizeHint().width();
    const int recentWidth = recentPill->labelledSizeHint().width();
    const int roundWidth = 2 * BomPillButton::Height + PillSpacing;
    bool stacked = false;
    bool iconsOnly = false;
    if (!fitsInside(openWidth + PillSpacing + recentWidth, BomPillButton::Height, PillMargin)) {
        stacked = fitsInside(qMax(openWidth, recentWidth), 2 * BomPillButton::Height + PillSpacing,
                             PillMargin);
        iconsOnly = !stacked;
    }
    openPill->setIconOnly(iconsOnly);
    recentPill->setIconOnly(iconsOnly);
    const QSize openSize = openPill->sizeHint();
    const QSize recentSize = recentPill->sizeHint();
    openPill->resize(openSize);
    recentPill->resize(recentSize);
    const int pillsWidth = iconsOnly ? roundWidth
            : stacked                ? qMax(openWidth, recentWidth)
                                     : openWidth + PillSpacing + recentWidth;
    const int pillsHeight =
            stacked ? 2 * BomPillButton::Height + PillSpacing : BomPillButton::Height;

    const QFontMetricsF sentenceMetrics(sentenceFont(this));
    const int firstWidth = qCeil(sentenceMetrics.horizontalAdvance(firstLine));
    const int secondWidth = qCeil(sentenceMetrics.horizontalAdvance(secondLine));
    const QFontMetricsF formatsMetrics(formatsFont(this));
    const int formatsWidth = qCeil(formatsMetrics.horizontalAdvance(formatsText()));
    const int formatsHeight = qCeil(formatsMetrics.height());

    // Leave parts out, in this order, until the block fits inside the margins: the formats line,
    // the icon, the sentence's second line, then its first. The pills always stay.
    bool showsFormats = true;
    bool showsIcon = true;
    lineCount = 2;
    const auto showsMore = [&]() { return showsFormats || showsIcon || lineCount > 0; };
    const auto blockWidth = [&]() {
        int width = pillsWidth;
        if (showsIcon)
            width = qMax(width, static_cast<int>(IconSize));
        if (lineCount > 0)
            width = qMax(width, firstWidth);
        if (lineCount > 1)
            width = qMax(width, secondWidth);
        if (showsFormats)
            width = qMax(width, formatsWidth);
        return width;
    };
    const auto blockHeight = [&]() {
        int height = pillsHeight;
        if (showsIcon)
            height += IconSize + IconToSentence;
        if (lineCount > 0)
            height += lineCount * LineSpacing + SentenceToPills;
        if (showsFormats)
            height += PillsToFormats + formatsHeight;
        return height;
    };
    const auto fits = [&]() {
        return !showsMore() || fitsInside(blockWidth(), blockHeight(), EdgeMargin);
    };
    if (!fits())
        showsFormats = false;
    if (!fits())
        showsIcon = false;
    if (!fits())
        lineCount = 1;
    if (!fits())
        lineCount = 0;

    const int contentWidth = blockWidth();
    const int contentHeight = blockHeight();
    resize(contentWidth + 2 * ShadowRoom, contentHeight + 2 * ShadowRoom);

    // Each part centred in the content, which starts ShadowRoom in
    const auto centredLeft = [&](int width) { return ShadowRoom + (contentWidth - width) / 2; };
    int y = ShadowRoom;
    iconArea = QRect();
    if (showsIcon) {
        iconArea = QRect(centredLeft(IconSize), y, IconSize, IconSize);
        y += IconSize + IconToSentence;
    }
    sentenceArea = QRect();
    if (lineCount > 0) {
        const int sentenceWidth = lineCount > 1 ? qMax(firstWidth, secondWidth) : firstWidth;
        sentenceArea = QRect(centredLeft(sentenceWidth), y, sentenceWidth, lineCount * LineSpacing);
        y += lineCount * LineSpacing + SentenceToPills;
    }
    const int pillsTop = y;
    y += pillsHeight + PillsToFormats;
    formatsArea = showsFormats ? QRect(centredLeft(formatsWidth), y, formatsWidth, formatsHeight)
                               : QRect();

    // Place the content, not the shadow room: centred across, so a block that fits keeps at least
    // the margin on both sides, and a little above the middle of the free area inside the margins.
    // When even the round pills don't fit, just centred, cut off evenly.
    if (host) {
        const int margin = showsMore() ? EdgeMargin : PillMargin;
        int top = halfDown(freeHeight - contentHeight);
        if (fitsInside(contentWidth, contentHeight, margin)) {
            top -= OpticalLift;
            top = qMin(top, freeHeight - margin - contentHeight);
            top = qMax(top, margin);
        }
        const int left = halfDown(area.width() - contentWidth);
        move(left - ShadowRoom, topInset + top - ShadowRoom);
    }

    // The pills sit in the parent, over the guide
    const QPoint origin = openPill->parentWidget() == this ? QPoint() : pos();
    if (stacked) {
        openPill->move(origin + QPoint(centredLeft(openSize.width()), pillsTop));
        recentPill->move(origin
                         + QPoint(centredLeft(recentSize.width()),
                                  pillsTop + BomPillButton::Height + PillSpacing));
    } else {
        const int left = centredLeft(pillsWidth);
        openPill->move(origin + QPoint(left, pillsTop));
        recentPill->move(origin + QPoint(left + openSize.width() + PillSpacing, pillsTop));
    }
    openPill->raise();
    recentPill->raise();
    update();
}

void BomEmptyView::setVisible(bool visible)
{
    QWidget::setVisible(visible);
    if (openPill)
        openPill->setVisible(visible);
    if (recentPill)
        recentPill->setVisible(visible);
}

bool BomEmptyView::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == parentWidget() && event->type() == QEvent::Resize) {
        relayout();
    } else if (watched == openPill || watched == recentPill) {
        switch (event->type()) {
        case QEvent::DragEnter:
        case QEvent::DragMove: {
            auto *dragEvent = static_cast<QDragMoveEvent *>(event);
            if (dragEvent->mimeData()->hasUrls())
                dragEvent->acceptProposedAction();
            return true;
        }
        case QEvent::Drop: {
            auto *dropEvent = static_cast<QDropEvent *>(event);
            dropEvent->acceptProposedAction();
            emit mimeDataDropped(dropEvent->mimeData());
            return true;
        }
        default:
            break;
        }
    }
    return QWidget::eventFilter(watched, event);
}

bool BomEmptyView::usesDarkPalette() const
{
    if (!backgroundColor.isValid())
        return BomTheme::isDark();

    // On the user's colour: the palette its brightness suggests, unless that palette's ink doesn't
    // stand out from it (a saturated colour near the middle), then the other one
    const bool dark = QVApplication::getPerceivedBrightness(backgroundColor) < 0.5;
    if (contrastRatio(BomTheme::paletteFor(dark).ink, backgroundColor) < MinimumContrast)
        return !dark;
    return dark;
}

void BomEmptyView::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)

    const bool dark = usesDarkPalette();
    const BomTheme::Palette colors = BomTheme::paletteFor(dark);
    const int shadowAlpha = dark ? DarkShadowAlpha : LightShadowAlpha;

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);

    // The flower floats on its shadow
    if (!iconArea.isNull()) {
        const qreal tileInset = IconSize * IconTileInset;
        const QRectF tile = QRectF(iconArea).adjusted(tileInset, tileInset, -tileInset, -tileInset);
        drawSoftShadow(painter, tile, tile.width() * IconTileRadius, shadowAlpha, IconShadowBlur,
                       IconShadowOffset);
        painter.drawPixmap(iconArea.topLeft(), iconPixmap(painter.device()->devicePixelRatioF()));
    }

    // Two beats, each line centred in its 34: what to do in ink, the other way in faint. On a
    // colour of the user's own, the quieter text steps up until it reads.
    QColor secondLineColor = colors.faint;
    QColor formatsColor = colors.muted;
    if (backgroundColor.isValid()) {
        secondLineColor =
                firstReadable({ colors.faint, colors.muted, colors.ink }, backgroundColor);
        formatsColor = firstReadable({ colors.muted, colors.ink }, backgroundColor);
    }
    const QFont font = sentenceFont(this);
    const QFontMetricsF metrics(font);
    painter.setFont(font);
    const qreal middle = width() / 2.0;
    const QString lines[] = { firstLine, secondLine };
    const QColor lineColors[] = { colors.ink, secondLineColor };
    for (int i = 0; i < lineCount; ++i) {
        const qreal top = sentenceArea.top() + i * LineSpacing;
        const qreal baseline =
                top + (LineSpacing - metrics.ascent() - metrics.descent()) / 2 + metrics.ascent();
        painter.setPen(lineColors[i]);
        painter.drawText(QPointF(middle - metrics.horizontalAdvance(lines[i]) / 2, baseline),
                         lines[i]);
    }

    // The ink pill floats too, under its own painting; the grey pill is flat
    const QPoint origin = openPill->parentWidget() == this ? QPoint() : pos();
    drawSoftShadow(painter, QRectF(openPill->geometry().translated(-origin)),
                   openPill->height() / 2.0, shadowAlpha, PillShadowBlur, PillShadowOffset);

    if (!formatsArea.isNull()) {
        painter.setFont(formatsFont(this));
        painter.setPen(formatsColor);
        painter.drawText(formatsArea, Qt::AlignCenter, formatsText());
    }
}

void BomEmptyView::showEvent(QShowEvent *event)
{
    relayout();
    QWidget::showEvent(event);
}

void BomEmptyView::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(event);
}

void BomEmptyView::retranslate()
{
    firstLine = tr("Drag a photo here.");
    secondLine = tr("Or pick one to open.");
    // The sentence and formats are painted, so tell screen readers here
    setAccessibleName(firstLine + QLatin1Char(' ') + secondLine);
    setAccessibleDescription(formatsText());

    openPill->setText(tr("Open Photo"));
    openPill->setAccessibleName(openPill->text());
    updateOpenToolTip();

    recentPill->setText(tr("Recent"));
    recentPill->setAccessibleName(recentPill->text());
    recentPill->setToolTip(tr("Photos you opened recently"));
    recentPill->setAccessibleDescription(recentPill->toolTip());

    relayout();
}

void BomEmptyView::updateOpenToolTip()
{
    const QString shortcut = openShortcut.toString(QKeySequence::NativeText);
    openPill->setToolTip(shortcut.isEmpty()
                                 ? openPill->text()
                                 : QStringLiteral("%1 (%2)").arg(openPill->text(), shortcut));
}

void BomEmptyView::showRecentMenu()
{
    fillRecentMenu();

    const QPoint belowPill(0, recentPill->height() + 6);
#ifdef COCOA_LOADED
    // A native menu, like the window's context menu
    QWindow *windowHandle = window()->windowHandle();
    if (windowHandle && QGuiApplication::platformName() == QLatin1String("cocoa")) {
        QVCocoaFunctions::showMenu(menu, recentPill->mapTo(window(), belowPill), windowHandle);
        return;
    }
#endif
    menu->popup(recentPill->mapToGlobal(belowPill));
}

const QPixmap &BomEmptyView::iconPixmap(qreal devicePixelRatio)
{
    if (iconCache.isNull() || !qFuzzyCompare(iconCache.devicePixelRatio(), devicePixelRatio)) {
        const int pixels = qCeil(IconSize * devicePixelRatio);
        QImage image(pixels, pixels, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QSvgRenderer renderer(QStringLiteral(":/brand/bom-icon.svg"));
        QPainter painter(&image);
        renderer.render(&painter);
        painter.end();
        iconCache = QPixmap::fromImage(image);
        iconCache.setDevicePixelRatio(devicePixelRatio);
    }
    return iconCache;
}
