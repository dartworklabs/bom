#ifndef QVLOADINGINDICATOR_H
#define QVLOADINGINDICATOR_H

#include <QWidget>
#include <QTimer>
#include <QVariantAnimation>

// A small "Loading…" pill near the bottom of the view while a file takes a while to load, e.g.
// while a cloud drive downloads it. It appears only after a short delay so that quick loads don't
// flash it, and it fades in and out. It is drawn like the bar (spec §6.2): 28 high, in the bar's
// fill with its hairline edge and a soft shadow, so the two read as one family. In an area too
// narrow for its words it is round, with the spinner alone, and where even that doesn't fit inside
// the area it doesn't show.
class QVLoadingIndicator : public QWidget
{
    Q_OBJECT

public:
    explicit QVLoadingIndicator(QWidget *parent);

    void setLoading(bool loading);

    // Where the pill goes: centred across area, its bottom edge at bottomY, both in the parent's
    // coordinates. Without a placement it sits 24 above the bottom of the parent, centred.
    void setPlacement(const QRect &area, int bottomY);

    // Out of sight while the window has no room for it (the bar showing in a short photo area),
    // back when there is room if it is still loading
    void setHeldBack(bool heldBack);

    // Keeps the pill where its placement says
    void updatePosition();

    // Whether it shows its words, rather than the spinner alone
    bool showsText() const { return pillWidth == labelledWidth; }

    // The pill, in the parent's coordinates (the widget is larger by the room for its shadow)
    QRect pillRect() const;

    // The pill's height, and how far above the bottom it sits without a placement (an enum, so
    // Qt 5's C++14 build needs no out-of-line definitions)
    enum : int { PILL_HEIGHT = 28, BOTTOM_MARGIN = 24 };

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    void fadeTo(qreal targetOpacity);
    // Shows or hides it as the load, the delay and the room say
    void refresh();

    QString text;
    QTimer showDelayTimer;
    QVariantAnimation fadeAnimation;
    QVariantAnimation spinAnimation;
    qreal opacity = 0;
    int spinAngle = 0;
    bool isLoading = false;
    // The pill with its words, and the width it has now: that, or round with the spinner alone
    // where the area is too narrow for the words
    int labelledWidth = 0;
    int pillWidth = 0;
    bool hasPlacement = false;
    QRect placementArea;
    int placementBottom = -1;
    // The delay since the load began has passed; the window holds it back; it fits its area
    bool delayPassed = false;
    bool heldBack = false;
    bool fitsArea = true;

    constexpr static int SHOW_DELAY_MS = 250;
    constexpr static int FADE_MS = 150;
    constexpr static int SPIN_MS = 900;
    constexpr static int LEFT_PADDING = 12;
    constexpr static int RIGHT_PADDING = 13;
    constexpr static int SPINNER_SIZE = 14;
    constexpr static int SPACING = 8;
    // The least room kept between the pill and the sides of its area
    constexpr static int SIDE_MARGIN = 8;
    // Room around the pill for its shadow (blur 12 and 6 down)
    constexpr static int SHADOW_ROOM = 26;
};

#endif // QVLOADINGINDICATOR_H
