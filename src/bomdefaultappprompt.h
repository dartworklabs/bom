#ifndef BOMDEFAULTAPPPROMPT_H
#define BOMDEFAULTAPPPROMPT_H

#include "bompillbutton.h"

#include <QPointer>
#include <QWidget>

class BomEmptyView;

// The empty window's offer to open photos with Bom (spec §6.9): a line saying photos open in
// another app, an "Open Photos with Bom" pill and a "Not Now" link, shown while Bom isn't the
// default viewer of every photo type and until the user says Not Now. Two looks for the owner to
// choose from: a quiet row under the guide (A) or a small card at the bottom of the window (B).
//
// Like the guide, it only paints, and lets every click and drop through to the canvas; its two
// buttons are widgets of their own in the same parent, which the guide treats like its pills.
class BomDefaultAppPrompt : public QWidget
{
    Q_OBJECT

public:
    enum class Candidate { Row, Card };

    // A, unless a build for manual testing (QV_TEST_IDENTITY) runs with BOM_DEFAULT_APP_POC=B,
    // so both can be captured in the real app
    static Candidate candidateFromEnvironment();
    static Candidate candidateFrom(bool testBuild, const QByteArray &value);

    // The parent is the guide's, which holds the buttons too
    BomDefaultAppPrompt(BomEmptyView *guide, QWidget *parent);
    ~BomDefaultAppPrompt() override;

    void setCandidate(Candidate candidate);
    Candidate candidate() const { return look; }

    // Places the prompt in the parent, below the guide's block (in the parent's coordinates)
    // within the free area, and shows it if the guide shows, the app offers it and it fits.
    // The first time, the system is asked a moment later, so a window opened with a photo never
    // asks at all.
    void place(bool guideShown, const QRect &freeArea, const QRect &block);

    BomPillButton *actionButton() const { return actionPill; }
    BomPillButton *notNowButton() const { return notNowPill; }

    // What the line says: why to switch, or what a run left
    QString message() const { return text; }

    // Where the line is drawn, in this widget's coordinates
    QRect messageRect() const { return messageArea; }

    // The pills' palette, as the guide's
    void setTone(BomPillButton::Tone tone);

    // The buttons show and hide with the prompt
    void setVisible(bool visible) override;

    // Sizes and spacing: the buttons' height, the gaps on a line, the row's distance under the
    // guide, the card's height, padding and distance from the bottom, and the room the prompt keeps
    // from the guide and the window's edges
    enum : int {
        ButtonHeight = 28,
        MessageToButton = 12,
        ButtonToLink = 2,
        BlockToRow = 28,
        CardHeight = 48,
        CardLeftPadding = 18,
        CardRightPadding = 8,
        CardRadius = 14,
        CardBottomMargin = 20,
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
    Candidate look = Candidate::Row;
    QString text;
    QRect messageArea;
    // Waiting to ask the system for the first time
    bool askPending = false;
};

#endif // BOMDEFAULTAPPPROMPT_H
