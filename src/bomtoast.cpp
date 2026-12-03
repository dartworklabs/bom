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
#include <QTextBoundaryFinder>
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
    connect(&dismissTimer, &QTimer::timeout, this, &BomToast::timeUp);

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
    // A new note: whatever press is under way on the old one's action is over
    ++note;
    cancelPress();

    message = text;
    callback = std::move(onAction);
    duration = msec;
    action->setText(actionText);
    action->setAccessibleName(actionText);
    setAccessibleName(text);
    relayout();

    // Its own time, from nothing yet shown or waited
    clock = Clock::Stopped;
    shownLeft = duration;
    waited = 0;
    showing = true;
    updateClock();
    applyVisible(true);
    fadeTo(1);
}

void BomToast::dismiss()
{
    if (!showing)
        return;
    showing = false;
    callback = nullptr;
    updateClock();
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
    heldBack = held;
    if (held) {
        // Out of sight at once; it waits, its own time kept for when it shows
        fade.stop();
        opacity = 0;
        applyVisible(false);
    } else if (showing) {
        opacity = 0;
        applyVisible(true);
        fadeTo(1);
    }
    updateClock();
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
    if (!visible) {
        hideNow();
        return;
    }
    showing = true;
    updateClock();
    applyVisible(true);
    fadeTo(1);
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
    fade.stop();
    showing = false;
    callback = nullptr;
    updateClock();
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

void BomToast::updateClock()
{
    // The stretch that just ended counts toward the time shown or the time waited
    const qint64 elapsed = stretch.isValid() ? stretch.elapsed() : 0;
    if (clock == Clock::Showing)
        shownLeft -= elapsed;
    else if (clock == Clock::Waiting)
        waited += elapsed;
    stretch.restart();

    if (!showing || duration <= 0)
        clock = Clock::Stopped;
    else if (heldBack)
        clock = Clock::Waiting;
    else if (hovered || action->hasFocus())
        clock = Clock::Held;
    else
        clock = Clock::Showing;

    dismissTimer.stop();
    if (clock == Clock::Showing)
        dismissTimer.start(static_cast<int>(qMax<qint64>(0, shownLeft)));
    else if (clock == Clock::Waiting)
        dismissTimer.start(static_cast<int>(qMax<qint64>(0, duration - waited)));
}

void BomToast::timeUp()
{
    const Clock ended = clock;
    updateClock();
    if (ended == Clock::Showing && shownLeft <= 0) {
        dismiss();
    } else if (ended == Clock::Waiting && waited >= duration) {
        // Waited out of sight longer than it would have shown: stale, so it never shows
        hideNow();
        emit placementChanged();
    }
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
    switch (event->type()) {
    case QEvent::Enter:
        // The pointer on the note holds it
        hovered = true;
        updateClock();
        break;
    case QEvent::Leave:
        // and when it leaves, the note has its whole time again
        hovered = false;
        shownLeft = duration;
        updateClock();
        break;
    case QEvent::Hide:
        // Gone from under the pointer, which may not say so: no time back for that
        hovered = false;
        updateClock();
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
        if (event->type() == QEvent::FocusIn) {
            updateClock();
        } else if (event->type() == QEvent::FocusOut) {
            if (!isHidden())
                shownLeft = duration;
            updateClock();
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
