#ifndef BOMEDITCONTROLS_H
#define BOMEDITCONTROLS_H

#include <QAbstractButton>
#include <QDialog>
#include <QStringList>
#include <QWidget>

#include <functional>

class BomCard;
class BomPopup;
class QHBoxLayout;
class QLabel;
class QPushButton;
class QSpinBox;
class QVBoxLayout;

// The editing windows' parts (spec §6.15: Resize… and Rename…), in the Settings windows' look
// (BomControls): a sheet on the photo window, grouped cards of rows, and the few controls those
// windows don't have yet. Picked by the owner from the design PoC (candidate A, 2026-12-03).
namespace BomEdit {

// A segmented control: a soft track, the chosen segment a raised chip. Left and Right move the
// choice; screen readers hear its name and the chosen item.
class Segmented : public QWidget
{
    Q_OBJECT

public:
    explicit Segmented(const QStringList &items, QWidget *parent = nullptr);

    void setItems(const QStringList &items);
    void setCurrent(int index);
    int current() const { return currentIndex; }
    // Called when the choice changes, by the user or setCurrent
    std::function<void(int)> onChanged;

    // Where a segment is, for tests and hit testing
    QRectF segmentRect(int index) const;

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    bool event(QEvent *event) override;

private:
    void updateAccessibleText();

    QStringList items;
    int currentIndex = 0;
    int hovered = -1;
};

// One choice of several as a card row: its words, any controls after them, a muted value on the
// right and a check while it is chosen. Rows with the same parent are exclusive; a click chooses,
// never unchooses.
class ChoiceRow : public QAbstractButton
{
    Q_OBJECT

public:
    explicit ChoiceRow(const QString &text, QWidget *parent = nullptr);

    void setValue(const QString &value);
    QString value() const;
    // Controls between the words and the value
    void addControl(QWidget *control);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent *event) override;
    void checkStateSet() override;
    void nextCheckState() override;

private:
    QLabel *label;
    QLabel *valueLabel;
    QHBoxLayout *layout;
};

// A thin bar that fills from the left as work gets done: a soft track and an ink fill
class ProgressLine : public QWidget
{
    Q_OBJECT

public:
    explicit ProgressLine(QWidget *parent = nullptr);

    // done of total; total 0 shows an empty track
    void setProgress(int done, int total);
    qreal fraction() const { return amount; }

    QSize sizeHint() const override { return { 120, 4 }; }

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    qreal amount = 0;
};

// The window an editing tool is: attached to the photo window as a sheet on macOS (as Preview's
// Adjust Size and Finder's Rename are), window-modal elsewhere. It deletes itself when closed,
// closes on ⌘W, and repaints in the theme's colours when they change. Show it with open().
class Window : public QDialog
{
    Q_OBJECT

public:
    explicit Window(QWidget *parent);

    // Gives the window and its rows the theme's colours; called again when the theme changes
    virtual void applyTheme();

protected:
    bool event(QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
};

// The rows' words and their values
QFont rowFont();
QFont valueFont();
// A 1-high hairline across
QWidget *hairline();
// A section's name over its card (12/600, muted) and a note under one (12, muted, wrapping)
QLabel *heading(const QString &text);
QLabel *caption(const QString &text);
// A card for rows, with its layout
BomCard *card(QVBoxLayout **layout = nullptr);
// A card row: words on the left, the control on the right (a popup's chevrons 5 from the edge,
// where a switch would end; other controls at the row's inset)
QWidget *controlRow(const QString &text, QWidget *control, QLabel **label = nullptr);
BomPopup *popup(const QStringList &items);
// A number field on a card: a white chip, right-aligned digits
QSpinBox *spinBox(int minimum, int maximum, int value);
// Cancel (soft) and the main button (ink, the default), right-aligned in a row
QHBoxLayout *footerButtons(QPushButton **cancel, QPushButton **primary, const QString &cancelText,
                           const QString &mainText);

} // namespace BomEdit

#endif // BOMEDITCONTROLS_H
