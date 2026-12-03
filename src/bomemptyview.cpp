#include "bomemptyview.h"
#include "bomdefaultappprompt.h"
#include "bomglyphs.h"
#include "bompillbutton.h"
#include "bomshadow.h"
#include "bomtheme.h"
#include "bomupdatenotice.h"
#include "qvapplication.h"
#include "qvcocoafunctions.h"

#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QHelpEvent>
#include <QImage>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QSvgRenderer>
#include <QToolTip>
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

QPointF globalPosition(const QMouseEvent *event)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return event->globalPosition();
#else
    return event->screenPos();
#endif
}

QPointF widgetPosition(const QWidget *widget, const QPointF &globalPos)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return widget->mapFromGlobal(globalPos);
#else
    return widget->mapFromGlobal(globalPos.toPoint());
#endif
}

QPointF dropPosition(const QDropEvent *event)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return event->position();
#else
    return event->posF();
#endif
}

// Passes a mouse event on to another widget, at the same place on the screen
void sendMouseEvent(QMouseEvent *event, QWidget *receiver)
{
    const QPointF global = globalPosition(event);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QMouseEvent passed(event->type(), widgetPosition(receiver, global), event->scenePosition(),
                       global, event->button(), event->buttons(), event->modifiers(),
                       event->pointingDevice());
#else
    QMouseEvent passed(event->type(), widgetPosition(receiver, global), event->windowPos(), global,
                       event->button(), event->buttons(), event->modifiers(), event->source());
#endif
    passed.setTimestamp(event->timestamp());
    QCoreApplication::sendEvent(receiver, &passed);
    event->setAccepted(passed.isAccepted());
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

    prompt = new BomDefaultAppPrompt(this, pillParent);
    connect(prompt, &BomDefaultAppPrompt::relayoutRequested, this, &BomEmptyView::placePrompt);
    notice = new BomUpdateNotice(this, pillParent);
    connect(notice, &BomUpdateNotice::relayoutRequested, this, &BomEmptyView::placePrompt);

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
    delete prompt.data();
    delete notice.data();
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
    // The notices' links are bare words on the canvas, like the formats line
    const QColor linkColor = backgroundColor.isValid() ? quietColor() : QColor();
    prompt->setTone(tone, linkColor);
    notice->setTone(tone, linkColor);
    update();
}

void BomEmptyView::setOpenShortcut(const QKeySequence &shortcut)
{
    openShortcut = shortcut;
    updateOpenToolTip();
}

void BomEmptyView::setCanvas(QWidget *newCanvas)
{
    cancelPress();
    if (canvas)
        canvas->removeEventFilter(this);
    canvas = newCanvas;
    canvasDragOpen = false;
    if (canvas)
        canvas->installEventFilter(this);
    // Qt then hands the canvas everything over the pills, corners included, and the guide sorts it
    // by the pills' shapes; their painting and focus ring stay whole
    for (BomPillButton *pill : buttons())
        pill->setAttribute(Qt::WA_TransparentForMouseEvents, canvas != nullptr);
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
    blockInParent =
            QRect(pos() + QPoint(ShadowRoom, ShadowRoom), QSize(contentWidth, contentHeight));
    placePrompt();
    update();
}

void BomEmptyView::placePrompt()
{
    const QWidget *host = parentWidget();
    if (!prompt || !host)
        return;
    const QRect freeArea(0, topInset, host->width(), host->height() - topInset);
    const bool shown = isVisibleTo(host);
    prompt->place(shown, freeArea, blockInParent);
    // One notice at a time: word of a newer version once the offer gives the row up
    if (notice)
        notice->place(shown && !prompt->holdsRow(), freeArea, blockInParent);
}

BomDefaultAppPrompt *BomEmptyView::defaultAppPrompt() const
{
    return prompt;
}

BomUpdateNotice *BomEmptyView::updateNotice() const
{
    return notice;
}

QList<BomPillButton *> BomEmptyView::buttons() const
{
    QList<BomPillButton *> list;
    for (BomPillButton *pill : { openPill.data(), recentPill.data() }) {
        if (pill)
            list.append(pill);
    }
    for (BomNoticeRow *row : { static_cast<BomNoticeRow *>(prompt.data()),
                               static_cast<BomNoticeRow *>(notice.data()) }) {
        if (row) {
            list.append(row->actionButton());
            list.append(row->notNowButton());
        }
    }
    return list;
}

void BomEmptyView::setVisible(bool visible)
{
    if (!visible) {
        cancelPress();
        hideToolTip();
    }
    QWidget::setVisible(visible);
    for (BomPillButton *pill : { openPill.data(), recentPill.data() }) {
        if (!pill)
            continue;
        pill->setVisible(visible);
        if (!visible)
            pill->setHovered(false);
    }
    // The prompt follows the guide, where it has room
    placePrompt();
}

void BomEmptyView::cancelPress()
{
    const QPointer<BomPillButton> pill = pressedPill;
    pressedPill = nullptr;
    pressedButton = Qt::NoButton;
    if (!pill)
        return;

    // A release well off its shape: QAbstractButton forgets the press and comes up, no click
    const QPoint away(-pill->width(), -pill->height());
    const QPoint global = pill->mapToGlobal(away);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(away),
                        QPointF(pill->mapTo(pill->window(), away)), QPointF(global), Qt::LeftButton,
                        Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(pill, &release);
    pill->setDown(false);
}

void BomEmptyView::hideToolTip()
{
    if (!toolTipPill)
        return;
    toolTipPill = nullptr;
    QToolTip::hideText();
}

void BomEmptyView::watchWindow(QWindow *newWindow)
{
    if (newWindow == watchedWindow)
        return;
    if (watchedWindow)
        watchedWindow->removeEventFilter(this);
    watchedWindow = newWindow;
    if (watchedWindow)
        watchedWindow->installEventFilter(this);
}

void BomEmptyView::filterWindowEvent(QEvent *event)
{
    switch (event->type()) {
    case QEvent::MouseMove: {
        auto *mouseEvent = static_cast<QMouseEvent *>(event);
        // The button went up somewhere the guide never heard of
        if (pressedPill && !(mouseEvent->buttons() & pressedButton))
            cancelPress();
        if (pressedPill)
            return;
        BomPillButton *pill = pillAt(globalPosition(mouseEvent));
        for (BomPillButton *button : buttons())
            button->setHovered(button == pill);
        if (toolTipPill && pill != toolTipPill)
            hideToolTip();
        return;
    }
    case QEvent::Leave:
        for (BomPillButton *button : buttons())
            button->setHovered(false);
        hideToolTip();
        return;
    default:
        return;
    }
}

void BomEmptyView::sendDragToCanvas(QEvent::Type type, const QDropEvent *like)
{
    sendingToCanvas = true;
    if (type == QEvent::DragLeave) {
        QDragLeaveEvent leave;
        QCoreApplication::sendEvent(canvas, &leave);
    } else {
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
        const QPointF position = dropPosition(like);
#else
        const QPoint position = dropPosition(like).toPoint();
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        QDragEnterEvent enter(position, like->possibleActions(), like->mimeData(), like->buttons(),
                              like->modifiers());
#else
        QDragEnterEvent enter(position, like->possibleActions(), like->mimeData(),
                              like->mouseButtons(), like->keyboardModifiers());
#endif
        QCoreApplication::sendEvent(canvas, &enter);
    }
    sendingToCanvas = false;
}

BomPillButton *BomEmptyView::pillAt(const QPointF &globalPos) const
{
    if (isHidden())
        return nullptr;
    const QList<BomPillButton *> pills = buttons();
    for (BomPillButton *pill : pills) {
        if (!pill->isHidden() && pill->shapeContains(widgetPosition(pill, globalPos)))
            return pill;
    }
    return nullptr;
}

bool BomEmptyView::filterCanvasEvent(QEvent *event)
{
    switch (event->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick: {
        // A left button going down on a pill's shape is the pill's, with that button's moves and
        // release. Every other button, and the left one anywhere else, stays the canvas's.
        auto *mouseEvent = static_cast<QMouseEvent *>(event);
        hideToolTip();
        if (pressedPill || mouseEvent->button() != Qt::LeftButton)
            return false;
        BomPillButton *pill = pillAt(globalPosition(mouseEvent));
        if (!pill)
            return false;
        pressedPill = pill;
        pressedButton = mouseEvent->button();
        sendMouseEvent(mouseEvent, pill);
        return true;
    }
    case QEvent::MouseMove: {
        auto *mouseEvent = static_cast<QMouseEvent *>(event);
        if (!pressedPill)
            return false;
        if (!(mouseEvent->buttons() & pressedButton)) {
            // Its release went missing: the press is over
            cancelPress();
            return false;
        }
        // The pill decides by its shape whether it still looks pressed
        sendMouseEvent(mouseEvent, pressedPill);
        return true;
    }
    case QEvent::MouseButtonRelease: {
        auto *mouseEvent = static_cast<QMouseEvent *>(event);
        if (!pressedPill || mouseEvent->button() != pressedButton)
            return false;
        // The pill clicks only if the button comes up on its shape too
        const QPointer<BomPillButton> pill = pressedPill;
        pressedPill = nullptr;
        pressedButton = Qt::NoButton;
        sendMouseEvent(mouseEvent, pill);
        if (pill)
            pill->setDown(false);
        return true;
    }
    case QEvent::ToolTip: {
        auto *helpEvent = static_cast<QHelpEvent *>(event);
        BomPillButton *pill = pillAt(helpEvent->globalPos());
        if (!pill) {
            hideToolTip();
            return false;
        }
        toolTipPill = pill;
        QToolTip::showText(helpEvent->globalPos(), pill->toolTip(), pill);
        return true;
    }
    // Drags: the graphics view keeps its own record of a drag from its enter to its leave or drop
    // and complains about a leave without an enter. Drags that stay on the pills never reach it;
    // drags that cross between the canvas and a pill are evened out here. Events reach the canvas
    // through QApplication, which also tracks the window's drag target, so only these balanced
    // sequences are safe: a leave sent while the drag goes on would clear that target and lose the
    // drop. The one leave the guide sends is after a pill has taken the drop.
    case QEvent::DragEnter:
    case QEvent::DragMove: {
        if (sendingToCanvas)
            return false;
        auto *dragEvent = static_cast<QDragMoveEvent *>(event);
        if (pillAt(canvas->mapToGlobal(dropPosition(dragEvent).toPoint()))) {
            if (dragEvent->mimeData()->hasUrls())
                dragEvent->acceptProposedAction();
            else
                dragEvent->ignore();
            return true;
        }
        // From a pill onto the canvas: the canvas has its enter first
        if (event->type() == QEvent::DragMove && !canvasDragOpen)
            sendDragToCanvas(QEvent::DragEnter, dragEvent);
        canvasDragOpen = true;
        return false;
    }
    case QEvent::DragLeave:
        if (sendingToCanvas)
            return false;
        // A drag that only ever was on the pills: the canvas never heard of it
        if (!canvasDragOpen)
            return true;
        canvasDragOpen = false;
        return false;
    case QEvent::Drop: {
        if (sendingToCanvas)
            return false;
        auto *dropEvent = static_cast<QDropEvent *>(event);
        if (!pillAt(canvas->mapToGlobal(dropPosition(dropEvent).toPoint()))) {
            if (!canvasDragOpen)
                sendDragToCanvas(QEvent::DragEnter, dropEvent);
            canvasDragOpen = false;
            return false;
        }
        // A drop on a pill counts as a drop on the window
        dropEvent->acceptProposedAction();
        emit mimeDataDropped(dropEvent->mimeData());
        // The canvas saw this drag come in: now that the drop is done, tell it the drag left
        if (canvasDragOpen) {
            canvasDragOpen = false;
            sendDragToCanvas(QEvent::DragLeave, dropEvent);
        }
        return true;
    }
    default:
        return false;
    }
}

bool BomEmptyView::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == parentWidget() && event->type() == QEvent::Resize)
        relayout();
    else if (canvas && watched == canvas && filterCanvasEvent(event))
        return true;
    else if (watchedWindow && watched == watchedWindow)
        filterWindowEvent(event);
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

QColor BomEmptyView::quietColor() const
{
    const BomTheme::Palette colors = BomTheme::paletteFor(usesDarkPalette());
    if (!backgroundColor.isValid())
        return colors.muted;
    return firstReadable({ colors.muted, colors.ink }, backgroundColor);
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
    if (backgroundColor.isValid()) {
        secondLineColor =
                firstReadable({ colors.faint, colors.muted, colors.ink }, backgroundColor);
    }
    const QColor formatsColor = quietColor();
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
    watchWindow(window()->windowHandle());
    QWidget::showEvent(event);
}

void BomEmptyView::hideEvent(QHideEvent *event)
{
    cancelPress();
    hideToolTip();
    for (BomPillButton *button : buttons())
        button->setHovered(false);
    watchWindow(nullptr);
    QWidget::hideEvent(event);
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
