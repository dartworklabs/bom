#include "bomdefaultappprompt.h"
#include "bomemptyview.h"
#include "bomtheme.h"
#include "defaultapp.h"

#include <QEvent>
#include <QFontMetricsF>
#include <QPainter>
#include <QTimer>
#include <QtMath>

namespace {

// The pill's words and the link's
constexpr qreal ActionPointSize = 13;
constexpr qreal LinkPointSize = 12.5;
constexpr int ActionPadding = 14;
constexpr int LinkPadding = 10;

} // namespace

BomDefaultAppPrompt::BomDefaultAppPrompt(BomEmptyView *guide, QWidget *parent)
    : QWidget(parent), guide(guide)
{
    // Clicks and drops on the line go to the canvas, as on the guide
    setAttribute(Qt::WA_TransparentForMouseEvents);
    QWidget::setVisible(false);

    QWidget *buttonParent = parent ? parent : this;
    actionPill = new BomPillButton(BomPillButton::Style::Soft, buttonParent);
    actionPill->setObjectName("defaultAppButton");
    actionPill->setPillHeight(ButtonHeight, ActionPadding);
    actionPill->setLabelPointSize(ActionPointSize);
    actionPill->hide();
    connect(actionPill, &QAbstractButton::clicked, this,
            []() { DefaultAppController::instance()->makeDefault(); });

    notNowPill = new BomPillButton(BomPillButton::Style::Text, buttonParent);
    notNowPill->setObjectName("defaultAppNotNowButton");
    notNowPill->setPillHeight(ButtonHeight, LinkPadding);
    notNowPill->setLabelPointSize(LinkPointSize);
    notNowPill->hide();
    connect(notNowPill, &QAbstractButton::clicked, this,
            []() { DefaultAppController::instance()->dismissPrompt(); });

    connect(DefaultAppController::instance(), &DefaultAppController::changed, this,
            &BomDefaultAppPrompt::syncFromController);
    connect(BomTheme::notifier(), &BomThemeNotifier::changed, this,
            QOverload<>::of(&QWidget::update));

    retranslate();
}

BomDefaultAppPrompt::~BomDefaultAppPrompt()
{
    // The buttons belong to the parent, so they would outlive the prompt
    delete actionPill.data();
    delete notNowPill.data();
}

void BomDefaultAppPrompt::setTone(BomPillButton::Tone tone, const QColor &linkColor)
{
    actionPill->setTone(tone);
    notNowPill->setTone(tone);
    notNowPill->setTextColor(linkColor);
    update();
}

void BomDefaultAppPrompt::setVisible(bool visible)
{
    QWidget::setVisible(visible);
    for (BomPillButton *pill : { actionPill.data(), notNowPill.data() }) {
        if (!pill)
            continue;
        pill->setVisible(visible);
        if (!visible)
            pill->setHovered(false);
    }
}

QFont BomDefaultAppPrompt::messageFont() const
{
    // Small text (spec §6.1): 12.5/400, in the guide's quiet colour
    return BomTheme::font(this, 12.5, 400);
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
                QWidget *host = guide ? guide->parentWidget() : nullptr;
                if (!guide || !host || !guide->isVisibleTo(host))
                    return;
                auto *controller = DefaultAppController::instance();
                if (!controller->hasAnswer())
                    controller->check();
            });
        }
    }
    if (!offered) {
        setVisible(false);
        return;
    }

    const QFontMetricsF metrics(messageFont());
    const int textWidth = qCeil(metrics.horizontalAdvance(text));
    const int textHeight = qCeil(metrics.height());
    const QSize actionSize = actionPill->sizeHint();
    const QSize notNowSize = notNowPill->sizeHint();
    const int buttonsWidth = actionSize.width() + ButtonToLink + notNowSize.width();

    // On one line if it fits across, else the line above the buttons
    const int maxWidth = freeArea.width() - 2 * Clearance;
    const int lineWidth = textWidth + MessageToButton + buttonsWidth;
    const bool stacked = lineWidth > maxWidth;
    const int width = stacked ? qMax(textWidth, buttonsWidth) : lineWidth;
    const int height = stacked ? textHeight + StackedGap + ButtonHeight : int(ButtonHeight);

    // A quiet row under the guide, which keeps its place
    const int top = block.bottom() + 1 + BlockToRow;
    if (width > maxWidth || top + height > freeArea.bottom() + 1 - Clearance) {
        setVisible(false);
        return;
    }
    const int left = freeArea.left() + (freeArea.width() - width) / 2;
    setGeometry(left, top, width, height);

    QPoint actionAt;
    if (!stacked) {
        messageArea = QRect(0, (height - textHeight) / 2, textWidth, textHeight);
        actionAt = QPoint(textWidth + MessageToButton, 0);
    } else {
        messageArea = QRect((width - textWidth) / 2, 0, textWidth, textHeight);
        actionAt = QPoint((width - buttonsWidth) / 2, textHeight + StackedGap);
    }
    const QPoint origin = actionPill->parentWidget() == this ? QPoint() : pos();
    actionPill->setGeometry(QRect(origin + actionAt, actionSize));
    notNowPill->setGeometry(
            QRect(origin + actionAt + QPoint(actionSize.width() + ButtonToLink, 0), notNowSize));

    setVisible(true);
    raise();
    actionPill->raise();
    notNowPill->raise();
    update();
}

void BomDefaultAppPrompt::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    QPainter painter(this);
    painter.setRenderHint(QPainter::TextAntialiasing);
    painter.setFont(messageFont());
    painter.setPen(guide ? guide->quietColor() : BomTheme::palette().muted);
    painter.drawText(messageArea, Qt::AlignLeft | Qt::AlignVCenter, text);
}

void BomDefaultAppPrompt::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(event);
}

void BomDefaultAppPrompt::retranslate()
{
    actionPill->setText(DefaultAppController::actionText());
    actionPill->setAccessibleName(actionPill->text());
    notNowPill->setText(DefaultAppController::notNowText());
    notNowPill->setAccessibleName(notNowPill->text());
    syncFromController();
}

void BomDefaultAppPrompt::syncFromController()
{
    const auto *controller = DefaultAppController::instance();
    const QString status = controller->statusText();
    text = status.isEmpty() ? DefaultAppController::promptText() : status;
    // The line is painted, so tell screen readers here
    setAccessibleName(text);
    actionPill->setAccessibleDescription(text);
    actionPill->setEnabled(!controller->isWorking());
    update();
    emit relayoutRequested();
}
