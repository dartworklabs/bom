#include "bomlineicons.h"

#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QTransform>

#include <initializer_list>

namespace {

constexpr qreal DesignSize = 18;

void polyline(QPainterPath &path, std::initializer_list<QPointF> points)
{
    bool first = true;
    for (const QPointF &point : points) {
        if (first)
            path.moveTo(point);
        else
            path.lineTo(point);
        first = false;
    }
}

// The stroked lines and the filled dots of one icon, in design units
void iconPaths(BomLineIcon icon, QPainterPath &stroke, QPainterPath &fill)
{
    switch (icon) {
    case BomLineIcon::None:
        break;
    case BomLineIcon::Window:
        stroke.addRoundedRect(QRectF(2.4, 3.4, 13.2, 11.2), 2.2, 2.2);
        polyline(stroke, { { 2.4, 6.9 }, { 15.6, 6.9 } });
        break;
    case BomLineIcon::Photo:
        // A frame with a mountain and the sun
        stroke.addRoundedRect(QRectF(2.16, 3.6, 13.68, 10.8), 1.8, 1.8);
        polyline(stroke,
                 { { 2.16, 12.6 },
                   { 6.84, 8.28 },
                   { 10.08, 11.16 },
                   { 11.88, 9.72 },
                   { 15.84, 12.96 } });
        fill.addEllipse(QPointF(11.88, 6.48), 1.08, 1.08);
        break;
    case BomLineIcon::Sliders:
        polyline(stroke, { { 2.5, 5.5 }, { 4.4, 5.5 } });
        stroke.addEllipse(QPointF(6.5, 5.5), 2, 2);
        polyline(stroke, { { 8.6, 5.5 }, { 15.5, 5.5 } });
        polyline(stroke, { { 2.5, 12.5 }, { 9.4, 12.5 } });
        stroke.addEllipse(QPointF(11.5, 12.5), 2, 2);
        polyline(stroke, { { 13.6, 12.5 }, { 15.5, 12.5 } });
        break;
    case BomLineIcon::Keyboard:
        stroke.addRoundedRect(QRectF(2, 4.4, 14, 9.2), 2, 2);
        for (const qreal x : { 5.2, 7.75, 10.25, 12.8 })
            fill.addEllipse(QPointF(x, 7.6), 0.75, 0.75);
        polyline(stroke, { { 6.6, 10.6 }, { 11.4, 10.6 } });
        break;
    case BomLineIcon::ChevronUpDown:
        polyline(stroke, { { 5.8, 7.2 }, { 9, 4.2 }, { 12.2, 7.2 } });
        polyline(stroke, { { 5.8, 10.8 }, { 9, 13.8 }, { 12.2, 10.8 } });
        break;
    case BomLineIcon::ChevronRight:
        polyline(stroke, { { 6.9, 3.8 }, { 12.1, 9 }, { 6.9, 14.2 } });
        break;
    case BomLineIcon::ChevronUp:
        polyline(stroke, { { 4.5, 11.3 }, { 9, 6.7 }, { 13.5, 11.3 } });
        break;
    case BomLineIcon::ChevronDown:
        polyline(stroke, { { 4.5, 6.7 }, { 9, 11.3 }, { 13.5, 6.7 } });
        break;
    case BomLineIcon::Check:
        polyline(stroke, { { 3.6, 9.6 }, { 7.3, 13.2 }, { 14.4, 5 } });
        break;
    }
}

} // namespace

void BomLineIcons::draw(QPainter &painter, BomLineIcon icon, const QRectF &box, const QColor &color,
                        qreal strokeWidth)
{
    if (box.isEmpty() || icon == BomLineIcon::None)
        return;
    QPainterPath stroke;
    QPainterPath fill;
    iconPaths(icon, stroke, fill);
    QTransform toBox;
    toBox.translate(box.left(), box.top());
    toBox.scale(box.width() / DesignSize, box.height() / DesignSize);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(color, strokeWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(toBox.map(stroke));
    if (!fill.isEmpty()) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawPath(toBox.map(fill));
    }
    painter.restore();
}
