#include "bomfloatingface.h"

#include <QEvent>
#include <QPainter>

QRegion bomPillRegion(const QSize &size)
{
    const int width = size.width();
    const int height = size.height();
    if (width <= 0 || height <= 0)
        return {};
    if (width <= height)
        return QRegion(QRect(0, 0, width, height), QRegion::Ellipse);

    QRegion region(QRect(height / 2, 0, width - height, height));
    region += QRegion(QRect(0, 0, height, height), QRegion::Ellipse);
    region += QRegion(QRect(width - height, 0, height, height), QRegion::Ellipse);
    return region;
}

bool bomPillContains(const QSizeF &size, const QPointF &point)
{
    // The nearest point of the band's centre line is within the radius
    const qreal radius = qMin(size.width(), size.height()) / 2;
    const qreal nearestX = qBound(radius, point.x(), qMax(radius, size.width() - radius));
    const qreal dx = point.x() - nearestX;
    const qreal dy = point.y() - size.height() / 2;
    return dx * dx + dy * dy <= radius * radius;
}

BomFloatingFace::BomFloatingFace(QWidget *control, Painter painter)
    : QWidget(control->parentWidget()), control(control), painter(std::move(painter))
{
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFocusPolicy(Qt::NoFocus);
    control->installEventFilter(this);
    follow();
}

void BomFloatingFace::follow()
{
    if (!control)
        return;
    setGeometry(control->geometry().adjusted(-Room, -Room, Room, Room));
    setVisible(!control->isHidden());
    stackUnder(control);
}

bool BomFloatingFace::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == control) {
        switch (event->type()) {
        case QEvent::Move:
        case QEvent::Resize:
        case QEvent::ZOrderChange:
            follow();
            break;
        default:
            break;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void BomFloatingFace::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    if (!control || !painter)
        return;

    QPainter facePainter(this);
    facePainter.setRenderHint(QPainter::Antialiasing);
    facePainter.setRenderHint(QPainter::TextAntialiasing);
    painter(facePainter, QRectF(Room, Room, control->width(), control->height()));
}
