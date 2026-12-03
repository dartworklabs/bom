#ifndef BOMCONTROLS_H
#define BOMCONTROLS_H

#include "bomglyphs.h"

#include <QCheckBox>
#include <QComboBox>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QStyledItemDelegate>
#include <QWidget>

// The controls of the Settings and Advanced Settings windows (spec §6.6, the owner's candidate A
// of 2026-12-03): grouped cards of 40-high rows, switches, rows with a trailing check, plain
// popups and key caps, painted with Bom's tokens. Only those two windows use them.
namespace BomControls {

// A card's rows, their side padding and the inset of the hairlines between them
constexpr int RowHeight = 40;
constexpr int RowInset = 14;
constexpr int CardRadius = 10;

// Gives the window Bom's light or dark palette; labels with the property bomMuted get the muted
// colour, and item views with the property bomOnCard let their card show through. Call it again
// when the theme changes.
void themeWindow(QWidget *window);

// Gives push buttons (by their property bomKind: "primary" ink pill, "secondary" soft pill (the
// default), "text" muted text, "swatch" a colour dot and its name), a button box with its buttons,
// spin boxes (a white chip with chevrons) and a scroll area's scroll bars (thin, except on macOS,
// whose own are) Bom's look. They draw with Fusion underneath, the same on every platform; no other
// widget's style changes.
void applyStyle(QWidget *widget);

// The ink ring a control shows while it has keyboard focus, drawn just inside rect
void paintFocusRing(QPainter *painter, const QRectF &rect, qreal radius);

// Whether the widget has focus that came from the keyboard, so it shows its focus ring
bool hasKeyboardFocus(const QWidget *widget);

} // namespace BomControls

// A grouped card: the rows in its layout on a pale well with a fine edge, divided by hairlines
// inset from both sides. Hidden rows take no hairline.
class BomCard : public QWidget
{
    Q_OBJECT

public:
    explicit BomCard(QWidget *parent = nullptr);

protected:
    void paintEvent(QPaintEvent *event) override;
};

// A 1-pixel line in the hairline colour, along the longer side of the widget
class BomHairline : public QWidget
{
    Q_OBJECT

public:
    explicit BomHairline(QWidget *parent = nullptr);

protected:
    void paintEvent(QPaintEvent *event) override;
};

// A card row that holds a label and controls in its layout. A click on the row outside its
// controls clicks its click target (the switch of a row whose label is a separate label).
class BomRow : public QWidget
{
    Q_OBJECT

public:
    explicit BomRow(QWidget *parent = nullptr);

    void setClickTarget(QAbstractButton *button);

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    QPointer<QAbstractButton> clickTarget;
    bool pressed = false;
};

// An on/off switch. With text it is a whole card row (the text on the left, the switch on the
// right, the row clickable); without text it is the switch alone, for a row that has its own label.
class BomSwitch : public QCheckBox
{
    Q_OBJECT

public:
    explicit BomSwitch(QWidget *parent = nullptr);
    explicit BomSwitch(const QString &text, QWidget *parent = nullptr);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

    // The track, in the switch's coordinates
    QRect trackRect() const;

protected:
    bool hitButton(const QPoint &pos) const override;
    void paintEvent(QPaintEvent *event) override;
};

// One choice of several as a card row: its text, and a check on the right while it is chosen
class BomChoiceRow : public QRadioButton
{
    Q_OBJECT

public:
    explicit BomChoiceRow(QWidget *parent = nullptr);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    bool hitButton(const QPoint &pos) const override;
    void paintEvent(QPaintEvent *event) override;
};

// A plain popup for a card row: the chosen value in the muted colour, right-aligned, with ⌃⌄ after
// it. It is wide enough for every item (and any reserved text) in its font, so a value is never cut
// short. On macOS the list is the native menu, as for any combo box there.
class BomPopup : public QComboBox
{
    Q_OBJECT

public:
    explicit BomPopup(QWidget *parent = nullptr);

    // Texts the popup may show later without being one of its items now, kept in its width
    void setReservedTexts(const QStringList &texts);

    // Where the value is drawn
    QRect valueRect() const;

    // Whether an item can be picked; one that can't stands for a value that isn't a choice
    bool isPickable(int index) const;

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    // Once a choice is current, removes the items after it that can't be picked
    void dropUnpickable(int index);

    QStringList reservedTexts;
};

// A whole card that is a button: its text on the left and › on the right, or for an action that
// stays in the window no ›, and maybe a short muted note on the right
class BomRowButton : public QPushButton
{
    Q_OBJECT

public:
    explicit BomRowButton(QWidget *parent = nullptr);

    void setShowsChevron(bool showsChevron);

    // Muted, at the right; shortened to the room the text leaves
    void setTrailingText(const QString &text);
    QString trailingText() const { return trailing; }

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    bool chevron = true;
    QString trailing;
};

// The sidebar of Advanced Settings: a list of pages, each with a line icon, the chosen one on a
// soft fill. It is an ordinary list for the keyboard (arrows) and for screen readers.
class BomSidebar : public QListWidget
{
    Q_OBJECT

public:
    static constexpr int Width = 196;
    static constexpr int ItemHeight = 30;
    static constexpr int ItemGap = 2;

    explicit BomSidebar(QWidget *parent = nullptr);

    // Adds a page called text, with a glyph
    void addPage(BomGlyph glyph, const QString &text);
};

// Draws a table of shortcuts as rows on a card: the action's name, and each of its key sequences
// as a key cap on the right. A row's caps are the sequences in the second column's Qt::UserRole
// (native text).
class BomKeyCapDelegate : public QStyledItemDelegate
{
    Q_OBJECT

public:
    static constexpr int RowHeight = 38;

    explicit BomKeyCapDelegate(QObject *parent = nullptr);

    // The key sequences a cell has
    static QStringList keyCaps(const QModelIndex &index);

    // How wide a row of these caps is
    static int capsWidth(const QStringList &caps);

    // Where the caps that fit in a cell go, right-aligned: the last ones; elided is set when the
    // rest don't fit, which then share one "…" cap before them
    static QVector<QRectF> capRects(const QRect &cell, const QStringList &caps,
                                    bool *elided = nullptr);

    // Where that "…" cap goes, before the caps shown (capRects)
    static QRectF ellipsisCap(const QRect &cell, const QVector<QRectF> &shown);

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override;
};

#endif // BOMCONTROLS_H
