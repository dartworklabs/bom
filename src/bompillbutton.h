#ifndef BOMPILLBUTTON_H
#define BOMPILLBUTTON_H

#include "bomglyphs.h"

#include <QAbstractButton>

// A fully round button in Bom's colours (spec §6.1): the ink pill (ink fill, canvas text) or the
// grey pill (soft fill, softHover under the mouse). It can carry a glyph before or after its text,
// or show only its glyph in a round button where there is no room for words. Space and Return
// press it. Only its round shape takes clicks and drops; its corners belong to what is underneath.
// Anything around it, like the ink pill's shadow, is its parent's to paint.
class BomPillButton : public QAbstractButton
{
public:
    enum class Style { Ink, Soft };

    // Which palette it draws with: the theme's, or always the light or dark one (on a background
    // colour the user picked)
    enum class Tone { Theme, Light, Dark };

    explicit BomPillButton(Style style, QWidget *parent = nullptr);

    void setLeadingGlyph(BomGlyph glyph);
    void setTrailingGlyph(BomGlyph glyph);

    // Point size of the label; 14 by default (the empty window's pills)
    void setLabelPointSize(qreal pointSize);

    void setTone(Tone tone);

    // Only the glyph, in a Height x Height circle; the text stays for the tooltip and screen
    // readers
    void setIconOnly(bool iconOnly);
    bool isIconOnly() const { return iconOnly; }

    // Whether the focus ring shows: the button has focus and got it from the keyboard
    bool showsFocusRing() const;

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

    // The size with its words, whether or not it shows them now
    QSize labelledSizeHint() const;

    // Pill height, glyph size and the space between glyph and text (an enum, so Qt 5's C++14
    // build needs no out-of-line definitions)
    enum : int { Height = 46, GlyphSize = 18, GlyphGap = 6 };

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    QFont labelFont() const;

    Style style;
    Tone tone = Tone::Theme;
    bool hasLeadingGlyph = false;
    bool hasTrailingGlyph = false;
    BomGlyph leadingGlyph = BomGlyph::Photo;
    BomGlyph trailingGlyph = BomGlyph::ChevronDown;
    qreal labelPointSize = 14;
    bool focusFromKeyboard = false;
    bool iconOnly = false;
};

#endif // BOMPILLBUTTON_H
