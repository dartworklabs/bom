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
// The card's stacked lines start this far from its top, and end this far from its bottom
constexpr int CardStackedTop = 12;
constexpr int CardStackedBottom = 10;

} // namespace

BomDefaultAppPrompt::Candidate BomDefaultAppPrompt::candidateFrom(bool testBuild,
                                                                  const QByteArray &value)
{
    if (testBuild && value.trimmed().toUpper() == "B")
        return Candidate::Card;
    return Candidate::Row;
}

BomDefaultAppPrompt::Candidate BomDefaultAppPrompt::candidateFromEnvironment()
{
#ifdef QV_TEST_IDENTITY
    return candidateFrom(true, qgetenv("BOM_DEFAULT_APP_POC"));
#else
    return candidateFrom(false, QByteArray());
#endif
}

BomDefaultAppPrompt::BomDefaultAppPrompt(BomEmptyView *guide, QWidget *parent)
    : QWidget(parent), guide(guide)
{
    // Clicks and drops on the line or the card's blank parts go to the canvas, as on the guide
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

    setCandidate(candidateFromEnvironment());
    retranslate();
}

BomDefaultAppPrompt::~BomDefaultAppPrompt()
{
    // The buttons belong to the parent, so they would outlive the prompt
    delete actionPill.data();
    delete notNowPill.data();
}

void BomDefaultAppPrompt::setCandidate(Candidate candidate)
{
    look = candidate;
    // On the card's well the grey pill wouldn't show: the white chip instead
    actionPill->setPillStyle(look == Candidate::Card ? BomPillButton::Style::Chip
                                                     : BomPillButton::Style::Soft);
    update();
    emit relayoutRequested();
}

void BomDefaultAppPrompt::setTone(BomPillButton::Tone tone)
{
    actionPill->setTone(tone);
    notNowPill->setTone(tone);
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
    // The row is small text (12.5/400, muted); the card's line reads on the card (13/500, ink)
    return look == Candidate::Card ? BomTheme::font(this, 13, 500, -0.005)
                                   : BomTheme::font(this, 12.5, 400);
}

void BomDefaultAppPrompt::place(bool guideShown, const QRect &freeArea, const QRect &block)
{
    auto *controller = DefaultAppController::instance();
    bool offered = false;
    if (guideShown && !controller->isPromptDismissed()) {
        if (controller->hasAnswer()) {
            offered = controller->offersPrompt();
        } else if (!askPending) {
            // Ask after this turn of the event loop: a window opened with a photo has hidden its
            // guide by then, and an empty one is on screen first
            askPending = true;
            QTimer::singleShot(0, this, [this]() {
                askPending = false;
                QWidget *host = guide ? guide->parentWidget() : nullptr;
                if (!guide || !host || !guide->isVisibleTo(host))
                    return;
                DefaultAppController::instance()->typesToChange();
                emit relayoutRequested();
            });
        }
    }
    if (!offered) {
        setVisible(false);
        return;
    }

    const bool card = look == Candidate::Card;
    const QFontMetricsF metrics(messageFont());
    const int textWidth = qCeil(metrics.horizontalAdvance(text));
    const int textHeight = qCeil(metrics.height());
    const QSize actionSize = actionPill->sizeHint();
    const QSize notNowSize = notNowPill->sizeHint();
    const int buttonsWidth = actionSize.width() + ButtonToLink + notNowSize.width();

    // On one line if it fits across, else the line above the buttons
    const int maxWidth = freeArea.width() - 2 * Clearance;
    const int lineWidth = textWidth + MessageToButton + buttonsWidth;
    const int leftPadding = card ? CardLeftPadding : 0;
    const int rightPadding = card ? CardRightPadding : 0;
    bool stacked = lineWidth + leftPadding + rightPadding > maxWidth;
    // A stacked card is padded the same on both sides
    const int sidePadding = card ? CardLeftPadding : 0;
    const int width = stacked ? qMax(textWidth, buttonsWidth) + 2 * sidePadding
                              : lineWidth + leftPadding + rightPadding;
    const int stackedHeight = textHeight + StackedGap + ButtonHeight;
    const int height = !stacked ? (card ? int(CardHeight) : int(ButtonHeight))
            : card              ? CardStackedTop + stackedHeight + CardStackedBottom
                                : stackedHeight;

    // The row hangs under the guide; the card sits at the bottom, clear of the guide
    const int top = card ? freeArea.bottom() + 1 - CardBottomMargin - height
                         : block.bottom() + 1 + BlockToRow;
    const bool fits = width <= maxWidth
            && (card ? top >= block.bottom() + 1 + Clearance
                     : top + height <= freeArea.bottom() + 1 - Clearance);
    if (!fits) {
        setVisible(false);
        return;
    }
    const int left = freeArea.left() + (freeArea.width() - width) / 2;
    setGeometry(left, top, width, height);

    QPoint actionAt;
    if (!stacked) {
        messageArea = QRect(leftPadding, (height - textHeight) / 2, textWidth, textHeight);
        const int buttonTop = (height - ButtonHeight) / 2;
        actionAt = QPoint(leftPadding + textWidth + MessageToButton, buttonTop);
    } else {
        const int innerTop = card ? CardStackedTop : 0;
        messageArea = QRect((width - textWidth) / 2, innerTop, textWidth, textHeight);
        actionAt = QPoint((width - buttonsWidth) / 2, innerTop + textHeight + StackedGap);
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
    const bool dark = guide ? guide->usesDarkPalette() : BomTheme::isDark();
    const BomTheme::Palette colors = BomTheme::paletteFor(dark);

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);

    QColor textColor = guide ? guide->quietColor() : colors.muted;
    if (look == Candidate::Card) {
        // A flat card on the canvas, like the settings windows' (spec §6.1 well, well-edge)
        const QRectF card = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        painter.setPen(QPen(colors.wellEdge, 1));
        painter.setBrush(colors.well);
        painter.drawRoundedRect(card, CardRadius, CardRadius);
        textColor = colors.ink;
    }
    painter.setFont(messageFont());
    painter.setPen(textColor);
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
