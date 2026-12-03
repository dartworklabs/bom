#ifndef BOMGLYPHS_H
#define BOMGLYPHS_H

#include <QColor>
#include <QIcon>
#include <QRectF>

class QPainter;

// Bom's line icons (spec §11): drawn with QPainterPath, no icon font. The photo bar and the empty
// window use the first nine; the settings windows (§6.6) and the menus on Windows and Linux (§6.16)
// the rest.
enum class BomGlyph {
    Previous,
    Next,
    Rotate,
    Share,
    Trash,
    Info,
    Photo,
    Close,
    ChevronDown,
    // Advanced Settings' sidebar
    Window,
    Sliders,
    Keyboard,
    // The settings windows' controls
    ChevronUpDown,
    ChevronRight,
    ChevronUp,
    Check,
    // Menus (Info, Trash, Close, Previous, Next, Rotate and Sliders above too)
    WindowPlus,
    Folder,
    Link,
    Clock,
    OpenWith,
    FinderFolder,
    Reload,
    Undo,
    Copy,
    Paste,
    Pencil,
    ZoomIn,
    ZoomOut,
    ZoomFit,
    ZoomActual,
    RotateLeft,
    FlipHorizontal,
    FlipVertical,
    FullScreen,
    // Two arrows pointing in: Resize…
    Shrink,
    First,
    Last,
    Shuffle,
    Slideshow,
    Pause,
    NextFrame,
    Slower,
    ResetSpeed,
    Faster,
    Save,
    Gear,
    Power,
    Globe,
    Question,
    More,
    Search,
};

// Draws the glyph, designed in an 18 x 18 box, scaled to fill box. The stroke has round caps and
// joins and is strokeWidth wide in the painter's units, whatever the size of the box. The glyph
// stays inside the box: when a small box or a wide pen would push the stroke past its edges, the
// glyph is drawn smaller, inset by half the pen.
void drawGlyph(QPainter &painter, BomGlyph glyph, const QRectF &box, const QColor &color,
               qreal strokeWidth = 1.6);

// The glyph as a QIcon of any size, in the application palette's text colour (its disabled and
// highlighted text colours for those modes): what menus show on Windows and Linux
QIcon glyphIcon(BomGlyph glyph);

#endif // BOMGLYPHS_H
