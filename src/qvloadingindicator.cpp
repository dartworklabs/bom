#include "qvloadingindicator.h"
#include <QPainter>

QVLoadingIndicator::QVLoadingIndicator(QWidget *parent) : QWidget(parent)
{
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFocusPolicy(Qt::NoFocus);
    hide();

    text = tr("Loading…");
    setAccessibleName(text);

    const QFontMetrics metrics = fontMetrics();
#if QT_VERSION >= QT_VERSION_CHECK(5, 11, 0)
    const int textWidth = metrics.horizontalAdvance(text);
#else
    const int textWidth = metrics.width(text);
#endif
    setFixedSize(PADDING + SPINNER_SIZE + SPACING + textWidth + PADDING,
                 qMax(28, metrics.height() + 12));

    showDelayTimer.setSingleShot(true);
    showDelayTimer.setInterval(SHOW_DELAY_MS);
    connect(&showDelayTimer, &QTimer::timeout, this, [this]() {
        updatePosition();
        show();
        raise();
        spinAnimation.start();
        fadeTo(1);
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
}

void QVLoadingIndicator::setLoading(bool loading)
{
    if (loading == isLoading)
        return;
    isLoading = loading;

    if (loading) {
        // Still fading out from the previous load: come straight back instead of blinking
        if (isVisible())
            fadeTo(1);
        else
            showDelayTimer.start();
    } else {
        showDelayTimer.stop();
        if (isVisible())
            fadeTo(0);
    }
}

void QVLoadingIndicator::updatePosition()
{
    if (const QWidget *parent = parentWidget())
        move((parent->width() - width()) / 2, parent->height() - height() - BOTTOM_MARGIN);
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

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setOpacity(opacity);

    // Dark translucent pill that reads on light and dark images alike
    const QRectF pillRect = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const qreal radius = pillRect.height() / 2;
    painter.setPen(QPen(QColor(255, 255, 255, 46), 1));
    painter.setBrush(QColor(30, 30, 32, 210));
    painter.drawRoundedRect(pillRect, radius, radius);

    // Spinner: a faint ring with a quarter arc going around it
    const QRectF spinnerRect =
            QRectF(PADDING, (height() - SPINNER_SIZE) / 2.0, SPINNER_SIZE, SPINNER_SIZE)
                    .adjusted(1, 1, -1, -1);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(QColor(255, 255, 255, 64), 2));
    painter.drawEllipse(spinnerRect);
    QPen arcPen(Qt::white, 2);
    arcPen.setCapStyle(Qt::RoundCap);
    painter.setPen(arcPen);
    painter.drawArc(spinnerRect, -spinAngle * 16, 90 * 16);

    painter.setPen(Qt::white);
    painter.setFont(font());
    const QRect textRect = rect().adjusted(PADDING + SPINNER_SIZE + SPACING, 0, -PADDING, 0);
    painter.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft, text);
}
