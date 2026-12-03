#ifndef BOMTHEME_H
#define BOMTHEME_H

#include <QColor>
#include <QFont>
#include <QObject>

#include <initializer_list>

class QPaintDevice;

// Tells the windows to repaint when the theme may look different: the "appearance" setting
// changed, or it follows the system and the system switched between light and dark
class BomThemeNotifier : public QObject
{
    Q_OBJECT

public:
    explicit BomThemeNotifier(QObject *parent = nullptr);

    // Looks again and emits changed() if the theme looks different now. On Qt 6, QVApplication
    // calls it when the application palette changes.
    void recheck();

signals:
    void changed();

private:
    int lastAppearance;
    bool lastDark;
};

// Bom's colours and type (spec §6.1), light or dark by the "appearance" setting: 0 follows the
// system, 1 is always light, 2 is always dark
namespace BomTheme {

struct Palette
{
    QColor canvas, ink, muted, faint, soft, softHover, hover, hairline, bar, accent;
    // The settings windows' grouped cards (well, with a fine well-edge), a switch's track when off,
    // the outline of an unchecked box, and raised chips (key caps, number fields on a card)
    QColor well, wellEdge, track, edge, chip;
};

// The appearance setting, or the system's when it is 0
bool isDark();

Palette palette();

// The light (false) or dark (true) palette whatever the appearance, for things drawn on a colour
// the user picked
Palette paletteFor(bool dark);

// The app's system font at a size from the type scale. Weight is CSS-style (400, 500, 600, 700),
// tracking is in em, and tabular digits need Qt 6.7 (other versions keep proportional digits).
QFont font(qreal pointSize, int weight, qreal trackingEm = 0, bool tabularDigits = false);

// The same font with its tracking in pixels at the logical DPI of the device the text is drawn on
// (a widget's screen, or an image) rather than the primary screen's
QFont font(const QPaintDevice *device, qreal pointSize, int weight, qreal trackingEm = 0,
           bool tabularDigits = false);

// Emits changed() when the theme may look different; lives as long as the application
BomThemeNotifier *notifier();

// Words on a background colour the user picked stand out from it at least this much (WCAG's
// minimum for large text)
constexpr qreal MinimumContrast = 3.0;

// WCAG 2 contrast ratio of two opaque colours, from 1 to 21
qreal contrastRatio(const QColor &first, const QColor &second);

// The first of the colours that stands out from the background by MinimumContrast, or the last
QColor firstReadable(std::initializer_list<QColor> colors, const QColor &background);

// Whether words go dark-on-light's opposite on a background: with an invalid colour (the theme's
// canvas), whether the theme is dark; on the user's colour, the palette its brightness suggests,
// unless that palette's ink doesn't stand out from it (a saturated colour near the middle), then
// the other one
bool usesDarkPaletteOn(const QColor &background);

// Quiet small text on a background: muted, or on the user's colour what reads there
QColor quietColorOn(const QColor &background);

} // namespace BomTheme

#endif // BOMTHEME_H
