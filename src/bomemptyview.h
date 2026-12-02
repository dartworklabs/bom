#ifndef BOMEMPTYVIEW_H
#define BOMEMPTYVIEW_H

#include <QColor>
#include <QKeySequence>
#include <QPixmap>
#include <QPointer>
#include <QWidget>

class BomPillButton;
class QAbstractButton;
class QMenu;
class QMimeData;

// What a window with no photo shows (spec §6.4): the flower, "Drag a photo here. / Or pick one to
// open.", an Open Photo pill and a Recent pill with the last photos, and the supported formats.
//
// This widget paints the block and lets every click and drop through to what is underneath, so the
// guide's blank parts act exactly like the canvas. The two pills are widgets of their own in the
// same parent, kept above it; drops on them come out as mimeDataDropped(). The guide keeps itself
// centred in its parent. When the parent is too small, the pills go side by side, else one above
// the other, else as round icon-only buttons side by side, and the guide leaves out the formats
// line, then the icon, then the sentence's second and first lines. The canvas behind it is the
// parent's to paint.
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

    QAbstractButton *openButton() const;
    QAbstractButton *recentButton() const;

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
    void changeEvent(QEvent *event) override;

private:
    // Dark words on a light background, or light words on a dark one
    bool usesDarkPalette() const;
    void retranslate();
    void updateOpenToolTip();
    void showRecentMenu();
    const QPixmap &iconPixmap(qreal devicePixelRatio);

    // Children of the parent, deleted with the guide
    QPointer<BomPillButton> openPill;
    QPointer<BomPillButton> recentPill;
    QMenu *menu;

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

    QPixmap iconCache;
};

#endif // BOMEMPTYVIEW_H
