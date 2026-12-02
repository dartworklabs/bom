#ifndef BOMEMPTYVIEW_H
#define BOMEMPTYVIEW_H

#include <QKeySequence>
#include <QPixmap>
#include <QWidget>

class BomPillButton;
class QAbstractButton;
class QMenu;
class QMimeData;

// What a window with no photo shows (spec §6.4): the flower, "Drag a photo here. / Or pick one to
// open.", an Open Photo pill and a Recent pill with the last photos, and the common formats.
//
// It is only as big as that block (with room for the shadows) and keeps itself centred in its
// parent, so clicks and drops on the canvas around it still reach whatever is underneath. The
// canvas behind it is the parent's to paint. Drops on the block itself, pills included, come out
// as mimeDataDropped().
class BomEmptyView : public QWidget
{
    Q_OBJECT

public:
    explicit BomEmptyView(QWidget *parent);

    // Height at the top of the parent that something else covers (on macOS the titlebar, over
    // full-size content). The block centres in the rest.
    void setTopInset(int inset);

    // Shown in the Open Photo pill's tooltip
    void setOpenShortcut(const QKeySequence &shortcut);

    QAbstractButton *openButton() const;
    QAbstractButton *recentButton() const;

    // The Recent pill's menu: the most recent photos, or one disabled "No recent photos". It is
    // filled again from the recents list each time the pill opens it.
    QMenu *recentMenu() const { return menu; }
    void fillRecentMenu();

    // Where the parts are, in this widget's coordinates
    QRect iconRect() const { return iconArea; }
    QRect sentenceRect() const { return sentenceArea; }
    QRect formatsRect() const { return formatsArea; }

    // The formats line for the app's readable file extensions (".jpg", ".png", ...): the common
    // ones it can read, then "and more". Empty if it reads none of them.
    static QString formatsText(const QStringList &extensions);

    // The recent photos the menu lists at most, the icon size, and the spacing (spec §6.1)
    enum : int {
        MaxRecents = 8,
        IconSize = 104,
        IconToSentence = 30,
        LineSpacing = 34,
        SentenceToPills = 36,
        PillSpacing = 12,
        PillsToFormats = 18
    };

public slots:
    // Sizes the block from its text and centres it in the parent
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
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    void retranslate();
    void updateOpenToolTip();
    void showRecentMenu();
    const QPixmap &iconPixmap(qreal devicePixelRatio);

    BomPillButton *openPill;
    BomPillButton *recentPill;
    QMenu *menu;

    QString firstLine;
    QString secondLine;
    QString formatsLine;
    QKeySequence openShortcut;
    int topInset = 0;

    QRect iconArea;
    QRect sentenceArea;
    QRect formatsArea;

    QPixmap iconCache;
};

#endif // BOMEMPTYVIEW_H
