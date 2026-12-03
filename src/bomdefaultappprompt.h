#ifndef BOMDEFAULTAPPPROMPT_H
#define BOMDEFAULTAPPPROMPT_H

#include "bompillbutton.h"

#include <QPointer>
#include <QWidget>

class BomEmptyView;

// The empty window's offer to open photos with Bom (spec §6.9, the owner's candidate A): a quiet
// row under the guide, a muted line saying photos open in another app, an "Open Photos with Bom"
// pill and a "Not Now" link, shown while Bom isn't the default viewer of every photo type and
// until the user says Not Now.
//
// Like the guide, it only paints, and lets every click and drop through to the canvas; its two
// buttons are widgets of their own in the same parent, which the guide treats like its pills.
class BomDefaultAppPrompt : public QWidget
{
    Q_OBJECT

public:
    // The parent is the guide's, which holds the buttons too
    BomDefaultAppPrompt(BomEmptyView *guide, QWidget *parent);
    ~BomDefaultAppPrompt() override;

    // Places the prompt in the parent, under the guide's block (in the parent's coordinates)
    // within the free area, and shows it if the guide shows, the app offers it and it fits. The
    // first time, the system is asked a moment later, so a window opened with a photo never asks
    // at all.
    void place(bool guideShown, const QRect &freeArea, const QRect &block);

    BomPillButton *actionButton() const { return actionPill; }
    BomPillButton *notNowButton() const { return notNowPill; }

    // What the line says: why to switch, or what a run left
    QString message() const { return text; }

    // Where the line is drawn, in this widget's coordinates
    QRect messageRect() const { return messageArea; }

    // The buttons' palette, as the guide's pills', and the link's colour on a background of the
    // user's own (invalid: the palette's)
    void setTone(BomPillButton::Tone tone, const QColor &linkColor);

    // The buttons show and hide with the prompt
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
    void paintEvent(QPaintEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    void retranslate();
    void syncFromController();
    QFont messageFont() const;

    QPointer<BomEmptyView> guide;
    QPointer<BomPillButton> actionPill;
    QPointer<BomPillButton> notNowPill;
    QString text;
    QRect messageArea;
    // A first check is due after this turn of the event loop
    bool checkPending = false;
};

#endif // BOMDEFAULTAPPPROMPT_H
