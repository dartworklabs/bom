#include "qvloadingindicator.h"
#include "bomshadow.h"
#include "bomtheme.h"

#include <QFontMetricsF>
#include <QPainter>
#include <QtMath>

namespace {

// Floating, like the bar: black 25% in light and 59% in dark, blur 12, down 6
constexpr int LightShadowAlpha = 64;
constexpr int DarkShadowAlpha = 150;
constexpr qreal ShadowBlur = 12;
constexpr qreal ShadowOffset = 6;

// The position's type (spec §6.1): 13pt/500, quieter than the buttons' 600
QFont textFont(const QPaintDevice *device)
{
    return BomTheme::font(device, 13, 500);
}

} // namespace

QVLoadingIndicator::QVLoadingIndicator(QWidget *parent) : QWidget(parent)
{
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFocusPolicy(Qt::NoFocus);
    hide();

    text = tr("Loading…");
    setAccessibleName(text);

    const int textWidth = qCeil(QFontMetricsF(textFont(this)).horizontalAdvance(text));
    labelledWidth = LEFT_PADDING + SPINNER_SIZE + SPACING + textWidth + RIGHT_PADDING;
    pillWidth = labelledWidth;
    setFixedSize(pillWidth + 2 * SHADOW_ROOM, PILL_HEIGHT + 2 * SHADOW_ROOM);

    showDelayTimer.setSingleShot(true);
    showDelayTimer.setInterval(SHOW_DELAY_MS);
    connect(&showDelayTimer, &QTimer::timeout, this, [this]() {
        delayPassed = true;
        refresh();
    });

    fadeAnimation.setDuration(FADE_MS);
    connect(&fadeAnimation, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
        opacity = value.toReal();
        update();
    });
    connect(&fadeAnimation, &QVariantAnimation::finished, this, [this]() {
        if (!isLoading) {
            hide();
            spinAnimation.stop();
        }
    });

    spinAnimation.setStartValue(0);
    spinAnimation.setEndValue(360);
    spinAnimation.setDuration(SPIN_MS);
    spinAnimation.setLoopCount(-1);
    connect(&spinAnimation, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
        spinAngle = value.toInt();
        update();
    });

    connect(BomTheme::notifier(), &BomThemeNotifier::changed, this,
            QOverload<>::of(&QWidget::update));
}

void QVLoadingIndicator::setLoading(bool loading)
{
    if (loading == isLoading)
        return;
    isLoading = loading;

    if (loading) {
        // Still fading out from the previous load: come straight back instead of blinking
        if (!isHidden()) {
            fadeTo(1);
        } else {
            delayPassed = false;
            showDelayTimer.start();
        }
    } else {
        showDelayTimer.stop();
        delayPassed = false;
        if (!isHidden())
            fadeTo(0);
    }
}

void QVLoadingIndicator::setPlacement(const QRect &area, int bottomY)
{
    if (hasPlacement && area == placementArea && bottomY == placementBottom)
        return;
    hasPlacement = true;
    placementArea = area;
    placementBottom = bottomY;
    updatePosition();
}

void QVLoadingIndicator::setHeldBack(bool held)
{
    if (held == heldBack)
        return;
    heldBack = held;
    refresh();
}

void QVLoadingIndicator::updatePosition()
{
    const QWidget *parent = parentWidget();
    if (!parent)
        return;
    const QRect area = hasPlacement ? placementArea : parent->rect();
    const int bottom = hasPlacement ? placementBottom : parent->height() - BOTTOM_MARGIN;

    // With its words where they fit, round with the spinner alone where they don't
    const int width =
            labelledWidth + 2 * SIDE_MARGIN <= area.width() ? labelledWidth : int(PILL_HEIGHT);
    if (width != pillWidth) {
        pillWidth = width;
        setFixedSize(pillWidth + 2 * SHADOW_ROOM, PILL_HEIGHT + 2 * SHADOW_ROOM);
        update();
    }
    const int spare = area.width() - pillWidth;
    const int left = area.left() + (spare >= 0 ? spare / 2 : -((1 - spare) / 2));
    move(left - SHADOW_ROOM, bottom - PILL_HEIGHT - SHADOW_ROOM);

    // Where not even the round pill fits inside the area, it doesn't show
    fitsArea = PILL_HEIGHT + 2 * SIDE_MARGIN <= area.width() && bottom - PILL_HEIGHT >= area.top()
            && bottom <= area.top() + area.height();
    refresh();
}

void QVLoadingIndicator::refresh()
{
    const bool room = !heldBack && fitsArea;
    if (isLoading && delayPassed && room && isHidden()) {
        opacity = 0;
        show();
        raise();
        spinAnimation.start();
        fadeTo(1);
    } else if (!room && !isHidden()) {
        // No room now: out of sight at once, back when there is room if it is still loading
        fadeAnimation.stop();
        spinAnimation.stop();
        opacity = 0;
        hide();
    }
}

QRect QVLoadingIndicator::pillRect() const
{
    return QRect(pos() + QPoint(SHADOW_ROOM, SHADOW_ROOM), QSize(pillWidth, PILL_HEIGHT));
}

void QVLoadingIndicator::fadeTo(qreal targetOpacity)
{
    fadeAnimation.stop();
    fadeAnimation.setStartValue(opacity);
    fadeAnimation.setEndValue(targetOpacity);
    fadeAnimation.start();
}

void QVLoadingIndicator::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)

    const bool dark = BomTheme::isDark();
    const BomTheme::Palette colors = BomTheme::paletteFor(dark);

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);
    painter.setOpacity(opacity);

    // The bar's pill, smaller: its fill and hairline edge on a soft shadow
    const QRectF pill(SHADOW_ROOM, SHADOW_ROOM, pillWidth, PILL_HEIGHT);
    const qreal radius = pill.height() / 2;
    drawSoftShadow(painter, pill, radius, dark ? DarkShadowAlpha : LightShadowAlpha, ShadowBlur,
                   ShadowOffset);
    painter.setPen(Qt::NoPen);
    painter.setBrush(colors.bar);
    painter.drawRoundedRect(pill, radius, radius);
    const QRectF edge = pill.adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setPen(QPen(colors.hairline, 1));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(edge, edge.height() / 2, edge.height() / 2);

    // Spinner: a faint ring with a quarter arc going around it, in the glyphs' stroke
    const bool round = pillWidth < labelledWidth;
    const qreal spinnerLeft =
            round ? pill.center().x() - SPINNER_SIZE / 2.0 : pill.left() + LEFT_PADDING;
    const QRectF spinnerRect =
            QRectF(spinnerLeft, pill.center().y() - SPINNER_SIZE / 2.0, SPINNER_SIZE, SPINNER_SIZE)
                    .adjusted(1, 1, -1, -1);
    QColor ringColor = colors.ink;
    ringColor.setAlphaF(0.16);
    painter.setPen(QPen(ringColor, 1.6));
    painter.drawEllipse(spinnerRect);
    painter.setPen(QPen(colors.ink, 1.6, Qt::SolidLine, Qt::RoundCap));
    painter.drawArc(spinnerRect, -spinAngle * 16, 90 * 16);

    if (round)
        return;
    const QFont font = textFont(this);
    const QFontMetricsF metrics(font);
    painter.setFont(font);
    painter.setPen(colors.ink);
    painter.drawText(QPointF(pill.left() + LEFT_PADDING + SPINNER_SIZE + SPACING,
                             pill.center().y() + (metrics.ascent() - metrics.descent()) / 2),
                     text);
}
