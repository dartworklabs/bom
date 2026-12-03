#ifndef BOMPILLBUTTON_H
#define BOMPILLBUTTON_H

#include "bomglyphs.h"

#include <QAbstractButton>

// A fully round button in Bom's colours (spec §6.1): the ink pill (ink fill, canvas text) or the
// grey pill (soft fill, softHover under the mouse), and the text pill, a link, of the smaller
// prompts. While disabled it is drawn faint. It can carry a glyph before or after its text,
// or show only its glyph in a round button where there is no room for words. Space and Return
// press it. Only its rounded shape counts as the button: a click must start and end inside it, and
// the mouse is over it only there. Anything around it, like the ink pill's shadow, is its parent's
// to paint.
class BomPillButton : public QAbstractButton
{
public:
    // Text is muted words with no fill until the mouse is over them, a link
    enum class Style { Ink, Soft, Text };

    // Which palette it draws with: the theme's, or always the light or dark one (on a background
    // colour the user picked)
    enum class Tone { Theme, Light, Dark };

    explicit BomPillButton(Style style, QWidget *parent = nullptr);

    // The words' colour in place of the palette's (the text pill's muted), for a background of the
    // user's own where that wouldn't read; an invalid colour goes back to the palette's
    void setTextColor(const QColor &color);

    void setLeadingGlyph(BomGlyph glyph);
    void setTrailingGlyph(BomGlyph glyph);

    // Point size of the label; 14 by default (the empty window's pills)
    void setLabelPointSize(qreal pointSize);

    // Height of the pill and the space between its edge and its words where there is no glyph;
    // Height and 22 by default (the empty window's pills)
    void setPillHeight(int height, int textPadding);

    void setTone(Tone tone);

    // Only the glyph, in a circle as wide as the pill is high; the text stays for the tooltip and
    // screen readers
    void setIconOnly(bool iconOnly);
    bool isIconOnly() const { return iconOnly; }

    // Whether the focus ring shows: the button has focus and got it from the keyboard
    bool showsFocusRing() const;

    // Whether a point (in this widget's coordinates) is on the pill's rounded shape, not in the
    // transparent corners around it
    bool shapeContains(const QPointF &pos) const;

    // Under the mouse: set from hover events, or by whoever passes the mouse on to the pill
    void setHovered(bool hovered);
    bool isHovered() const { return hovered; }

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

    // The size with its words, whether or not it shows them now: measured in the font its words are
    // painted in, on this widget's screen
    QSize labelledSizeHint() const;

    // The font its words are painted in (600, -0.005em, at the label's point size, for this
    // widget's screen)
    QFont labelFont() const;

    // Default pill height, glyph size and the space between glyph and text (an enum, so Qt 5's
    // C++14 build needs no out-of-line definitions)
    enum : int { Height = 46, GlyphSize = 18, GlyphGap = 6 };

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    bool hitButton(const QPoint &pos) const override;

private:
    Style style;
    Tone tone = Tone::Theme;
    bool hasLeadingGlyph = false;
    bool hasTrailingGlyph = false;
    BomGlyph leadingGlyph = BomGlyph::Photo;
    BomGlyph trailingGlyph = BomGlyph::ChevronDown;
    qreal labelPointSize = 14;
    int pillHeight = Height;
    int textPadding;
    bool focusFromKeyboard = false;
    bool iconOnly = false;
    bool hovered = false;
    QColor textColor;
};

#endif // BOMPILLBUTTON_H
