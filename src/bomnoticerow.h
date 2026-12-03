#ifndef BOMNOTICEROW_H
#define BOMNOTICEROW_H

#include "bompillbutton.h"

#include <QPointer>
#include <QWidget>

class BomEmptyView;

// The quiet row under the empty window's guide (spec §6.9, the owner's candidate A, and §6.14): a
// muted line, a grey pill that acts and a "Not Now" link, on one line where it fits, else the line
// above the buttons. One notice at a time takes it: the offer to open photos with Bom
// (BomDefaultAppPrompt), else word of a newer version (BomUpdateNotice).
//
// Like the guide, it only paints, and lets every click and drop through to the canvas; its two
// buttons are widgets of their own in the same parent, which the guide treats like its pills.
class BomNoticeRow : public QWidget
{
    Q_OBJECT

public:
    // The parent is the guide's, which holds the buttons too
    BomNoticeRow(BomEmptyView *guide, QWidget *parent);
    ~BomNoticeRow() override;

    BomPillButton *actionButton() const { return actionPill; }
    BomPillButton *notNowButton() const { return notNowPill; }

    // What the line says
    QString message() const { return text; }

    // Where the line is drawn, in this widget's coordinates
    QRect messageRect() const { return messageArea; }

    // The buttons' palette, as the guide's pills', and the link's colour on a background of the
    // user's own (invalid: the palette's)
    void setTone(BomPillButton::Tone tone, const QColor &linkColor);

    // The buttons show and hide with the row
    void setVisible(bool visible) override;

    // Sizes and spacing: the buttons' height, the gaps on the line, the row's distance under the
    // guide, the gap between the stacked line and the buttons, and the room kept from the
    // window's edges
    enum : int {
        ButtonHeight = 28,
        MessageToButton = 12,
        ButtonToLink = 2,
        BlockToRow = 28,
        StackedGap = 8,
        Clearance = 16
    };

signals:
    // Whether it shows may have changed: the guide places it again
    void relayoutRequested();

protected:
    // Places the row in the parent, under the guide's block (in the parent's coordinates) within
    // the free area, and shows it if it is offered and fits; else hides it
    void placeRow(bool offered, const QRect &freeArea, const QRect &block);

    // The line's words, painted and told to screen readers
    void setMessage(const QString &message);

    BomEmptyView *emptyView() const;

    void paintEvent(QPaintEvent *event) override;

private:
    QFont messageFont() const;

    QPointer<BomEmptyView> guide;
    QPointer<BomPillButton> actionPill;
    QPointer<BomPillButton> notNowPill;
    QString text;
    QRect messageArea;
};

#endif // BOMNOTICEROW_H
