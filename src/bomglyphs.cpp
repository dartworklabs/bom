#include "bomglyphs.h"

#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QTransform>

#include <initializer_list>

namespace {

// The design box is 18 x 18. Strokes keep at least 1.8 from its edges, so half of a 1.6 stroke
// and a round cap stay inside it.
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

// The stroked lines and the filled dots of one glyph, in design units
void glyphPaths(BomGlyph glyph, QPainterPath &stroke, QPainterPath &fill)
{
    switch (glyph) {
    case BomGlyph::Previous:
        polyline(stroke, { { 11.16, 3.6 }, { 6.12, 9 }, { 11.16, 14.4 } });
        break;
    case BomGlyph::Next:
        polyline(stroke, { { 6.84, 3.6 }, { 11.88, 9 }, { 6.84, 14.4 } });
        break;
    case BomGlyph::Rotate: {
        // A circle open on the upper left, with the arrowhead at its start: turning right
        const QRectF circle(3.24, 3.96, 11.52, 11.52);
        stroke.arcMoveTo(circle, 100);
        stroke.arcTo(circle, 100, -290);
        polyline(stroke, { { 6.48, 1.8 }, { 8.46, 3.96 }, { 6.3, 5.76 } });
        break;
    }
    case BomGlyph::Share:
        // A tray with an arrow leaving it upwards
        polyline(stroke,
                 { { 6.12, 7.56 },
                   { 4.32, 7.56 },
                   { 4.32, 15.48 },
                   { 13.68, 15.48 },
                   { 13.68, 7.56 },
                   { 11.88, 7.56 } });
        polyline(stroke, { { 9, 11.16 }, { 9, 1.8 } });
        polyline(stroke, { { 6.3, 4.32 }, { 9, 1.8 }, { 11.7, 4.32 } });
        break;
    case BomGlyph::Trash:
        polyline(stroke, { { 3.24, 4.68 }, { 14.76, 4.68 } });
        polyline(stroke, { { 7.2, 4.68 }, { 7.2, 2.7 }, { 10.8, 2.7 }, { 10.8, 4.68 } });
        polyline(stroke, { { 4.86, 4.68 }, { 5.58, 15.48 }, { 12.42, 15.48 }, { 13.14, 4.68 } });
        break;
    case BomGlyph::Info:
        stroke.addEllipse(QRectF(2.52, 2.52, 12.96, 12.96));
        polyline(stroke, { { 9, 8.28 }, { 9, 12.24 } });
        fill.addEllipse(QPointF(9, 6.12), 0.99, 0.99);
        break;
    case BomGlyph::Photo:
        // A frame with a mountain and the sun
        stroke.addRoundedRect(QRectF(2.16, 3.6, 13.68, 10.8), 1.44, 1.44);
        polyline(stroke,
                 { { 2.16, 12.6 },
                   { 6.84, 8.28 },
                   { 10.08, 11.16 },
                   { 11.88, 9.72 },
                   { 15.84, 12.96 } });
        fill.addEllipse(QPointF(11.88, 6.48), 1.08, 1.08);
        break;
    case BomGlyph::Close:
        polyline(stroke, { { 5.04, 5.04 }, { 12.96, 12.96 } });
        polyline(stroke, { { 12.96, 5.04 }, { 5.04, 12.96 } });
        break;
    case BomGlyph::ChevronDown:
        polyline(stroke, { { 5, 7 }, { 9, 11 }, { 13, 7 } });
        break;
    case BomGlyph::Window:
        stroke.addRoundedRect(QRectF(2.4, 3.4, 13.2, 11.2), 2.2, 2.2);
        polyline(stroke, { { 2.4, 6.9 }, { 15.6, 6.9 } });
        break;
    case BomGlyph::Sliders:
        polyline(stroke, { { 2.5, 5.5 }, { 4.4, 5.5 } });
        stroke.addEllipse(QPointF(6.5, 5.5), 2, 2);
        polyline(stroke, { { 8.6, 5.5 }, { 15.5, 5.5 } });
        polyline(stroke, { { 2.5, 12.5 }, { 9.4, 12.5 } });
        stroke.addEllipse(QPointF(11.5, 12.5), 2, 2);
        polyline(stroke, { { 13.6, 12.5 }, { 15.5, 12.5 } });
        break;
    case BomGlyph::Keyboard:
        stroke.addRoundedRect(QRectF(2, 4.4, 14, 9.2), 2, 2);
        for (const qreal x : { 5.2, 7.75, 10.25, 12.8 })
            fill.addEllipse(QPointF(x, 7.6), 0.75, 0.75);
        polyline(stroke, { { 6.6, 10.6 }, { 11.4, 10.6 } });
        break;
    case BomGlyph::ChevronUpDown:
        // A popup's ⌃⌄
        polyline(stroke, { { 5.8, 7.2 }, { 9, 4.2 }, { 12.2, 7.2 } });
        polyline(stroke, { { 5.8, 10.8 }, { 9, 13.8 }, { 12.2, 10.8 } });
        break;
    case BomGlyph::ChevronRight:
        polyline(stroke, { { 6.9, 3.8 }, { 12.1, 9 }, { 6.9, 14.2 } });
        break;
    case BomGlyph::ChevronUp:
        // ChevronDown turned over
        polyline(stroke, { { 5, 11 }, { 9, 7 }, { 13, 11 } });
        break;
    case BomGlyph::Check:
        polyline(stroke, { { 3.6, 9.6 }, { 7.3, 13.2 }, { 14.4, 5 } });
        break;
    }
}

} // namespace

void drawGlyph(QPainter &painter, BomGlyph glyph, const QRectF &box, const QColor &color,
               qreal strokeWidth)
{
    if (box.isEmpty())
        return;

    QPainterPath stroke;
    QPainterPath fill;
    glyphPaths(glyph, stroke, fill);

    // Scale the paths rather than the painter, so the stroke keeps its width in any box
    QTransform toBox;
    toBox.translate(box.left(), box.top());
    toBox.scale(box.width() / DesignSize, box.height() / DesignSize);

    // Half the pen (and a little for antialiasing) must stay inside the box. At the usual sizes the
    // design's own margin covers it; otherwise shrink the glyph about the box's centre and move it
    // inside.
    const qreal reach = strokeWidth / 2 + 0.25;
    const QRectF allowed = box.adjusted(reach, reach, -reach, -reach);
    if (allowed.isEmpty())
        return;
    const QRectF designBounds = stroke.boundingRect().united(fill.boundingRect());
    const QRectF placed = toBox.mapRect(designBounds);
    if (!allowed.contains(placed)) {
        const qreal scale = qMin(qreal(1),
                                 qMin(allowed.width() / qMax(placed.width(), qreal(0.001)),
                                      allowed.height() / qMax(placed.height(), qreal(0.001))));
        const QPointF centre = box.center();
        QTransform shrink;
        shrink.translate(centre.x(), centre.y());
        shrink.scale(scale, scale);
        shrink.translate(-centre.x(), -centre.y());
        toBox *= shrink;

        const QRectF shrunk = toBox.mapRect(designBounds);
        const qreal dx = shrunk.left() < allowed.left() ? allowed.left() - shrunk.left()
                : shrunk.right() > allowed.right()      ? allowed.right() - shrunk.right()
                                                        : 0;
        const qreal dy = shrunk.top() < allowed.top() ? allowed.top() - shrunk.top()
                : shrunk.bottom() > allowed.bottom()  ? allowed.bottom() - shrunk.bottom()
                                                      : 0;
        toBox *= QTransform::fromTranslate(dx, dy);
    }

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
