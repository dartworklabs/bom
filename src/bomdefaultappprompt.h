#ifndef BOMDEFAULTAPPPROMPT_H
#define BOMDEFAULTAPPPROMPT_H

#include "bomnoticerow.h"

// The empty window's offer to open photos with Bom (spec §6.9, the owner's candidate A): the quiet
// row under the guide (BomNoticeRow) with a muted line saying photos open in another app, an "Open
// Photos with Bom" pill and a "Not Now" link, shown while Bom isn't the default viewer of every
// photo type and until the user says Not Now. While it stands, the row is its alone.
class BomDefaultAppPrompt : public BomNoticeRow
{
    Q_OBJECT

public:
    // The parent is the guide's, which holds the buttons too
    BomDefaultAppPrompt(BomEmptyView *guide, QWidget *parent);

    // Places the prompt in the parent, under the guide's block (in the parent's coordinates)
    // within the free area, and shows it if the guide shows, the app offers it and it fits. The
    // first time, the system is asked a moment later, so a window opened with a photo never asks
    // at all.
    void place(bool guideShown, const QRect &freeArea, const QRect &block);

    // Whether the row under the guide is the offer's: it stands, or it isn't known yet whether it
    // does (no other notice takes the row only to give it back)
    bool holdsRow() const;

protected:
    void changeEvent(QEvent *event) override;

private:
    void retranslate();
    void syncFromController();

    // A first check is due after this turn of the event loop
    bool checkPending = false;
};

#endif // BOMDEFAULTAPPPROMPT_H
