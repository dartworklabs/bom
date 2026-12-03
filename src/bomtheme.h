#ifndef BOMTHEME_H
#define BOMTHEME_H

#include <QColor>
#include <QFont>
#include <QObject>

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

// The app's system font at a size from the type scale. Weight is CSS-style (400, 500, 600, 700),
// tracking is in em, and tabular digits need Qt 6.7 (other versions keep proportional digits).
QFont font(qreal pointSize, int weight, qreal trackingEm = 0, bool tabularDigits = false);

// Emits changed() when the theme may look different; lives as long as the application
BomThemeNotifier *notifier();

} // namespace BomTheme

#endif // BOMTHEME_H
