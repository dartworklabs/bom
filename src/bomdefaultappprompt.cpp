#include "bomdefaultappprompt.h"
#include "bomemptyview.h"
#include "defaultapp.h"

#include <QEvent>
#include <QTimer>

BomDefaultAppPrompt::BomDefaultAppPrompt(BomEmptyView *guide, QWidget *parent)
    : BomNoticeRow(guide, parent)
{
    actionButton()->setObjectName("defaultAppButton");
    connect(actionButton(), &QAbstractButton::clicked, this,
            []() { DefaultAppController::instance()->makeDefault(); });

    notNowButton()->setObjectName("defaultAppNotNowButton");
    connect(notNowButton(), &QAbstractButton::clicked, this,
            []() { DefaultAppController::instance()->dismissPrompt(); });

    connect(DefaultAppController::instance(), &DefaultAppController::changed, this,
            &BomDefaultAppPrompt::syncFromController);

    retranslate();
}

bool BomDefaultAppPrompt::holdsRow() const
{
    const auto *controller = DefaultAppController::instance();
    if (controller->isPromptDismissed())
        return false;
    return !controller->hasAnswer() || controller->offersPrompt();
}

void BomDefaultAppPrompt::place(bool guideShown, const QRect &freeArea, const QRect &block)
{
    auto *controller = DefaultAppController::instance();
    bool offered = false;
    if (guideShown && !controller->isPromptDismissed()) {
        if (controller->hasAnswer()) {
            offered = controller->offersPrompt();
        } else if (!checkPending && !controller->isChecking()) {
            // Check after this turn of the event loop: a window opened with a photo has hidden its
            // guide by then, and an empty one is on screen first. The answer comes back through
            // changed(), from a worker thread's lookups.
            checkPending = true;
            QTimer::singleShot(0, this, [this]() {
                checkPending = false;
                BomEmptyView *guide = emptyView();
                QWidget *host = guide ? guide->parentWidget() : nullptr;
                if (!guide || !host || !guide->isVisibleTo(host))
                    return;
                auto *controller = DefaultAppController::instance();
                if (!controller->hasAnswer())
                    controller->check();
            });
        }
    }
    placeRow(offered, freeArea, block);
}

void BomDefaultAppPrompt::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::LanguageChange)
        retranslate();
    BomNoticeRow::changeEvent(event);
}

void BomDefaultAppPrompt::retranslate()
{
    actionButton()->setText(DefaultAppController::actionText());
    actionButton()->setAccessibleName(actionButton()->text());
    notNowButton()->setText(DefaultAppController::notNowText());
    notNowButton()->setAccessibleName(notNowButton()->text());
    syncFromController();
}

void BomDefaultAppPrompt::syncFromController()
{
    const auto *controller = DefaultAppController::instance();
    const QString status = controller->statusText();
    setMessage(status.isEmpty() ? DefaultAppController::promptText() : status);
    actionButton()->setEnabled(!controller->isWorking());
    emit relayoutRequested();
}
