#ifndef BOMEMPTYVIEW_H
#define BOMEMPTYVIEW_H

#include <QColor>
#include <QEvent>
#include <QKeySequence>
#include <QPixmap>
#include <QPointer>
#include <QWidget>

class BomDefaultAppPrompt;
class BomPillButton;
class BomUpdateNotice;
class QAbstractButton;
class QDropEvent;
class QMenu;
class QMimeData;
class QWindow;

// What a window with no photo shows (spec §6.4): the flower, "Drag a photo here. / Or pick one to
// open.", an Open Photo pill and a Recent pill with the last photos, and the supported formats.
//
// This widget paints the block and lets every click and drop through to what is underneath, so the
// guide's blank parts act exactly like the canvas. The two pills are widgets of their own in the
// same parent, kept above it. Given the canvas (setCanvas), the pills let the mouse through too
// and the guide picks out of the canvas's events those on a pill's rounded shape: clicks go to
// the pill, drops come out as mimeDataDropped(), and the pills' transparent corners stay canvas.
// The guide keeps itself
// centred in its parent. When the parent is too small, the pills go side by side, else one above
// the other, else as round icon-only buttons side by side, and the guide leaves out the formats
// line, then the icon, then the sentence's second and first lines. The canvas behind it is the
// parent's to paint. Under the block, one notice at a time shows where there is room: the offer to
// open photos with Bom (BomDefaultAppPrompt) while it stands, else word of a newer version
// (BomUpdateNotice). Their buttons are treated like the pills.
class BomEmptyView : public QWidget
{
    Q_OBJECT

public:
    // The parent is the area the guide centres in, and holds the pills too
    explicit BomEmptyView(QWidget *parent);
    ~BomEmptyView() override;

    // Height at the top of the parent that something else covers (on macOS the titlebar, over
    // full-size content). The guide stays in the rest.
    void setTopInset(int inset);

    // The colour the parent paints behind the guide when the user picked one, or an invalid colour
    // for the theme's canvas. On the user's colour the words and pills take the light or the dark
    // palette, whichever reads on it.
    void setBackgroundColor(const QColor &color);

    // Shown in the Open Photo pill's tooltip
    void setOpenShortcut(const QKeySequence &shortcut);

    // The widget under the guide that takes the mouse and drops (the graphics view's viewport).
    // Without one, the pills are ordinary buttons.
    void setCanvas(QWidget *canvas);

    QAbstractButton *openButton() const;
    QAbstractButton *recentButton() const;

    // The offer to open photos with Bom
    BomDefaultAppPrompt *defaultAppPrompt() const;

    // The word of a newer version, in the same row when the offer doesn't hold it
    BomUpdateNotice *updateNotice() const;

    // Dark words on a light background, or light words on a dark one
    bool usesDarkPalette() const;

    // The colour of the quiet small text (the formats line): muted, or what reads on the user's
    // background colour
    QColor quietColor() const;

    // The Recent pill's menu: the most recent photos, or one disabled "No recent photos". It is
    // filled again from the recents list each time the pill opens it.
    QMenu *recentMenu() const { return menu; }
    void fillRecentMenu();

    // Where the parts are, in this widget's coordinates; empty for a part left out to make room
    QRect iconRect() const { return iconArea; }
    QRect sentenceRect() const { return sentenceArea; }
    QRect formatsRect() const { return formatsArea; }

    // The supported-formats line under the pills
    static QString formatsText();

    // The recent photos the menu lists at most, the sizes and spacing (spec §6.1), and the room the
    // guide keeps from the edges of its parent: EdgeMargin around the block with any of its text or
    // icon, PillMargin around the pills alone
    enum : int {
        MaxRecents = 8,
        IconSize = 104,
        IconToSentence = 30,
        LineSpacing = 34,
        SentenceToPills = 36,
        PillSpacing = 12,
        PillsToFormats = 18,
        EdgeMargin = 16,
        PillMargin = 8
    };

    // The pills show and hide with the guide
    void setVisible(bool visible) override;

public slots:
    // Sizes the block from its text, leaves out what doesn't fit and centres it in the parent
    void relayout();

signals:
    void openRequested();
    void recentRequested(const QString &filePath);
    void mimeDataDropped(const QMimeData *mimeData);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    // The pills and the prompt's buttons
    QList<BomPillButton *> buttons() const;
    // Places the notice that has the row under the block as last laid out
    void placePrompt();
    // The visible pill whose rounded shape is at this point on the screen, if any
    BomPillButton *pillAt(const QPointF &globalPos) const;
    // Takes the canvas's events that belong to a pill
    bool filterCanvasEvent(QEvent *event);
    // Follows the mouse over the whole window (which sees every move, whatever the canvas tracks)
    // to light up the pill under it and to retire its tooltip
    void filterWindowEvent(QEvent *event);
    void watchWindow(QWindow *window);
    // Lets a pill the mouse went down on come back up without clicking, and forgets the press
    void cancelPress();
    void hideToolTip();
    // Gives the canvas a drag event of its own, past this guide's filter
    void sendDragToCanvas(QEvent::Type type, const QDropEvent *like);
    void retranslate();
    void updateOpenToolTip();
    void showRecentMenu();
    const QPixmap &iconPixmap(qreal devicePixelRatio);

    // Children of the parent, deleted with the guide
    QPointer<BomPillButton> openPill;
    QPointer<BomPillButton> recentPill;
    QPointer<BomDefaultAppPrompt> prompt;
    QPointer<BomUpdateNotice> notice;
    QMenu *menu;
    QPointer<QWidget> canvas;
    QPointer<QWindow> watchedWindow;
    // The pill the left button went down on, which gets that button's moves and release
    QPointer<BomPillButton> pressedPill;
    Qt::MouseButton pressedButton = Qt::NoButton;
    // The pill whose tooltip the guide is showing
    QPointer<BomPillButton> toolTipPill;
    // The canvas has had a drag come in and not yet go or drop
    bool canvasDragOpen = false;
    bool sendingToCanvas = false;

    QString firstLine;
    QString secondLine;
    QKeySequence openShortcut;
    QColor backgroundColor;
    int topInset = 0;
    // How many of the sentence's lines fit
    int lineCount = 2;

    QRect iconArea;
    QRect sentenceArea;
    QRect formatsArea;
    // The block without its shadow room, in the parent's coordinates
    QRect blockInParent;

    QPixmap iconCache;
};

#endif // BOMEMPTYVIEW_H
