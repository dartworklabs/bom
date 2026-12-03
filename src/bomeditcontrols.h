#ifndef BOMEDITCONTROLS_H
#define BOMEDITCONTROLS_H

#include <QAbstractButton>
#include <QDialog>
#include <QHash>
#include <QImage>
#include <QListWidget>
#include <QSet>
#include <QStringList>
#include <QWidget>

#include <functional>

class BomCard;
class BomPopup;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QThreadPool;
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

// ---- Rename… (PR 17) -------------------------------------------------------------------------

// A text field on a card: a white chip like the spin boxes there, in the theme's colours
class TextField : public QWidget
{
    Q_OBJECT

public:
    explicit TextField(QWidget *parent = nullptr);
    QLineEdit *edit() const { return lineEdit; }
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void applyColors();

    QLineEdit *lineEdit;
};

// A list of "now → new" lines on a card: the old name muted, an arrow, the new one in ink. With
// thumbnails, each line starts with its file's picture (28 square, read off the GUI thread as the
// line shows) and the lines are 40 high, else 30.
class PreviewList : public QListWidget
{
    Q_OBJECT

public:
    enum class State { Changes, Same, Clashes, Pending };

    struct Row
    {
        QString path;
        // Which version of the file its thumbnail shows: another key (the file changed) reads it
        // again; none, no thumbnail yet
        QString thumbnailKey;
        QString oldText;
        QString newText;
        State state = State::Changes;
    };

    // Where a line's parts go
    struct RowLayout
    {
        QRectF thumbnail;
        QRectF oldText;
        QRectF arrow;
        QRectF newText;
        // The tag of a clashing line, at the end
        QRectF tag;
    };

    enum : int { ThumbnailSize = 28, ThumbnailRowHeight = 40, PlainRowHeight = 30 };

    explicit PreviewList(QWidget *parent = nullptr);

    void setRows(const QList<Row> &rows);
    const QList<Row> &rows() const { return listRows; }

    void setThumbnails(bool shown);
    bool hasThumbnails() const { return withThumbnails; }
    int rowHeight() const;

    // The tag after a clashing line's new name ("Same name"), the words in place of a new name
    // that stays the same ("Unchanged")
    void setClashTag(const QString &text);
    QString clashTag() const { return tagText; }
    void setSameText(const QString &text);
    QString sameText() const { return unchangedText; }

    RowLayout rowLayout(const QRect &row, State state) const;

    // The row's thumbnail once read; null before (and asks for it, if the row has a key) or when
    // it can't be read
    QImage thumbnailFor(const Row &row);
    // Whether the row's thumbnail has been asked for
    bool isThumbnailRequested(const Row &row) const { return requested.contains(row.thumbnailKey); }
    // Thumbnails asked for and not yet read
    int thumbnailsPending() const { return int(requested.size() - thumbnails.size()); }

private:
    void thumbnailRead(const QString &key, const QImage &image);

    QList<Row> listRows;
    bool withThumbnails = false;
    QString tagText;
    QString unchangedText;
    QHash<QString, QImage> thumbnails;
    QSet<QString> requested;
};

// The photo scaled to fit inside box (fill: to cover it, cut to it), its orientation applied
QImage thumbnail(const QString &path, const QSize &box, bool fill);

// Threads of their own for what these windows read from files (dates, thumbnails), so a file on a
// cloud drive holds up neither the GUI nor the image loads. Never deleted: quitting doesn't wait
// for a read stuck there.
QThreadPool *workerPool();
// Whether the app is quitting (or gone): a read that ends after that hands nothing back
bool isQuitting();
// Where reads hand back their results, on the GUI thread; made by the first list
QObject *receiver();

} // namespace BomEdit

#endif // BOMEDITCONTROLS_H
