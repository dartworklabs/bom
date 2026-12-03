#ifndef BOMCANTOPENVIEW_H
#define BOMCANTOPENVIEW_H

#include "qvimagecore.h"

#include <QColor>
#include <QPointer>
#include <QWidget>

class BomPillButton;
class QAbstractButton;
class QMimeData;

// What the photo area shows when the file can't be opened (spec §6.11): "Can't Open This Photo",
// one line saying why, and two grey pills, Open in Another App and Show in Finder (in the
// platform's words), centred in the photo area. A file that is gone has Show in Finder alone, and
// one that changed since has Reload File in place of Open in Another App.
//
// This widget paints the words and lets every click, double click and drop through to what is
// underneath, so its blank parts act exactly like the canvas. The pills are ordinary buttons of
// their own in the same parent, just above it; files dropped on them open as on the canvas
// (mimeDataDropped). The view keeps the block centred across the area it is given and a little
// above its middle, clear of the bar below it; where the area is too short it leaves out the
// reason, then the title. Long words wrap; the pills, as the About window's, go one above the other
// when they don't fit side by side and set their words smaller (down to 10pt) where even one alone
// is wider than the area, and past that shorten them with "…" (whole in the tooltip and for screen
// readers), so the block stays inside it. In an area narrower than the smallest pill there are no
// pills, and the title and reason take a line each, shortened. The block fits again when the
// font or the screen's logical DPI changes. The canvas behind it is the parent's to paint.
class BomCantOpenView : public QWidget
{
    Q_OBJECT

public:
    enum class Reason {
        // The file isn't there any more: deleted or moved
        Missing,
        // Not a format Bom reads
        Unsupported,
        // A format Bom reads, but the data is broken or cut short (an empty file too)
        Damaged,
        // The file is there but couldn't be opened or read (no permission, not downloaded, or no
        // telling why)
        Unreadable,
        // The file is not the one the read failed on any more: it changed, or one is there now
        Changed
    };

    // Why a file couldn't be opened: what its read found (how it failed, the reader's error, and
    // the file and its version then), against the file as it is now (gone, or at which version).
    // Only the read's own findings are trusted: the reader's errors it can't place, and anything
    // a later look can't square with them, say only that the file can't be read or has changed.
    static Reason reasonFor(const QVImageCore::ErrorData &error, bool goneNow,
                            const QVImageCore::FileVersion &versionNow);

    // The parent is the area the view centres in, and holds the pills too
    explicit BomCantOpenView(QWidget *parent);
    ~BomCantOpenView() override;

    void setReason(Reason reason);
    Reason reason() const { return currentReason; }

    // Where to centre, in the parent's coordinates (the photo area less what covers its top), and
    // the line the block keeps above (the top of the bar), or the area's bottom if there is none
    void setPlacement(const QRect &area, int clearAbove);

    // The colour the parent paints behind the view when the user picked one, or an invalid colour
    // for the theme's canvas. On the user's colour the words and pills take the light or the dark
    // palette, whichever reads on it.
    void setBackgroundColor(const QColor &color);

    // The words of the Show in Finder and Reload File pills: the window's actions for them,
    // without their mnemonics
    void setRevealText(const QString &text);
    void setReloadText(const QString &text);

    QAbstractButton *openWithButton() const;
    QAbstractButton *reloadButton() const;
    QAbstractButton *revealButton() const;

    QString titleText() const { return title; }
    QString reasonText() const;

    // Where the words are, in this widget's coordinates; empty for a part left out to make room
    QRect titleRect() const { return titleArea; }
    QRect reasonRect() const { return reasonArea; }

    // Sizes and spacing (spec §6.1; the pills as the About window's): the title 17pt and the reason
    // 14pt wrapped at most MaxTextWidth wide, TitleToReason and ReasonToPills apart, grey pills
    // PillHeight high and PillSpacing apart, EdgeMargin from the area's edges, BarGap above the bar
    enum : int {
        MaxTextWidth = 440,
        TitleToReason = 4,
        ReasonToPills = 20,
        PillHeight = 32,
        PillTextPadding = 15,
        PillSpacing = 10,
        EdgeMargin = 16,
        BarGap = 10,
        OpticalLift = 24
    };

    // The pills show and hide with the view
    void setVisible(bool visible) override;

public slots:
    // Wraps the words, places the block and the pills
    void relayout();

signals:
    void openWithRequested();
    void reloadRequested();
    void revealRequested();
    void mimeDataDropped(const QMimeData *mimeData);

protected:
    bool event(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    // Dark words on a light background, or light words on a dark one
    bool usesDarkPalette() const;
    void retranslate();
    void updatePills();
    // The pill before Show in Finder for the reason: Open in Another App, Reload File, or none
    BomPillButton *firstPill() const;
    // Shortens a pill's words with "…" until the pill is no wider than width, at that padding and
    // size; the whole words go in its tooltip (they stay its accessible name)
    void elidePill(BomPillButton *pill, int padding, qreal pointSize, int width);

    // Children of the parent, deleted with the view
    QPointer<BomPillButton> openWithPill;
    QPointer<BomPillButton> reloadPill;
    QPointer<BomPillButton> revealPill;

    // The pills' whole words, which a pill may show shortened
    QString openWithLabel;
    QString reloadLabel;
    QString revealLabel;
    // Whether the area is wide enough for the smallest pill
    bool hasRoomForPills = true;

    Reason currentReason = Reason::Damaged;
    QString title;
    // The title and reason as painted: whole, or on one line shortened with "…" where the area is
    // too narrow for pills
    QString titleShown;
    QString reasonShown;
    QColor backgroundColor;
    QRect area;
    bool hasArea = false;
    int clearAbove = 0;

    QRect titleArea;
    QRect reasonArea;
    // How the words wrap: by word, or anywhere where a word is too long for the line
    int titleFlags = 0;
    int reasonFlags = 0;
    // The width the words wrap at
    int textWidth = 0;
};

#endif // BOMCANTOPENVIEW_H
