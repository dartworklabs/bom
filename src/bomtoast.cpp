#include "bomtoast.h"
#include "bomfloatingface.h"
#include "bomshadow.h"
#include "bomtheme.h"
#include "bomtrace.h"

#include <QAbstractButton>
#include <QCoreApplication>
#include <QFocusEvent>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QTextBoundaryFinder>
#include <QtMath>

#include <climits>

namespace {

// The words 13pt/500 and the action 13pt/600 (spec §6.1's pill text), a dot between them with
// 10 on each side, and 8 more around the action for its hover and its click
constexpr int DotSpacing = 10;
constexpr int ActionPadding = 8;

// An ink pill floats like the empty window's: blur 12, down 6, black 28% in light and 55% in dark
constexpr int LightShadowAlpha = 72;
constexpr int DarkShadowAlpha = 140;
constexpr qreal ShadowBlur = 12;
constexpr qreal ShadowOffset = 6;

// The dot, a little quieter than the words
constexpr qreal DotOpacity = 0.45;

// The least room kept at the ends when a narrow photo area squeezes the note
constexpr int MinimumPadding = 6;

QFont messageFont(const QPaintDevice *device)
{
    return BomTheme::font(device, 13, 500);
}

QFont actionFont(const QPaintDevice *device)
{
    return BomTheme::font(device, 13, 600, -0.005);
}

QString dot()
{
    return QStringLiteral("·");
}

// The text, or its longest start (whole characters, no space before the ellipsis) with an
// ellipsis, that fits width whole pixels as measured, its width rounded up; empty if not even the
// ellipsis fits. Measured here rather than by QFontMetricsF::elidedText, which gives up sooner than
// the measured widths say (it gives "..." where "U..." fits).
QString elideToWhole(const QFontMetricsF &metrics, const QString &text, int width)
{
    const auto fits = [&](const QString &candidate) {
        return qCeil(metrics.horizontalAdvance(candidate)) <= width;
    };
    if (fits(text))
        return text;

    const QString ellipsis(QChar(0x2026));
    QTextBoundaryFinder graphemes(QTextBoundaryFinder::Grapheme, text);
    graphemes.toEnd();
    while (graphemes.toPreviousBoundary() > 0) {
        QString start = text.left(graphemes.position());
        while (!start.isEmpty() && start.at(start.size() - 1).isSpace())
            start.chop(1);
        if (!start.isEmpty() && fits(start + ellipsis))
            return start + ellipsis;
    }
    return fits(ellipsis) ? ellipsis : QString();
}

qreal baselineIn(qreal top, const QFontMetricsF &metrics)
{
    return top + BomToast::Height / 2.0 + (metrics.ascent() - metrics.descent()) / 2;
}

} // namespace

// The note's action: its words in the canvas colour on the ink, underlined under the mouse
class BomToastAction : public QAbstractButton
{
public:
    explicit BomToastAction(BomToast *toast) : QAbstractButton(toast), toast(toast)
    {
        setAttribute(Qt::WA_Hover);
        // Tab reaches it on every platform, so the undo is always at hand from the keys. Clicking
        // it ends the note, which hands the focus back.
        setFocusPolicy(Qt::StrongFocus);
    }

    int textWidth() const
    {
        return qCeil(QFontMetricsF(actionFont(this)).horizontalAdvance(text()));
    }

    // What it shows: its text, or that text shortened to fit the note
    void setShownText(const QString &text)
    {
        shownText = text;
        update();
    }

protected:
    bool event(QEvent *event) override
    {
        switch (event->type()) {
        case QEvent::HoverEnter:
        case QEvent::HoverLeave:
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

        const qreal amount = toast->revealAmount();
        if (amount <= 0)
            return;

        const BomTheme::Palette colors = BomTheme::palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::TextAntialiasing);
        painter.setOpacity(amount);

        if (hasFocus() && focusFromKeyboard) {
            const QRectF ring = QRectF(rect()).adjusted(1, 5, -1, -5);
            painter.setPen(QPen(palette().color(QPalette::Highlight), 2));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(ring, ring.height() / 2, ring.height() / 2);
        }

        QFont font = actionFont(this);
        font.setUnderline(underMouse() || isDown());
        const QFontMetricsF metrics(font);
        painter.setFont(font);
        painter.setPen(colors.canvas);
        painter.drawText(QPointF(ActionPadding, baselineIn(0, metrics)), shownText);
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
        focusFromKeyboard = event->reason() == Qt::TabFocusReason
                || event->reason() == Qt::BacktabFocusReason
                || event->reason() == Qt::ShortcutFocusReason;
        QAbstractButton::focusInEvent(event);
        update();
    }

private:
    BomToast *toast;
    QString shownText;
    bool focusFromKeyboard = false;
};

BomToast::BomToast(QWidget *parent) : QWidget(parent)
{
    setFocusPolicy(Qt::NoFocus);

    action = new BomToastAction(this);
    action->installEventFilter(this);
    // A press belongs to the note it began on: a click whose press began on a note since
    // replaced runs nothing
    connect(action, &QAbstractButton::pressed, this, [this]() { pressedNote = note; });
    connect(action, &QAbstractButton::clicked, this, &BomToast::triggerAction);

    face = new BomFloatingFace(
            this, [this](QPainter &painter, const QRectF &pill) { paintFace(painter, pill); });

    dismissTimer.setSingleShot(true);
    dismissTimer.setTimerType(Qt::PreciseTimer);
    connect(&dismissTimer, &QTimer::timeout, this, &BomToast::checkTime);

    connect(&fade, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
        opacity = value.toReal();
        repaintAll();
    });
    connect(&fade, &QVariantAnimation::finished, this, [this]() {
        BOM_TRACE("toast of " << static_cast<void *>(window()) << " fade finished at " << opacity
                              << " showing=" << showing);
        if (!showing)
            applyVisible(false);
    });
    connect(BomTheme::notifier(), &BomThemeNotifier::changed, this, &BomToast::repaintAll);

    QWidget::setVisible(false);
    face->follow();
    relayout();
}

BomToast::~BomToast()
{
    // The face belongs to the parent, so it would outlive the note
    delete face.data();
}

void BomToast::showMessage(const QString &text, const QString &actionText,
                           std::function<void()> onAction, int msec)
{
    BOM_TRACE("toast of " << static_cast<void *>(window()) << " showMessage '" << text
                          << "' action='" << actionText << "' msec=" << msec
                          << " heldBack=" << heldBack << " hidden=" << isHidden());
    // A new note: whatever press is under way on the old one's action is over, and the old note's
    // time is settled before it goes
    ++note;
    cancelPress();
    settle();

    message = text;
    callback = std::move(onAction);
    duration = msec;
    action->setText(actionText);
    action->setAccessibleName(actionText);
    setAccessibleName(text);
    relayout();

    // Its own time, nothing of it shown or waited yet
    showing = true;
    displayLeft = duration;
    waitLeft = duration;
    running = Budget::None;
    applyVisible(true);
    fadeTo(1);
    if (settle())
        arm();
}

void BomToast::dismiss()
{
    BOM_TRACE("toast of " << static_cast<void *>(window()) << " dismiss showing=" << showing << " '"
                          << message << "'");
    if (!showing)
        return;
    stop();
    fadeTo(0);
}

QString BomToast::actionText() const
{
    return action->text();
}

QAbstractButton *BomToast::actionButton() const
{
    return action;
}

void BomToast::setMaximumNoteWidth(int width)
{
    if (width == maximumWidth)
        return;
    maximumWidth = width;
    relayout();
}

void BomToast::setHeldBack(bool held)
{
    if (held == heldBack)
        return;
    BOM_TRACE("toast of " << static_cast<void *>(window()) << " setHeldBack " << held
                          << " showing=" << showing << " '" << message << "'");
    // Settled first: a note whose time ran out meanwhile is gone, and doesn't come (back) out
    const bool on = settle();
    heldBack = held;
    if (held) {
        // No room: out of sight at once, whatever it was doing, fading out included. Still on,
        // it waits, its time on screen kept for when it shows.
        fade.stop();
        opacity = 0;
        applyVisible(false);
        if (on && settle())
            arm();
        return;
    }
    if (!on)
        return;
    opacity = 0;
    applyVisible(true);
    fadeTo(1);
    arm();
}

void BomToast::setClock(std::function<qint64()> now)
{
    settle();
    clockSource = std::move(now);
    lastSettled = currentTime();
    arm();
}

void BomToast::checkTime()
{
    if (settle())
        arm();
}

bool BomToast::fitsWidth() const
{
    return readable && width() <= maximumWidth;
}

void BomToast::setFadeDuration(int msec)
{
    fadeMsec = msec;
}

void BomToast::setVisible(bool visible)
{
    BOM_TRACE("toast of " << static_cast<void *>(window()) << " setVisible " << visible
                          << " (from outside) '" << message << "'");
    if (!visible) {
        hideNow();
        return;
    }
    if (!showing) {
        showing = true;
        displayLeft = duration;
        waitLeft = duration;
        running = Budget::None;
        lastSettled = currentTime();
    } else if (!settle()) {
        return;
    }
    applyVisible(true);
    fadeTo(1);
    if (settle())
        arm();
}

void BomToast::relayout()
{
    const QFontMetricsF metrics(messageFont(this));
    const QFontMetricsF actionMetrics(actionFont(this));
    const bool hasAction = !action->text().isEmpty();
    const int dotWidth = qCeil(metrics.horizontalAdvance(dot()));
    // Room for some of the words, or they go: an ellipsis and a character or two
    const int leastText = qCeil(metrics.horizontalAdvance(QString(QChar(0x2026)))) * 3;

    // Within the widest it may be: the words shortened with an ellipsis; too narrow even for
    // that beside the action, the action alone, with less room at the ends and at last shortened
    // too. The action stays.
    int padding = Padding;
    QString shownAction = action->text();
    int actionWidth = hasAction ? action->textWidth() : 0;
    const int actionPart = hasAction ? 2 * DotSpacing + dotWidth + actionWidth : 0;
    shownMessage = message;
    int textWidth = qCeil(metrics.horizontalAdvance(shownMessage));
    if (2 * padding + textWidth + actionPart > maximumWidth) {
        const int textRoom = maximumWidth - 2 * padding - actionPart;
        if (!hasAction || textRoom >= leastText) {
            shownMessage = elideToWhole(metrics, message, textRoom);
        } else {
            shownMessage.clear();
            padding = qBound(int(MinimumPadding), (maximumWidth - actionWidth) / 2, int(Padding));
            if (2 * padding + actionWidth > maximumWidth) {
                shownAction =
                        elideToWhole(actionMetrics, action->text(), maximumWidth - 2 * padding);
                actionWidth = qCeil(actionMetrics.horizontalAdvance(shownAction));
            }
        }
        textWidth = qCeil(metrics.horizontalAdvance(shownMessage));
    }
    showsDot = hasAction && !shownMessage.isEmpty();
    // Readable: the action (or, without one, the words) shows more than an ellipsis
    const QString ellipsis(QChar(0x2026));
    const QString &essential = hasAction ? shownAction : shownMessage;
    readable = !essential.isEmpty() && essential != ellipsis;

    textLeft = padding;
    dotLeft = padding + textWidth + DotSpacing;
    int width = 2 * padding + textWidth;
    if (hasAction) {
        const int actionLeft = showsDot ? dotLeft + dotWidth + DotSpacing : padding;
        action->setShownText(shownAction);
        action->setGeometry(actionLeft - ActionPadding, 0, actionWidth + 2 * ActionPadding, Height);
        width = actionLeft + actionWidth + padding;
    }
    if (action->isHidden() == hasAction)
        action->setVisible(hasAction);

    const QSize newSize(width, Height);
    if (newSize != size()) {
        resize(newSize);
        setMask(bomPillRegion(newSize));
        if (face)
            face->follow();
        emit placementChanged();
    }
    repaintAll();
}

void BomToast::paintFace(QPainter &painter, const QRectF &pill)
{
    if (opacity <= 0)
        return;

    const bool dark = BomTheme::isDark();
    const BomTheme::Palette colors = BomTheme::paletteFor(dark);
    painter.setOpacity(opacity);

    // The ink pill (spec §6.1): ink fill, canvas words
    const qreal radius = pill.height() / 2;
    drawSoftShadow(painter, pill, radius, dark ? DarkShadowAlpha : LightShadowAlpha, ShadowBlur,
                   ShadowOffset);
    painter.setPen(Qt::NoPen);
    painter.setBrush(colors.ink);
    painter.drawRoundedRect(pill, radius, radius);

    const QFont font = messageFont(this);
    const QFontMetricsF metrics(font);
    const qreal baseline = baselineIn(pill.top(), metrics);
    painter.setFont(font);
    painter.setPen(colors.canvas);
    painter.drawText(QPointF(pill.left() + textLeft, baseline), shownMessage);

    if (showsDot) {
        QColor dotColor = colors.canvas;
        dotColor.setAlphaF(DotOpacity);
        painter.setPen(dotColor);
        painter.drawText(QPointF(pill.left() + dotLeft, baseline), dot());
    }
}

void BomToast::applyVisible(bool visible)
{
    BOM_TRACE("toast of " << static_cast<void *>(window()) << " applyVisible " << visible
                          << " hidden=" << isHidden() << " heldBack=" << heldBack
                          << " opacity=" << opacity);
    // Held back, it stays out of sight
    if (isHidden() != visible || (visible && heldBack))
        return;
    // The action is going away with the focus: give it back to the photo
    if (!visible && action->hasFocus() && parentWidget())
        parentWidget()->setFocus(Qt::OtherFocusReason);
    QWidget::setVisible(visible);
    if (face)
        face->follow();
    emit placementChanged();
}

void BomToast::hideNow()
{
    BOM_TRACE("toast of " << static_cast<void *>(window()) << " hideNow '" << message << "'");
    stop();
    fade.stop();
    opacity = 0;
    applyVisible(false);
}

void BomToast::stop()
{
    showing = false;
    callback = nullptr;
    running = Budget::None;
    dismissTimer.stop();
}

void BomToast::fadeTo(qreal target)
{
    fade.stop();
    const int fadeDuration = qRound(fadeMsec * qAbs(target - opacity));
    if (fadeDuration <= 0) {
        opacity = target;
        repaintAll();
        if (!showing)
            applyVisible(false);
        return;
    }
    fade.setDuration(fadeDuration);
    fade.setStartValue(opacity);
    fade.setEndValue(target);
    fade.start();
}

void BomToast::repaintAll()
{
    update();
    action->update();
    if (face)
        face->update();
}

qint64 BomToast::currentTime() const
{
    if (clockSource)
        return clockSource();
    // A steady clock for the whole app, started on first use
    static QElapsedTimer steady;
    if (!steady.isValid())
        steady.start();
    return steady.elapsed();
}

bool BomToast::settle()
{
    // The time since the last settling goes to the budget that was running
    const qint64 now = currentTime();
    const qint64 elapsed = qMax<qint64>(0, now - lastSettled);
    lastSettled = now;
    const Budget spending = running;
    running = Budget::None;
    dismissTimer.stop();
    if (spending == Budget::Display)
        displayLeft -= elapsed;
    else if (spending == Budget::Waiting)
        waitLeft -= elapsed;

    if (!showing)
        return false;
    if (spending == Budget::Display && displayLeft <= 0) {
        // Its time on screen is up
        BOM_TRACE("toast of " << static_cast<void *>(window()) << " time on screen up");
        dismiss();
        return false;
    }
    if (spending == Budget::Waiting && waitLeft <= 0) {
        // Waited out of sight longer than it would have shown: stale, so it never shows
        BOM_TRACE("toast of " << static_cast<void *>(window())
                              << " waited out of sight too long: dropped unseen");
        hideNow();
        emit placementChanged();
        return false;
    }
    return true;
}

void BomToast::arm()
{
    // Which budget runs from the settling just done: none for a note that stays until dismissed
    // or that the pointer or the focus holds, the wait while it is held back, else its time on
    // screen; and the timer for what is left of it
    running = Budget::None;
    dismissTimer.stop();
    if (!showing || duration <= 0)
        return;
    if (heldBack)
        running = Budget::Waiting;
    else if (!hovered && !action->hasFocus())
        running = Budget::Display;
    if (running == Budget::None)
        return;
    const qint64 left = running == Budget::Display ? displayLeft : waitLeft;
    dismissTimer.start(static_cast<int>(qBound(qint64(0), left, qint64(INT_MAX))));
}

void BomToast::cancelPress()
{
    if (!action->isDown())
        return;
    // A release well off the action: QAbstractButton forgets the press and comes up, no click
    const QPoint away(-action->width(), -action->height());
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(away),
                        QPointF(action->mapTo(action->window(), away)),
                        QPointF(action->mapToGlobal(away)), Qt::LeftButton, Qt::NoButton,
                        Qt::NoModifier);
    QCoreApplication::sendEvent(action, &release);
    action->setDown(false);
}

void BomToast::triggerAction()
{
    // Pressed on a note since replaced: not this note's action
    if (pressedNote != note)
        return;
    // Closed first, so the action can show a note of its own
    const std::function<void()> run = callback;
    dismiss();
    if (run)
        run();
}

bool BomToast::event(QEvent *event)
{
#ifdef QV_TEST_IDENTITY
    const QEvent::Type type = event->type();
    if (type == QEvent::Show || type == QEvent::Hide || type == QEvent::Enter
        || type == QEvent::Leave || type == QEvent::ZOrderChange)
        BOM_TRACE("toast of " << static_cast<void *>(window()) << " event " << int(type)
                              << " (17 show, 18 hide, 10 enter, 11 leave, 126 z)");
#endif
    switch (event->type()) {
    case QEvent::Enter: {
        // The pointer on the note holds it, unless its time was up first
        const bool on = settle();
        hovered = true;
        if (on)
            arm();
        break;
    }
    case QEvent::Leave: {
        // and when it leaves, the note has its whole time again
        const bool on = settle();
        hovered = false;
        if (on) {
            displayLeft = duration;
            arm();
        }
        break;
    }
    case QEvent::Hide: {
        // Gone from under the pointer, which may not say so: no time back for that
        const bool on = settle();
        hovered = false;
        if (on)
            arm();
        break;
    }
    default:
        break;
    }
    return QWidget::event(event);
}

bool BomToast::eventFilter(QObject *watched, QEvent *event)
{
    // So does the keyboard focus on its action
    if (watched == action) {
        if (event->type() == QEvent::FocusIn) {
            if (settle())
                arm();
        } else if (event->type() == QEvent::FocusOut) {
            if (settle()) {
                if (!isHidden())
                    displayLeft = duration;
                arm();
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void BomToast::mousePressEvent(QMouseEvent *event)
{
    // A left press on the note ends here, not panning the photo; other buttons go on
    event->setAccepted(event->button() == Qt::LeftButton);
}

void BomToast::mouseReleaseEvent(QMouseEvent *event)
{
    event->setAccepted(event->button() == Qt::LeftButton);
}

void BomToast::mouseDoubleClickEvent(QMouseEvent *event)
{
    // Not on to the window, which would go full screen
    event->setAccepted(event->button() == Qt::LeftButton);
}
