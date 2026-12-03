#include "bomcontrolbar.h"
#include "bomfloatingface.h"
#include "bomglyphs.h"
#include "bomshadow.h"
#include "bomtheme.h"

#include <QAbstractButton>
#include <QCoreApplication>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFocusEvent>
#include <QFontMetricsF>
#include <QHelpEvent>
#include <QHoverEvent>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <QWindow>
#include <QtMath>

namespace {

// Spacing, as in the approved PoC: 6 from the bar's ends to the buttons, 2 between neighbours and
// 2 + 11 between groups, with a hairline separator 20 tall in the middle of that gap. Spec §6.1's
// "구분선 앞뒤 11" is read as that 11 (13 in all), the approved look; 11 on each side would make
// the bar about 20 wider than the approved shots. The compact bar has 4, none and 9.
constexpr int Padding = 6;
constexpr int Gap = 2;
constexpr int GroupGap = 13;
constexpr int CompactPadding = 4;
constexpr int CompactGap = 0;
constexpr int CompactGroupGap = 9;
constexpr int SeparatorHeight = 20;

// Inside a button with words: 12 to the glyph, then the glyph, 6, the words and 13
constexpr int LabelLeft = 12;
constexpr int LabelRight = 13;

// Room on each side of the position's digits
constexpr int PositionPadding = 4;

// The bar floats (spec §6.1): blur 16, down 6, black 25% in light and 59% in dark
constexpr int LightShadowAlpha = 64;
constexpr int DarkShadowAlpha = 150;
constexpr qreal ShadowBlur = 16;
constexpr qreal ShadowOffset = 6;

// Type (spec §6.1): buttons 13pt/600/-0.005em, the position 13pt/500 with tabular digits
QFont labelFont(const QPaintDevice *device)
{
    return BomTheme::font(device, 13, 600, -0.005);
}

QFont positionFont(const QPaintDevice *device)
{
    return BomTheme::font(device, 13, 500, 0, true);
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
    return QPointF(widget->mapFromGlobal(globalPos.toPoint()));
#endif
}

// Half, rounded down also below zero
int halfDown(int value)
{
    return value >= 0 ? value / 2 : -((1 - value) / 2);
}

// The groups of the bar, left to right: Previous, the position and Next; Rotate, Share and
// Delete; Info. PositionItem stands for the position among the buttons.
constexpr int PositionItem = -1;
const QVector<QVector<int>> &barGroups()
{
    using B = BomControlBar::Button;
    static const QVector<QVector<int>> groups = {
        { int(B::Previous), PositionItem, int(B::Next) },
        { int(B::Rotate), int(B::Share), int(B::Delete) },
        { int(B::Info) },
    };
    return groups;
}

} // namespace

// A button in the bar: its glyph, with or without its words, on the hover fill while the mouse is
// on it (and for Info, while the panel is open). It paints as much as the bar shows.
class BomBarButton : public QAbstractButton
{
public:
    BomBarButton(BomControlBar *bar, BomGlyph glyph) : QAbstractButton(bar), bar(bar), glyph(glyph)
    {
        setAttribute(Qt::WA_Hover);
        // Tab reaches it (on macOS with full keyboard access); a click leaves the focus with the
        // photo, whose keys page through the folder
        setFocusPolicy(Qt::TabFocus);
    }

    void setShowsLabel(bool shows)
    {
        if (shows == showsLabel)
            return;
        showsLabel = shows;
        update();
    }

    bool showsLabelNow() const { return showsLabel; }

    // The width with its words: 12, the glyph, 6, the words, 13
    int labelledWidth() const
    {
        const QFontMetricsF metrics(labelFont(this));
        return qCeil(LabelLeft + BomControlBar::GlyphSize + BomControlBar::GlyphGap
                     + metrics.horizontalAdvance(text()) + LabelRight);
    }

    bool isHovered() const { return hovered; }

    void setHovered(bool newHovered)
    {
        if (newHovered == hovered)
            return;
        hovered = newHovered;
        update();
    }

    bool hasKeyboardFocus() const { return hasFocus() && focusFromKeyboard; }

protected:
    bool hitButton(const QPoint &pos) const override
    {
        return bomPillContains(QSizeF(size()), QPointF(pos));
    }

    bool event(QEvent *event) override
    {
        switch (event->type()) {
        case QEvent::HoverEnter:
        case QEvent::HoverMove: {
            const auto *hoverEvent = static_cast<QHoverEvent *>(event);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            setHovered(bomPillContains(QSizeF(size()), hoverEvent->position()));
#else
            setHovered(bomPillContains(QSizeF(size()), hoverEvent->posF()));
#endif
            break;
        }
        case QEvent::HoverLeave:
            setHovered(false);
            break;
        case QEvent::Hide:
            // Hidden mid-press: come back up, so the release after it shows again doesn't click
            setDown(false);
            setHovered(false);
            break;
        case QEvent::ToolTip:
            // Only over the button's own shape
            if (!bomPillContains(QSizeF(size()),
                                 QPointF(static_cast<QHelpEvent *>(event)->pos()))) {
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

        const qreal amount = bar->revealAmount();
        if (amount <= 0)
            return;

        const BomTheme::Palette colors = BomTheme::palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::TextAntialiasing);
        painter.setOpacity(amount);

        const QRectF pill = rect();
        const qreal radius = pill.height() / 2;
        if (isEnabled() && (hovered || isDown() || isChecked())) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(colors.hover);
            painter.drawRoundedRect(pill, radius, radius);
            // Held down: a step darker (or lighter, in dark)
            if (isDown())
                painter.drawRoundedRect(pill, radius, radius);
        }
        if (hasKeyboardFocus()) {
            painter.setPen(QPen(palette().color(QPalette::Highlight), 2));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(pill.adjusted(1, 1, -1, -1), radius - 1, radius - 1);
        }

        const QColor foreground = isEnabled() ? colors.ink : colors.faint;
        const qreal glyphSize = BomControlBar::GlyphSize;
        const qreal glyphTop = (height() - glyphSize) / 2;
        if (!showsLabel) {
            drawGlyph(painter, glyph,
                      QRectF((width() - glyphSize) / 2, glyphTop, glyphSize, glyphSize),
                      foreground);
            return;
        }

        drawGlyph(painter, glyph, QRectF(LabelLeft, glyphTop, glyphSize, glyphSize), foreground);
        const QFont font = labelFont(this);
        const QFontMetricsF metrics(font);
        painter.setFont(font);
        painter.setPen(foreground);
        painter.drawText(QPointF(LabelLeft + glyphSize + BomControlBar::GlyphGap,
                                 height() / 2.0 + (metrics.ascent() - metrics.descent()) / 2),
                         text());
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        // Space is QAbstractButton's; Return and Enter press it too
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
        switch (event->reason()) {
        case Qt::TabFocusReason:
        case Qt::BacktabFocusReason:
        case Qt::ShortcutFocusReason:
            focusFromKeyboard = true;
            break;
        case Qt::ActiveWindowFocusReason:
        case Qt::PopupFocusReason:
        case Qt::MenuBarFocusReason:
            break;
        default:
            focusFromKeyboard = false;
            break;
        }
        QAbstractButton::focusInEvent(event);
        update();
    }

private:
    BomControlBar *bar;
    BomGlyph glyph;
    bool showsLabel = false;
    bool hovered = false;
    bool focusFromKeyboard = false;
};

BomControlBar::BomControlBar(QWidget *parent) : QWidget(parent)
{
    setAcceptDrops(true);
    setFocusPolicy(Qt::NoFocus);

    const BomGlyph glyphs[] = { BomGlyph::Previous, BomGlyph::Next,  BomGlyph::Rotate,
                                BomGlyph::Share,    BomGlyph::Trash, BomGlyph::Info };
    for (int i = 0; i < 6; ++i) {
        buttons[i] = new BomBarButton(this, glyphs[i]);
        buttons[i]->installEventFilter(this);
    }
    buttons[int(Button::Info)]->setCheckable(true);

    connect(buttons[int(Button::Previous)], &QAbstractButton::clicked, this,
            &BomControlBar::previousRequested);
    connect(buttons[int(Button::Next)], &QAbstractButton::clicked, this,
            &BomControlBar::nextRequested);
    connect(buttons[int(Button::Rotate)], &QAbstractButton::clicked, this,
            &BomControlBar::rotateRequested);
    connect(buttons[int(Button::Share)], &QAbstractButton::clicked, this,
            &BomControlBar::shareRequested);
    connect(buttons[int(Button::Delete)], &QAbstractButton::clicked, this,
            &BomControlBar::deleteRequested);
    connect(buttons[int(Button::Info)], &QAbstractButton::clicked, this,
            &BomControlBar::infoToggled);

    face = new BomFloatingFace(
            this, [this](QPainter &painter, const QRectF &pill) { paintFace(painter, pill); });

    // To the millisecond: a coarse timer may fire up to 5% early, 2.1 s instead of 2.2
    idleTimer.setSingleShot(true);
    idleTimer.setTimerType(Qt::PreciseTimer);
    idleTimer.setInterval(IdleMsec);
    leaveTimer.setSingleShot(true);
    leaveTimer.setTimerType(Qt::PreciseTimer);
    leaveTimer.setInterval(LeaveMsec);
    const auto timedOut = [this]() {
        if (isHeld())
            idleTimer.start();
        else
            conceal();
    };
    connect(&idleTimer, &QTimer::timeout, this, timedOut);
    connect(&leaveTimer, &QTimer::timeout, this, timedOut);

    unavailableTimer.setSingleShot(true);
    unavailableTimer.setInterval(0);
    connect(&unavailableTimer, &QTimer::timeout, this, [this]() {
        if (!available)
            hideNow();
    });

    connect(&fade, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
        opacity = value.toReal();
        repaintAll();
        emit placementChanged();
    });
    connect(&fade, &QVariantAnimation::finished, this, [this]() {
        if (!revealed)
            applyVisible(false);
    });

    if (parent)
        parent->installEventFilter(this);
    if (QWindow *handle = window()->windowHandle())
        watchWindow(handle);
    connect(BomTheme::notifier(), &BomThemeNotifier::changed, this, &BomControlBar::repaintAll);

    // Hidden until the mouse moves
    QWidget::setVisible(false);
    face->follow();
    retranslate();
}

BomControlBar::~BomControlBar()
{
    // The face belongs to the parent, so it would outlive the bar
    delete face.data();
}

void BomControlBar::setPosition(int newIndex, int newCount)
{
    if (newIndex == index && newCount == count)
        return;
    index = newIndex;
    count = newCount;
    updatePositionText();
    relayout();
}

QString BomControlBar::positionText() const
{
    return position;
}

void BomControlBar::setInfoOpen(bool open)
{
    buttons[int(Button::Info)]->setChecked(open);
}

bool BomControlBar::isInfoOpen() const
{
    return buttons[int(Button::Info)]->isChecked();
}

QRect BomControlBar::barRect() const
{
    return pillRect;
}

void BomControlBar::setArea(const QRect &newArea)
{
    if (hasArea && newArea == areaRect)
        return;
    areaRect = newArea;
    hasArea = true;
    relayout();
}

QRect BomControlBar::area() const
{
    if (hasArea)
        return areaRect;
    return parentWidget() ? parentWidget()->rect() : QRect(QPoint(), size());
}

void BomControlBar::setAvailable(bool newAvailable)
{
    available = newAvailable;
    if (available)
        unavailableTimer.stop();
    else if (revealed || !isHidden())
        unavailableTimer.start();
}

void BomControlBar::setCanvas(QWidget *newCanvas)
{
    canvas = newCanvas;
}

void BomControlBar::reveal()
{
    if (!available || mode == Layout::Hidden)
        return;
    leaveTimer.stop();
    idleTimer.start();
    if (revealed)
        return;
    revealed = true;
    applyVisible(true);
    fadeTo(1);
}

void BomControlBar::conceal()
{
    idleTimer.stop();
    leaveTimer.stop();
    if (!revealed)
        return;
    revealed = false;
    fadeTo(0);
}

void BomControlBar::setShortcut(Button which, const QKeySequence &shortcut)
{
    shortcuts[int(which)] = shortcut;
    updateToolTips();
}

QAbstractButton *BomControlBar::button(Button which) const
{
    return buttons[int(which)];
}

#ifdef QV_TEST_IDENTITY
void BomControlBar::setButtonHovered(Button which, bool hovered)
{
    buttons[int(which)]->setHovered(hovered);
}

bool BomControlBar::isButtonHovered(Button which) const
{
    return buttons[int(which)]->isHovered();
}
#endif

void BomControlBar::setTimings(int idleMsec, int leaveMsec, int newFadeMsec)
{
    idleTimer.setInterval(idleMsec);
    leaveTimer.setInterval(leaveMsec);
    fadeMsec = newFadeMsec;
}

void BomControlBar::setVisible(bool visible)
{
    if (visible)
        reveal();
    else
        hideNow();
}

void BomControlBar::applyVisible(bool visible)
{
    if (isHidden() != visible)
        return;
    QWidget::setVisible(visible);
    if (face)
        face->follow();
    // What stacks above the bar while it shows goes back down once it is gone, and up at once
    // when it starts to come
    emit placementChanged();
}

void BomControlBar::hideNow()
{
    idleTimer.stop();
    leaveTimer.stop();
    unavailableTimer.stop();
    fade.stop();
    revealed = false;
    applyVisible(false);
    if (opacity != 0) {
        opacity = 0;
        repaintAll();
        emit placementChanged();
    }
}

void BomControlBar::fadeTo(qreal target)
{
    fade.stop();
    // A fade turned round part-way takes only the rest of the time
    const int duration = qRound(fadeMsec * qAbs(target - opacity));
    if (duration <= 0) {
        opacity = target;
        repaintAll();
        emit placementChanged();
        if (!revealed)
            applyVisible(false);
        return;
    }
    fade.setDuration(duration);
    fade.setStartValue(opacity);
    fade.setEndValue(target);
    fade.start();
}

void BomControlBar::repaintAll()
{
    update();
    if (face)
        face->update();
    for (BomBarButton *button : buttons)
        button->update();
}

bool BomControlBar::isHeld() const
{
    for (const BomBarButton *button : buttons) {
        if (button->isDown() || button->hasKeyboardFocus())
            return true;
    }
    if (!pointerKnown || !pointerInWindow || isHidden())
        return false;
    return bomPillContains(QSizeF(size()), widgetPosition(this, pointerPos));
}

void BomControlBar::watchWindow(QWindow *newWindow)
{
    if (newWindow == watchedWindow)
        return;
    if (watchedWindow)
        watchedWindow->removeEventFilter(this);
    watchedWindow = newWindow;
    if (watchedWindow)
        watchedWindow->installEventFilter(this);
}

void BomControlBar::pointerMoved(const QPointF &globalPos)
{
    pointerInWindow = true;
    // Only a real move: the same position again (the system or Qt repeating it when what is
    // under a still pointer changes) is not the mouse moving
    if (pointerKnown && globalPos == pointerPos)
        return;
    pointerPos = globalPos;
    pointerKnown = true;
    reveal();
}

bool BomControlBar::passToCanvas(QEvent *event)
{
    if (!canvas || event->type() != QEvent::Wheel)
        return false;

    // The canvas zooms and pans about the wheel's position, so give it its own
    const auto *wheel = static_cast<QWheelEvent *>(event);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QPointF global = wheel->globalPosition();
    QWheelEvent passed(widgetPosition(canvas, global), global, wheel->pixelDelta(),
                       wheel->angleDelta(), wheel->buttons(), wheel->modifiers(), wheel->phase(),
                       wheel->inverted(), Qt::MouseEventNotSynthesized, wheel->pointingDevice());
#else
    const QPointF global = wheel->globalPosition();
    QWheelEvent passed(widgetPosition(canvas, global), global, wheel->pixelDelta(),
                       wheel->angleDelta(), wheel->buttons(), wheel->modifiers(), wheel->phase(),
                       wheel->inverted(), wheel->source());
#endif
    passed.setTimestamp(wheel->timestamp());
    QCoreApplication::sendEvent(canvas, &passed);
    event->setAccepted(passed.isAccepted());
    return true;
}

bool BomControlBar::event(QEvent *event)
{
    // Trackpad gestures go on to the graphics view, the bar's parent, by themselves
    if (event->type() == QEvent::Wheel && passToCanvas(event))
        return true;
    return QWidget::event(event);
}

bool BomControlBar::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == parentWidget()) {
        if (event->type() == QEvent::Resize)
            relayout();
        else if (event->type() == QEvent::Show)
            watchWindow(window()->windowHandle());
    } else if (watchedWindow && watched == watchedWindow) {
        switch (event->type()) {
        case QEvent::MouseMove:
            pointerMoved(globalPosition(static_cast<QMouseEvent *>(event)));
            break;
        case QEvent::Enter:
            // Coming in is not moving yet; the moves after it are
            if (const auto *enterEvent = dynamic_cast<QEnterEvent *>(event)) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
                pointerPos = enterEvent->globalPosition();
#else
                pointerPos = enterEvent->screenPos();
#endif
                pointerKnown = true;
            }
            pointerInWindow = true;
            if (leaveTimer.isActive()) {
                leaveTimer.stop();
                idleTimer.start();
            }
            break;
        case QEvent::Leave:
            pointerInWindow = false;
            if (revealed) {
                idleTimer.stop();
                leaveTimer.start();
            }
            break;
        default:
            break;
        }
    } else if (event->type() == QEvent::Wheel) {
        // On a button too
        if (passToCanvas(event))
            return true;
    } else if (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut) {
        // A button got the focus from the keyboard: keep the bar up while it has it
        if (event->type() == QEvent::FocusIn) {
            switch (static_cast<QFocusEvent *>(event)->reason()) {
            case Qt::TabFocusReason:
            case Qt::BacktabFocusReason:
            case Qt::ShortcutFocusReason:
                reveal();
                break;
            default:
                break;
            }
        } else if (revealed) {
            idleTimer.start();
        }
    }
    return QWidget::eventFilter(watched, event);
}

void BomControlBar::mousePressEvent(QMouseEvent *event)
{
    // A left press on the bar's blank parts ends here: it doesn't pan the photo. Other buttons
    // (back, forward, middle) go on to the window.
    event->setAccepted(event->button() == Qt::LeftButton);
}

void BomControlBar::mouseReleaseEvent(QMouseEvent *event)
{
    event->setAccepted(event->button() == Qt::LeftButton);
}

void BomControlBar::mouseDoubleClickEvent(QMouseEvent *event)
{
    // Not on to the window, which would go full screen
    event->setAccepted(event->button() == Qt::LeftButton);
}

void BomControlBar::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData()->hasUrls())
        event->acceptProposedAction();
    else
        event->ignore();
}

void BomControlBar::dragMoveEvent(QDragMoveEvent *event)
{
    if (event->mimeData()->hasUrls())
        event->acceptProposedAction();
    else
        event->ignore();
}

void BomControlBar::dropEvent(QDropEvent *event)
{
    event->acceptProposedAction();
    emit mimeDataDropped(event->mimeData());
}

void BomControlBar::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(event);
}

void BomControlBar::retranslate()
{
    const QString names[] = { tr("Previous"), tr("Next"),   tr("Rotate"),
                              tr("Share"),    tr("Delete"), tr("Info") };
    for (int i = 0; i < 6; ++i) {
        buttons[i]->setText(names[i]);
        buttons[i]->setAccessibleName(names[i]);
    }
    updatePositionText();
    updateToolTips();
    relayout();
}

void BomControlBar::updatePositionText()
{
    position.clear();
    if (count > 0 && index >= 0 && index < count) {
        //: The photo's place among the photos in its folder, as in "3 / 9"
        position = tr("%1 / %2").arg(index + 1).arg(count);
    }
    // Painted, so tell screen readers here
    setAccessibleDescription(position);
}

void BomControlBar::updateToolTips()
{
    for (int i = 0; i < 6; ++i) {
        const QString shortcut = shortcuts[i].toString(QKeySequence::NativeText);
        const QString name = buttons[i]->text();
        buttons[i]->setToolTip(shortcut.isEmpty() ? name
                                                  : QStringLiteral("%1 (%2)").arg(name, shortcut));
    }
}

int BomControlBar::positionWidth() const
{
    if (count <= 0)
        return 0;
    // Every digit at its widest, so the bar doesn't change width from one photo to the next even
    // without tabular digits (before Qt 6.7)
    const QFontMetricsF metrics(positionFont(this));
    const int digits = QString::number(count).size();
    qreal widest = metrics.horizontalAdvance(position);
    for (char digit = '0'; digit <= '9'; ++digit) {
        const QString sample = tr("%1 / %2").arg(QString(digits, QLatin1Char(digit))).arg(count);
        widest = qMax(widest, metrics.horizontalAdvance(sample));
    }
    return qCeil(widest) + 2 * PositionPadding;
}

void BomControlBar::relayout()
{
    const QRect area = this->area();
    const int windowWidth = parentWidget() ? parentWidget()->width() : area.width();
    const int room = area.width() - 2 * SideMargin;
    const bool tallEnough = area.height() >= TopMargin + Height + BottomMargin;
    const int positionRoom = positionWidth();

    // One way to set out the bar; the first that fits is taken
    struct Plan
    {
        Layout layout;
        bool labels;
        bool position;
        int padding;
        int gap;
        int groupGap;
        bool shown[6];
    };
    const auto widthOf = [&](int item, const Plan &plan) {
        if (item == PositionItem)
            return plan.position ? positionRoom : 0;
        if (!plan.shown[item])
            return 0;
        const bool arrow = item == int(Button::Previous) || item == int(Button::Next);
        return plan.labels && !arrow ? buttons[item]->labelledWidth()
                                     : static_cast<int>(ButtonHeight);
    };
    // Walks the plan left to right: each item's place and width, and each separator's place
    const auto walk = [&](const Plan &plan, QVector<QPair<int, int>> *places,
                          QList<int> *separatorPlaces) {
        int x = plan.padding;
        bool anyGroup = false;
        for (const QVector<int> &group : barGroups()) {
            bool anyItem = false;
            for (int item : group) {
                const int width = widthOf(item, plan);
                if (width <= 0)
                    continue;
                if (anyItem) {
                    x += plan.gap;
                } else if (anyGroup) {
                    if (separatorPlaces)
                        separatorPlaces->append(x + plan.groupGap / 2);
                    x += plan.groupGap;
                }
                if (places)
                    places->append({ item, x });
                x += width;
                anyItem = true;
            }
            anyGroup = anyGroup || anyItem;
        }
        return x + plan.padding;
    };

    QVector<Plan> plans;
    const Plan labelled = {
        Layout::Labelled, true, true, Padding, Gap, GroupGap, { true, true, true, true, true, true }
    };
    if (windowWidth >= LabelledWindowWidth)
        plans.append(labelled);
    Plan iconsOnly = labelled;
    iconsOnly.layout = Layout::IconsOnly;
    iconsOnly.labels = false;
    plans.append(iconsOnly);
    Plan compact = { Layout::Compact,
                     false,
                     false,
                     CompactPadding,
                     CompactGap,
                     CompactGroupGap,
                     { true, true, true, true, true, true } };
    plans.append(compact);
    for (Button left : { Button::Share, Button::Info, Button::Rotate, Button::Delete }) {
        compact.shown[int(left)] = false;
        plans.append(compact);
    }

    const Plan *chosen = nullptr;
    if (tallEnough) {
        for (const Plan &plan : plans) {
            if (walk(plan, nullptr, nullptr) <= room) {
                chosen = &plan;
                break;
            }
        }
    }

    QVector<QPair<int, int>> places;
    separators.clear();
    positionArea = QRect();
    const int top = area.top() + area.height() - BottomMargin - Height;
    QRect newRect;
    if (chosen) {
        mode = chosen->layout;
        const int width = walk(*chosen, &places, &separators);
        newRect = QRect(area.left() + halfDown(area.width() - width), top, width, Height);
    } else {
        mode = Layout::Hidden;
        newRect = QRect(area.left() + halfDown(area.width()), top, 0, Height);
    }

    // Buttons that stay keep their hover and press
    const int buttonTop = (Height - ButtonHeight) / 2;
    bool placed[6] = { false, false, false, false, false, false };
    for (const auto &place : places) {
        const int width = widthOf(place.first, *chosen);
        if (place.first == PositionItem) {
            positionArea = QRect(place.second, buttonTop, width, ButtonHeight);
            continue;
        }
        BomBarButton *button = buttons[place.first];
        const bool arrow = place.first == int(Button::Previous) || place.first == int(Button::Next);
        button->setShowsLabel(chosen->labels && !arrow);
        button->setGeometry(place.second, buttonTop, width, ButtonHeight);
        placed[place.first] = true;
    }
    for (int i = 0; i < 6; ++i) {
        if (buttons[i]->isHidden() == placed[i])
            buttons[i]->setVisible(placed[i]);
    }

    const bool moved = newRect != pillRect;
    pillRect = newRect;
    setGeometry(pillRect);
    if (pillRect.width() > 0)
        setMask(bomPillRegion(pillRect.size()));
    else
        clearMask();
    if (mode == Layout::Hidden)
        hideNow();
    if (face) {
        face->follow();
        face->update();
    }
    if (moved)
        emit placementChanged();
}

void BomControlBar::paintFace(QPainter &painter, const QRectF &pill)
{
    if (opacity <= 0 || pill.width() <= 0)
        return;

    const bool dark = BomTheme::isDark();
    const BomTheme::Palette colors = BomTheme::paletteFor(dark);
    painter.setOpacity(opacity);

    const qreal radius = pill.height() / 2;
    drawSoftShadow(painter, pill, radius, dark ? DarkShadowAlpha : LightShadowAlpha, ShadowBlur,
                   ShadowOffset);

    // The fill, with the hairline just inside its edge
    painter.setPen(Qt::NoPen);
    painter.setBrush(colors.bar);
    painter.drawRoundedRect(pill, radius, radius);
    const QRectF edge = pill.adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setPen(QPen(colors.hairline, 1));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(edge, edge.height() / 2, edge.height() / 2);

    // Separators: one pixel wide, in the middle of the gap between groups
    for (int x : separators) {
        painter.fillRect(QRectF(pill.left() + x, pill.top() + (Height - SeparatorHeight) / 2.0, 1,
                                SeparatorHeight),
                         colors.hairline);
    }

    if (!positionArea.isEmpty() && !position.isEmpty()) {
        const QFont font = positionFont(this);
        const QFontMetricsF metrics(font);
        const QRectF place = QRectF(positionArea).translated(pill.topLeft());
        painter.setFont(font);
        painter.setPen(colors.ink);
        painter.drawText(QPointF(place.center().x() - metrics.horizontalAdvance(position) / 2,
                                 place.center().y() + (metrics.ascent() - metrics.descent()) / 2),
                         position);
    }
}
