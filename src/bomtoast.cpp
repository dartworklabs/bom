#include "bomtoast.h"
#include "bomfloatingface.h"
#include "bomshadow.h"
#include "bomtheme.h"

#include <QAbstractButton>
#include <QFocusEvent>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QtMath>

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
        painter.drawText(QPointF(ActionPadding, baselineIn(0, metrics)), text());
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
    bool focusFromKeyboard = false;
};

BomToast::BomToast(QWidget *parent) : QWidget(parent)
{
    setFocusPolicy(Qt::NoFocus);

    action = new BomToastAction(this);
    action->installEventFilter(this);
    connect(action, &QAbstractButton::clicked, this, &BomToast::triggerAction);

    face = new BomFloatingFace(
            this, [this](QPainter &painter, const QRectF &pill) { paintFace(painter, pill); });

    dismissTimer.setSingleShot(true);
    connect(&dismissTimer, &QTimer::timeout, this, &BomToast::dismiss);

    connect(&fade, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
        opacity = value.toReal();
        repaintAll();
    });
    connect(&fade, &QVariantAnimation::finished, this, [this]() {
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
    message = text;
    callback = std::move(onAction);
    duration = msec;
    action->setText(actionText);
    action->setAccessibleName(actionText);
    setAccessibleName(text);
    relayout();

    dismissTimer.stop();
    showing = true;
    applyVisible(true);
    fadeTo(1);
    restartCountdown();
}

void BomToast::dismiss()
{
    dismissTimer.stop();
    if (!showing)
        return;
    showing = false;
    callback = nullptr;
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

void BomToast::setFadeDuration(int msec)
{
    fadeMsec = msec;
}

void BomToast::setVisible(bool visible)
{
    if (!visible) {
        hideNow();
        return;
    }
    showing = true;
    applyVisible(true);
    fadeTo(1);
    restartCountdown();
}

void BomToast::relayout()
{
    const QFontMetricsF metrics(messageFont(this));
    const bool hasAction = !action->text().isEmpty();
    const int actionWidth = hasAction ? action->textWidth() : 0;
    const int dotWidth = hasAction ? qCeil(metrics.horizontalAdvance(dot())) : 0;
    const int around = 2 * Padding + (hasAction ? 2 * DotSpacing + dotWidth + actionWidth : 0);

    // Words that don't fit end in an ellipsis
    const int textRoom = qMax(0, maximumWidth - around);
    shownMessage = message;
    if (qCeil(metrics.horizontalAdvance(shownMessage)) > textRoom)
        shownMessage = metrics.elidedText(message, Qt::ElideRight, textRoom);
    const int textWidth = qCeil(metrics.horizontalAdvance(shownMessage));

    textLeft = Padding;
    dotLeft = Padding + textWidth + DotSpacing;
    if (hasAction) {
        const int actionLeft = Padding + textWidth + DotSpacing + dotWidth + DotSpacing;
        action->setGeometry(actionLeft - ActionPadding, 0, actionWidth + 2 * ActionPadding, Height);
    }
    if (action->isHidden() == hasAction)
        action->setVisible(hasAction);

    const QSize newSize(around + textWidth, Height);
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

    if (!action->isHidden()) {
        QColor dotColor = colors.canvas;
        dotColor.setAlphaF(DotOpacity);
        painter.setPen(dotColor);
        painter.drawText(QPointF(pill.left() + dotLeft, baseline), dot());
    }
}

void BomToast::applyVisible(bool visible)
{
    if (isHidden() != visible)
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
    dismissTimer.stop();
    fade.stop();
    showing = false;
    callback = nullptr;
    opacity = 0;
    applyVisible(false);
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

void BomToast::restartCountdown()
{
    if (!showing || hovered || action->hasFocus() || duration <= 0)
        return;
    dismissTimer.start(duration);
}

void BomToast::triggerAction()
{
    // Closed first, so the action can show a note of its own
    const std::function<void()> run = callback;
    dismiss();
    if (run)
        run();
}

bool BomToast::event(QEvent *event)
{
    switch (event->type()) {
    case QEvent::Enter:
        // The pointer on the note holds it
        hovered = true;
        dismissTimer.stop();
        break;
    case QEvent::Leave:
        hovered = false;
        restartCountdown();
        break;
    case QEvent::Hide:
        // Gone from under the pointer, which may not say so
        hovered = false;
        break;
    default:
        break;
    }
    return QWidget::event(event);
}

bool BomToast::eventFilter(QObject *watched, QEvent *event)
{
    // So does the keyboard focus on its action
    if (watched == action) {
        if (event->type() == QEvent::FocusIn)
            dismissTimer.stop();
        else if (event->type() == QEvent::FocusOut)
            restartCountdown();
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
