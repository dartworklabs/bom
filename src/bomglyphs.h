#ifndef BOMGLYPHS_H
#define BOMGLYPHS_H

#include <QColor>
#include <QRectF>

class QPainter;

// Bom's line icons (spec §11): drawn with QPainterPath, no icon font
enum class BomGlyph { Previous, Next, Rotate, Share, Trash, Info, Photo, Close, ChevronDown };

// Draws the glyph, designed in an 18 x 18 box, scaled to fill box. The stroke has round caps and
// joins and is strokeWidth wide in the painter's units, whatever the size of the box; the glyphs
// keep far enough from the edges that the stroke stays inside the box.
void drawGlyph(QPainter &painter, BomGlyph glyph, const QRectF &box, const QColor &color,
               qreal strokeWidth = 1.6);

#endif // BOMGLYPHS_H
