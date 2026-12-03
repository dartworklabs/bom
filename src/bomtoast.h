#ifndef BOMTOAST_H
#define BOMTOAST_H

#include <QElapsedTimer>
#include <QPointer>
#include <QTimer>
#include <QVariantAnimation>
#include <QWidget>

#include <functional>

class BomFloatingFace;
class BomToastAction;
class QAbstractButton;

// A short note over the photo (spec §6.8, §6.13): an ink pill with a line of text and, after a
// dot, an action, as in "Moved to Trash · Undo". One at a time: a new note replaces the one
// showing. It fades in, stays for its time (and longer while the pointer is on it or its action
// has the keyboard focus) and fades out. The action takes a click, or Tab and then Space or
// Return, and closes the note.
//
// Like the bar, the widget is exactly its pill, masked to the shape, and a sibling just under it
// paints the shadow and the fill. Where it sits is its owner's call: MainWindow puts it 10 above
// the bar, or in the bar's place while the bar is hidden.
class BomToast : public QWidget
{
    Q_OBJECT

public:
    // The parent is what the note floats over (the graphics view's frame), and holds its face too
    explicit BomToast(QWidget *parent);
    ~BomToast() override;

    // Shows text and, unless actionText is empty, the action after it, in place of any note
    // showing. After msec on screen (counted only while it shows and neither the pointer nor the
    // focus is on it; the pointer leaving gives it its whole time again) it fades out, so an
    // action is never lost unseen for want of room. Held back for longer than msec in all, it is
    // stale and dropped without showing. With msec 0 or less it stays until dismissed.
    void showMessage(const QString &text, const QString &actionText, std::function<void()> onAction,
                     int msec = 4000);

    // Fades out now
    void dismiss();

    QString text() const { return message; }
    QString actionText() const;
    QAbstractButton *actionButton() const;

    // Up, or on its way up (also while held back)
    bool isShowing() const { return showing; }

    // Showing or still fading out: it wants a place, whether or not it is held back
    bool isPresent() const { return showing || !isHidden(); }

    // Out of sight while its owner has no room for it; its time goes on, and it fades in again
    // when let back
    void setHeldBack(bool held);
    bool isHeldBack() const { return heldBack; }

    // Whether it fits the widest it may be with its action (or its words) readable
    bool fitsWidth() const;
    // How much of the note shows, from 0 to 1, following the fade
    qreal revealAmount() const { return opacity; }

    // The widest the note may be; longer text ends in an ellipsis
    void setMaximumNoteWidth(int width);

    // Shortens the fade, for tests
    void setFadeDuration(int msec);

    // For tests: the time, in milliseconds, the note's clock reads (a steady clock by default), and
    // settling it now as the note's timer does when it fires, so tests can step time by hand
    void setClock(std::function<qint64()> now);
    void checkTime();

    // Height 34 (the bar's buttons), 16 from the ends to the words, a 160 ms fade
    enum : int { Height = 34, Padding = 16, FadeMsec = 160 };

    // Showing is showMessage(), hiding is at once
    void setVisible(bool visible) override;

signals:
    // Shown, hidden or resized: its owner places it again
    void placementChanged();

protected:
    bool event(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;

private:
    void relayout();
    void paintFace(QPainter &painter, const QRectF &pill);
    void applyVisible(bool visible);
    void hideNow();
    void fadeTo(qreal target);
    void repaintAll();
    // The note's time is two budgets: its time on screen, spent only while it shows and neither
    // the pointer nor the focus holds it, and its time held back, spent while it waits out of
    // sight. Every change first settles: the time since the last settling goes to whichever budget
    // was running, and if that budget is spent the note ends (fading out, or dropped unseen after
    // waiting) and settle() says so. Only then does the change go ahead, and arm() starts the
    // budget that runs next and the timer for it.
    bool settle();
    void arm();
    // Ends the note's time and its action, without touching how it looks
    void stop();
    qint64 currentTime() const;
    void triggerAction();
    // Lets a press on the action come up without clicking
    void cancelPress();

    BomToastAction *action;
    QPointer<BomFloatingFace> face;

    QString message;
    QString shownMessage;
    std::function<void()> callback;
    int duration = 4000;
    int maximumWidth = QWIDGETSIZE_MAX;

    QTimer dismissTimer;
    enum class Budget { None, Display, Waiting };
    Budget running = Budget::None;
    qint64 displayLeft = 0;
    qint64 waitLeft = 0;
    qint64 lastSettled = 0;
    std::function<qint64()> clockSource;
    QVariantAnimation fade;
    int fadeMsec = FadeMsec;
    qreal opacity = 0;
    bool showing = false;
    bool hovered = false;
    bool heldBack = false;
    bool readable = true;

    // Which note this is, counting from the first, and the note the action's press began on
    quint64 note = 0;
    quint64 pressedNote = 0;

    // Where the text and the dot sit, in the note's coordinates, and whether the dot shows
    qreal textLeft = 0;
    qreal dotLeft = 0;
    bool showsDot = false;
};

#endif // BOMTOAST_H
