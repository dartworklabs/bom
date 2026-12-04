#include "bomglyphs.h"

#include <QGuiApplication>
#include <QIconEngine>
#include <QLineF>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPen>
#include <QPixmap>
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

void closedPolyline(QPainterPath &path, std::initializer_list<QPointF> points)
{
    polyline(path, points);
    path.closeSubpath();
}

// A circle open on the upper left with the arrowhead at its start, turning right (or left)
void rotateArrow(QPainterPath &stroke, bool clockwise)
{
    const QRectF circle(3.24, 3.96, 11.52, 11.52);
    QPainterPath path;
    path.arcMoveTo(circle, 100);
    path.arcTo(circle, 100, -290);
    polyline(path, { { 6.48, 1.8 }, { 8.46, 3.96 }, { 6.3, 5.76 } });
    if (!clockwise) {
        QTransform mirror;
        mirror.translate(DesignSize, 0);
        mirror.scale(-1, 1);
        path = mirror.map(path);
    }
    stroke.addPath(path);
}

void magnifier(QPainterPath &stroke)
{
    stroke.addEllipse(QRectF(2.6, 2.6, 10, 10));
    polyline(stroke, { { 11.1, 11.1 }, { 15.4, 15.4 } });
}

// Two triangles facing each other across a dashed line, as Preview's flip icons
QPainterPath flipPath()
{
    QPainterPath path;
    closedPolyline(path, { { 7, 4.2 }, { 2.4, 13.8 }, { 7, 13.8 } });
    closedPolyline(path, { { 11, 4.2 }, { 15.6, 13.8 }, { 11, 13.8 } });
    for (const qreal y : { 2.4, 6.4, 10.4, 14.4 })
        polyline(path, { { 9, y }, { 9, y + 1.4 } });
    return path;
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
    case BomGlyph::WindowPlus:
        stroke.addRoundedRect(QRectF(2.2, 3.2, 11.4, 9.6), 2, 2);
        polyline(stroke, { { 2.2, 6.2 }, { 13.6, 6.2 } });
        polyline(stroke, { { 14.4, 10.6 }, { 14.4, 15.8 } });
        polyline(stroke, { { 11.8, 13.2 }, { 17, 13.2 } });
        break;
    case BomGlyph::Folder:
        closedPolyline(stroke,
                       { { 2.4, 4.4 },
                         { 7, 4.4 },
                         { 8.6, 6.2 },
                         { 15.6, 6.2 },
                         { 15.6, 14.4 },
                         { 2.4, 14.4 } });
        break;
    case BomGlyph::Link: {
        QPainterPath link;
        link.addRoundedRect(QRectF(1.8, 6.6, 8.6, 4.8), 2.4, 2.4);
        link.addRoundedRect(QRectF(7.6, 6.6, 8.6, 4.8), 2.4, 2.4);
        QTransform turn;
        turn.translate(9, 9);
        turn.rotate(-45);
        turn.translate(-9, -9);
        stroke.addPath(turn.map(link));
        break;
    }
    case BomGlyph::Clock:
        stroke.addEllipse(QPointF(9, 9), 6.5, 6.5);
        polyline(stroke, { { 9, 5.2 }, { 9, 9 }, { 11.8, 10.6 } });
        break;
    case BomGlyph::OpenWith:
        polyline(stroke, { { 8, 3.4 }, { 3.4, 3.4 }, { 3.4, 14.6 }, { 14.6, 14.6 }, { 14.6, 10 } });
        polyline(stroke, { { 8.6, 9.4 }, { 14.6, 3.4 } });
        polyline(stroke, { { 10.4, 3.4 }, { 14.6, 3.4 }, { 14.6, 7.6 } });
        break;
    case BomGlyph::FinderFolder:
        closedPolyline(stroke,
                       { { 2.4, 4.4 },
                         { 7, 4.4 },
                         { 8.6, 6.2 },
                         { 15.6, 6.2 },
                         { 15.6, 14.4 },
                         { 2.4, 14.4 } });
        stroke.addEllipse(QPointF(8.6, 9.8), 2.1, 2.1);
        polyline(stroke, { { 10.1, 11.3 }, { 12, 13.2 } });
        break;
    case BomGlyph::Reload: {
        const QRectF circle(3.2, 3.2, 11.6, 11.6);
        stroke.arcMoveTo(circle, 70);
        stroke.arcTo(circle, 70, -300);
        polyline(stroke, { { 9.4, 1.8 }, { 11.4, 3.6 }, { 9.6, 5.6 } });
        break;
    }
    case BomGlyph::Undo:
        polyline(stroke, { { 6.2, 3.6 }, { 2.8, 7 }, { 6.2, 10.4 } });
        stroke.moveTo(2.8, 7);
        stroke.lineTo(11.2, 7);
        stroke.cubicTo(13.8, 7, 15.4, 8.8, 15.4, 11);
        stroke.cubicTo(15.4, 13.2, 13.8, 14.8, 11.2, 14.8);
        stroke.lineTo(8, 14.8);
        break;
    case BomGlyph::Copy:
        stroke.addRoundedRect(QRectF(6.4, 6.4, 9.2, 9.2), 1.8, 1.8);
        polyline(stroke, { { 11.6, 6.4 }, { 11.6, 4.2 } });
        stroke.moveTo(11.6, 4.2);
        stroke.quadTo(11.6, 2.4, 9.8, 2.4);
        stroke.lineTo(4.2, 2.4);
        stroke.quadTo(2.4, 2.4, 2.4, 4.2);
        stroke.lineTo(2.4, 9.8);
        stroke.quadTo(2.4, 11.6, 4.2, 11.6);
        stroke.lineTo(6.4, 11.6);
        break;
    case BomGlyph::Paste:
        stroke.addRoundedRect(QRectF(3.4, 3.6, 11.2, 12.2), 2, 2);
        stroke.addRoundedRect(QRectF(6.4, 2.2, 5.2, 2.8), 1.2, 1.2);
        break;
    case BomGlyph::Pencil:
        closedPolyline(stroke,
                       { { 3.4, 14.6 }, { 4, 11.6 }, { 12.2, 3.4 }, { 14.6, 5.8 }, { 6.4, 14 } });
        polyline(stroke, { { 10.6, 5 }, { 13, 7.4 } });
        break;
    case BomGlyph::ZoomIn:
        magnifier(stroke);
        polyline(stroke, { { 5.2, 7.6 }, { 10, 7.6 } });
        polyline(stroke, { { 7.6, 5.2 }, { 7.6, 10 } });
        break;
    case BomGlyph::ZoomOut:
        magnifier(stroke);
        polyline(stroke, { { 5.2, 7.6 }, { 10, 7.6 } });
        break;
    case BomGlyph::ZoomFit:
        polyline(stroke, { { 2.6, 6.6 }, { 2.6, 2.6 }, { 6.6, 2.6 } });
        polyline(stroke, { { 11.4, 2.6 }, { 15.4, 2.6 }, { 15.4, 6.6 } });
        polyline(stroke, { { 15.4, 11.4 }, { 15.4, 15.4 }, { 11.4, 15.4 } });
        polyline(stroke, { { 6.6, 15.4 }, { 2.6, 15.4 }, { 2.6, 11.4 } });
        break;
    case BomGlyph::ZoomActual:
        stroke.addRoundedRect(QRectF(2.2, 3.6, 13.6, 10.8), 2, 2);
        polyline(stroke, { { 5.4, 7.4 }, { 6.6, 6.6 }, { 6.6, 11.6 } });
        polyline(stroke, { { 10.6, 7.4 }, { 11.8, 6.6 }, { 11.8, 11.6 } });
        fill.addEllipse(QPointF(9, 8.1), 0.7, 0.7);
        fill.addEllipse(QPointF(9, 10.6), 0.7, 0.7);
        break;
    case BomGlyph::RotateLeft:
        rotateArrow(stroke, false);
        break;
    case BomGlyph::FlipHorizontal:
        stroke.addPath(flipPath());
        break;
    case BomGlyph::FlipVertical: {
        QTransform turn;
        turn.translate(9, 9);
        turn.rotate(90);
        turn.translate(-9, -9);
        stroke.addPath(turn.map(flipPath()));
        break;
    }
    case BomGlyph::FullScreen:
        polyline(stroke, { { 10.4, 2.6 }, { 15.4, 2.6 }, { 15.4, 7.6 } });
        polyline(stroke, { { 15.4, 2.6 }, { 10.6, 7.4 } });
        polyline(stroke, { { 7.6, 15.4 }, { 2.6, 15.4 }, { 2.6, 10.4 } });
        polyline(stroke, { { 2.6, 15.4 }, { 7.4, 10.6 } });
        break;
    case BomGlyph::Shrink:
        polyline(stroke, { { 7.6, 2.6 }, { 7.6, 7.6 }, { 2.6, 7.6 } });
        polyline(stroke, { { 7.4, 7.4 }, { 2.6, 2.6 } });
        polyline(stroke, { { 10.4, 15.4 }, { 10.4, 10.4 }, { 15.4, 10.4 } });
        polyline(stroke, { { 10.6, 10.6 }, { 15.4, 15.4 } });
        break;
    case BomGlyph::First:
        polyline(stroke, { { 4.4, 3.8 }, { 4.4, 14.2 } });
        polyline(stroke, { { 13, 3.8 }, { 7.8, 9 }, { 13, 14.2 } });
        break;
    case BomGlyph::Last:
        polyline(stroke, { { 13.6, 3.8 }, { 13.6, 14.2 } });
        polyline(stroke, { { 5, 3.8 }, { 10.2, 9 }, { 5, 14.2 } });
        break;
    case BomGlyph::Shuffle:
        stroke.moveTo(2.4, 5.4);
        stroke.lineTo(5.4, 5.4);
        stroke.cubicTo(9.6, 5.4, 9.4, 12.6, 13.4, 12.6);
        stroke.lineTo(15.4, 12.6);
        stroke.moveTo(2.4, 12.6);
        stroke.lineTo(5.4, 12.6);
        stroke.cubicTo(9.6, 12.6, 9.4, 5.4, 13.4, 5.4);
        stroke.lineTo(15.4, 5.4);
        polyline(stroke, { { 13.4, 3.4 }, { 15.4, 5.4 }, { 13.4, 7.4 } });
        polyline(stroke, { { 13.4, 10.6 }, { 15.4, 12.6 }, { 13.4, 14.6 } });
        break;
    case BomGlyph::Slideshow:
        stroke.addRoundedRect(QRectF(2.2, 3.4, 13.6, 11.2), 2, 2);
        closedPolyline(stroke, { { 7.6, 6.6 }, { 11.6, 9 }, { 7.6, 11.4 } });
        break;
    case BomGlyph::Pause:
        polyline(stroke, { { 6.4, 4 }, { 6.4, 14 } });
        polyline(stroke, { { 11.6, 4 }, { 11.6, 14 } });
        break;
    case BomGlyph::NextFrame:
        closedPolyline(stroke, { { 3.8, 4.4 }, { 10.8, 9 }, { 3.8, 13.6 } });
        polyline(stroke, { { 14, 4.4 }, { 14, 13.6 } });
        break;
    case BomGlyph::Slower:
        polyline(stroke, { { 9, 4.6 }, { 4.6, 9 }, { 9, 13.4 } });
        polyline(stroke, { { 14.2, 4.6 }, { 9.8, 9 }, { 14.2, 13.4 } });
        break;
    case BomGlyph::ResetSpeed: {
        const QRectF circle(2.4, 3.6, 13.2, 13.2);
        stroke.arcMoveTo(circle, 200);
        stroke.arcTo(circle, 200, -220);
        polyline(stroke, { { 9, 10.2 }, { 12, 6.8 } });
        fill.addEllipse(QPointF(9, 10.2), 1.1, 1.1);
        break;
    }
    case BomGlyph::Faster:
        polyline(stroke, { { 3.8, 4.6 }, { 8.2, 9 }, { 3.8, 13.4 } });
        polyline(stroke, { { 9, 4.6 }, { 13.4, 9 }, { 9, 13.4 } });
        break;
    case BomGlyph::Save:
        polyline(stroke, { { 2.8, 10.4 }, { 2.8, 15 }, { 15.2, 15 }, { 15.2, 10.4 } });
        polyline(stroke, { { 9, 2.6 }, { 9, 11 } });
        polyline(stroke, { { 5.8, 7.8 }, { 9, 11 }, { 12.2, 7.8 } });
        break;
    case BomGlyph::Gear:
        stroke.addEllipse(QPointF(9, 9), 2.4, 2.4);
        stroke.addEllipse(QPointF(9, 9), 5.3, 5.3);
        for (int i = 0; i < 8; ++i) {
            QLineF inner(QPointF(9, 9), QPointF(9, 3.7));
            inner.setAngle(22.5 + i * 45);
            QLineF outer(QPointF(9, 9), QPointF(9, 2));
            outer.setAngle(22.5 + i * 45);
            polyline(stroke, { inner.p2(), outer.p2() });
        }
        break;
    case BomGlyph::Power: {
        const QRectF circle(2.8, 3.2, 12.4, 12.4);
        stroke.arcMoveTo(circle, 60);
        stroke.arcTo(circle, 60, -300);
        polyline(stroke, { { 9, 1.9 }, { 9, 8.6 } });
        break;
    }
    case BomGlyph::Globe:
        stroke.addEllipse(QPointF(9, 9), 6.6, 6.6);
        stroke.addEllipse(QPointF(9, 9), 2.8, 6.6);
        polyline(stroke, { { 2.4, 9 }, { 15.6, 9 } });
        break;
    case BomGlyph::Question:
        stroke.addEllipse(QRectF(2.52, 2.52, 12.96, 12.96));
        stroke.moveTo(7, 7.2);
        stroke.cubicTo(7, 5.9, 7.9, 5.1, 9.05, 5.1);
        stroke.cubicTo(10.25, 5.1, 11.1, 5.9, 11.1, 6.95);
        stroke.cubicTo(11.1, 8.35, 9.05, 8.6, 9.05, 10.2);
        fill.addEllipse(QPointF(9.05, 12.5), 0.95, 0.95);
        break;
    case BomGlyph::More:
        stroke.addEllipse(QRectF(2.52, 2.52, 12.96, 12.96));
        for (const qreal x : { 6, 9, 12 })
            fill.addEllipse(QPointF(x, 9), 0.95, 0.95);
        break;
    case BomGlyph::Search:
        magnifier(stroke);
        break;
    }
}

// Paints a glyph in the palette's text colour for the mode, at any size: the menus' icons on
// Windows and Linux
class GlyphIconEngine : public QIconEngine
{
public:
    explicit GlyphIconEngine(BomGlyph glyph) : glyph(glyph) { }

    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State state) override
    {
        Q_UNUSED(state)
        const QPalette palette = QGuiApplication::palette();
        QColor color = palette.color(QPalette::Active, QPalette::WindowText);
        // Fusion and the Windows styles draw a highlighted menu row's icon in Active mode
        if (mode == QIcon::Disabled)
            color = palette.color(QPalette::Disabled, QPalette::WindowText);
        else if (mode == QIcon::Selected || mode == QIcon::Active)
            color = palette.color(QPalette::Active, QPalette::HighlightedText);
        // A square at the centre; lines 1.4 wide at menu size (16), as light as the menu's text
        const qreal side = qMin(rect.width(), rect.height());
        const QRectF box(rect.x() + (rect.width() - side) / 2.0,
                         rect.y() + (rect.height() - side) / 2.0, side, side);
        drawGlyph(*painter, glyph, box, color, qMax<qreal>(1, 1.4 * side / 16));
    }

    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        return render(size, mode, state, 1);
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state,
                         qreal scale) override
    {
        return render(size, mode, state, scale);
    }
#endif

    QIconEngine *clone() const override { return new GlyphIconEngine(glyph); }

private:
    QPixmap render(const QSize &size, QIcon::Mode mode, QIcon::State state, qreal scale)
    {
        QPixmap pixmap(size * scale);
        pixmap.setDevicePixelRatio(scale);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        paint(&painter, QRect(QPoint(0, 0), size), mode, state);
        return pixmap;
    }

    BomGlyph glyph;
};

} // namespace

QIcon glyphIcon(BomGlyph glyph)
{
    return QIcon(new GlyphIconEngine(glyph));
}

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
