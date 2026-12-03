#ifndef BOMLINEICONS_H
#define BOMLINEICONS_H

#include <QColor>
#include <QRectF>

class QPainter;

// The line icons of the settings windows (spec §11 style: QPainterPath strokes with round caps, no
// icon font), designed in an 18 x 18 box
enum class BomLineIcon {
    None,
    // Advanced Settings' sidebar
    Window,
    Photo,
    Sliders,
    Keyboard,
    // Controls
    ChevronUpDown,
    ChevronRight,
    ChevronUp,
    ChevronDown,
    Check,
};

namespace BomLineIcons {

// Draws the icon scaled to fill box, its lines strokeWidth wide in the painter's units
void draw(QPainter &painter, BomLineIcon icon, const QRectF &box, const QColor &color,
          qreal strokeWidth = 1.6);

} // namespace BomLineIcons

#endif // BOMLINEICONS_H
