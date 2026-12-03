#ifndef BOMCONTROLBAR_H
#define BOMCONTROLBAR_H

#include <QKeySequence>
#include <QPointer>
#include <QTimer>
#include <QVariantAnimation>
#include <QWidget>

class BomBarButton;
class BomFloatingFace;
class QAbstractButton;
class QMimeData;
class QWindow;

// The pill bar that floats over the photo (spec §6.2): ‹ Previous · "3 / 9" · Next › │ Rotate ·
// Share · Delete │ Info, centred across the photo area, 20 above its bottom.
//
// It comes up when the mouse moves over the window and fades out (160 ms) when the mouse has been
// still for 2.2 s, or 0.7 s after it left the window, but not while the pointer is on the bar, a
// button is pressed or a button has keyboard focus. Keys never bring it up, so paging through
// photos with the keyboard leaves them alone.
//
// The widget is exactly the bar's pill, masked to its rounded shape: presses, hover and drops on
// the shape are the bar's, and everything around it stays the photo's. A sibling just under it
// paints the face (shadow, fill, hairline edge, separators and the position). Left presses and
// double clicks on the bar end there, so a double click on it doesn't go full screen; other mouse
// buttons and the context menu go on to the window, and the wheel and trackpad gestures go to the
// canvas as if the bar weren't there.
//
// The bar shows words beside the icons when the window is at least 660 wide and they fit, else
// icons only. Narrower than that, a compact bar leaves out the position and the room between the
// buttons, then Share, Info, Rotate and Delete in that order; where not even Previous and Next fit
// (or the area is too short for the bar), it stays hidden.
class BomControlBar : public QWidget
{
    Q_OBJECT

public:
    enum class Button { Previous, Next, Rotate, Share, Delete, Info };
    enum class Layout { Labelled, IconsOnly, Compact, Hidden };

    // The parent is what the bar floats over (the graphics view's frame), and holds its face too
    explicit BomControlBar(QWidget *parent);
    ~BomControlBar() override;

    // Where the photo shown is in its folder: a zero-based index and the number of photos, shown
    // as "3 / 9" for (2, 9). Without a count, or with the index outside it, no position shows.
    void setPosition(int index, int count);
    QString positionText() const;

    // The Info button's "on" look, while the info panel (until PR 4, the file info dialog) is
    // open. Doesn't emit infoToggled().
    void setInfoOpen(bool open);
    bool isInfoOpen() const;

    // The bar's pill in the parent's coordinates, also while it is hidden: where it shows. With
    // the Hidden layout it has no width, at the middle of the area.
    QRect barRect() const;

    // The photo area, in the parent's coordinates, that the bar centres in: until set, the whole
    // parent. The info panel narrows it.
    void setArea(const QRect &area);
    QRect area() const;

    Layout layoutMode() const { return mode; }

    // Whether there is a photo to work on: one shown, one on its way or one that couldn't be
    // opened. Without one the bar hides (once the event loop turns, so closing a photo and
    // opening the next in one go keeps it up) and mouse moves don't bring it back.
    void setAvailable(bool available);
    bool isAvailable() const { return available; }

    // The widget under the bar that takes the wheel and trackpad gestures over it (the graphics
    // view's viewport)
    void setCanvas(QWidget *canvas);

    // Up, as the mouse moving does: fades in and starts the countdown to hiding
    void reveal();
    // Fades out now
    void conceal();
    // Up, or on its way up
    bool isRevealed() const { return revealed; }
    // How much of the bar shows, from 0 (hidden) to 1, following the fade
    qreal revealAmount() const { return opacity; }

    // Shown in the button's tooltip, "Next (→)"
    void setShortcut(Button button, const QKeySequence &shortcut);

    QAbstractButton *button(Button button) const;

#ifdef QV_TEST_IDENTITY
    // Builds for manual testing only: draws the button as if the mouse were on it, until the
    // mouse says otherwise, for posed screenshots of the app
    void setButtonHovered(Button button, bool hovered);
    bool isButtonHovered(Button button) const;
#endif

    // Where the position sits, in the bar's coordinates; empty when it doesn't show
    QRect positionRect() const { return positionArea; }

    // Shortens the waits, for tests: still, after leaving the window, and the fade
    void setTimings(int idleMsec, int leaveMsec, int fadeMsec);

    // Sizes and waits (spec §6.1): the bar 46 high and 20 above the bottom of the area, buttons 34
    // high with an 18 glyph and 6 to the words, at least 16 from the area's sides (and 8 from its
    // top), words from a 660-wide window, hidden after 2.2 s still or 0.7 s outside, a 160 ms fade
    enum : int {
        Height = 46,
        ButtonHeight = 34,
        GlyphSize = 18,
        GlyphGap = 6,
        BottomMargin = 20,
        SideMargin = 16,
        TopMargin = 8,
        LabelledWindowWidth = 660,
        IdleMsec = 2200,
        LeaveMsec = 700,
        FadeMsec = 160
    };

    // Showing is reveal(), hiding is at once
    void setVisible(bool visible) override;

signals:
    void previousRequested();
    void nextRequested();
    void rotateRequested();
    void shareRequested();
    void deleteRequested();
    void infoToggled(bool open);

    // Files dropped on the bar, to open as if dropped on the photo
    void mimeDataDropped(const QMimeData *mimeData);

    // The bar moved, changed size, or faded in or out a little more: what sits above it follows
    void placementChanged();

protected:
    bool event(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    // Lays the bar out for the area and the window's width
    void relayout();
    // The room the position needs for the widest digits, so the bar keeps its width while paging
    int positionWidth() const;
    void retranslate();
    void updatePositionText();
    void updateToolTips();
    void paintFace(QPainter &painter, const QRectF &pill);
    void applyVisible(bool visible);
    void hideNow();
    void fadeTo(qreal target);
    void repaintAll();
    // Something keeps the bar up: the pointer on it, a button held down or focused from the keys
    bool isHeld() const;
    void watchWindow(QWindow *window);
    void pointerMoved(const QPointF &globalPos);
    // Hands a wheel or trackpad gesture over the bar to the canvas
    bool passToCanvas(QEvent *event);

    BomBarButton *buttons[6];
    QKeySequence shortcuts[6];
    QPointer<BomFloatingFace> face;
    QPointer<QWidget> canvas;
    QPointer<QWindow> watchedWindow;

    QTimer idleTimer;
    QTimer leaveTimer;
    QTimer unavailableTimer;
    QVariantAnimation fade;
    int fadeMsec = FadeMsec;
    qreal opacity = 0;
    bool revealed = false;
    bool available = false;

    QRect areaRect;
    bool hasArea = false;
    Layout mode = Layout::IconsOnly;
    QRect pillRect;
    QRect positionArea;
    QList<int> separators;

    int index = -1;
    int count = 0;
    QString position;

    // The pointer's last place on the screen, as the window saw it, and whether it is in the
    // window
    QPointF pointerPos;
    bool pointerKnown = false;
    bool pointerInWindow = false;
};

#endif // BOMCONTROLBAR_H
