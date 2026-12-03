#include "bomsettingswindow.h"
#include "bomcontrols.h"
#include "bomtheme.h"
#include "defaultapp.h"
#include "qvapplication.h"

#include <QFontMetrics>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QStandardItemModel>
#include <QVBoxLayout>

namespace {

// Photo Order offers the first four sort modes: name, date modified, date created and size
const int offeredSortModes = 4;

// The advanced dialog also sorts by type (4) and at random (5), under these names
QString advancedSortModeName(int sortMode)
{
    switch (sortMode) {
    case 4:
        return QCoreApplication::translate("QVOptionsDialog", "Type");
    case 5:
        return QCoreApplication::translate("QVOptionsDialog", "Random");
    default:
        return QString();
    }
}

} // namespace

BomSettingsWindow::BomSettingsWindow(QWidget *parent) : QDialog(parent)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowFlags(windowFlags() & ~Qt::WindowContextHelpButtonHint);
    // The title bar names the window; there is no title inside it
    setWindowTitle(tr("Settings"));

    const QFont rowFont = BomTheme::font(13, 400, -0.005);

    // Item data are the values of the appearance setting
    appearanceBox = new BomPopup;
    appearanceBox->setObjectName("appearanceBox");
    appearanceBox->setFont(rowFont);
    appearanceBox->addItem(tr("Match System"), 0);
    appearanceBox->addItem(tr("Light"), 1);
    appearanceBox->addItem(tr("Dark"), 2);
    connect(appearanceBox, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        saveChoice(SettingsManager::Setting::Appearance, appearanceBox, index);
    });

    // Item data are the values of the sort mode setting
    sortBox = new BomPopup;
    sortBox->setObjectName("sortBox");
    sortBox->setFont(rowFont);
    sortBox->addItem(tr("Name"), 0);
    sortBox->addItem(tr("Date Modified"), 1);
    sortBox->addItem(tr("Date Created"), 2);
    sortBox->addItem(tr("Size"), 3);
    // Wide enough for the names a stored mode from elsewhere shows as, so it never grows
    sortBox->setReservedTexts({ advancedSortModeName(4), advancedSortModeName(5), tr("Unknown") });
    connect(sortBox, QOverload<int>::of(&QComboBox::activated), this,
            [this](int index) { saveChoice(SettingsManager::Setting::SortMode, sortBox, index); });

    const auto makeSwitch = [this, &rowFont](const QString &text, const char *name,
                                             SettingsManager::Setting setting) {
        auto *checkbox = new BomSwitch(text);
        checkbox->setObjectName(QLatin1String(name));
        checkbox->setFont(rowFont);
        checkbox->setAccessibleName(text);
        connect(checkbox, &QCheckBox::clicked, this, [setting](bool checked) {
            qvApp->getSettingsManager().setSetting(setting, checked);
        });
        return checkbox;
    };
    loopCheckbox = makeSwitch(tr("Go back to the first photo after the last"), "loopCheckbox",
                              SettingsManager::Setting::LoopFoldersEnabled);
    askDeleteCheckbox = makeSwitch(tr("Ask before deleting"), "askDeleteCheckbox",
                                   SettingsManager::Setting::AskDelete);
#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
    updateCheckbox = makeSwitch(tr("Tell me when a new version is out"), "updateCheckbox",
                                SettingsManager::Setting::UpdateNotifications);
#else
    // Without the online version check there is nothing to tell
    updateCheckbox = nullptr;
#endif

    // While Bom doesn't open photos, a card like the empty window's offer: why on the left, muted,
    // and the action as a pill on the right. Pressing it asks the system, which may ask the user
    // per type; the card stays until every type is Bom's, and says how many are left after a run
    // that didn't get them all.
    defaultAppLabel = new QLabel(DefaultAppController::promptText());
    defaultAppLabel->setObjectName("defaultAppLabel");
    defaultAppLabel->setFont(rowFont);
    defaultAppLabel->setProperty("bomMuted", true);
    {
        // As wide as its longest wording, so a run's result never resizes the window
        const QFontMetrics metrics(rowFont);
        int widest = 0;
        for (const QString &text :
             { DefaultAppController::promptText(), DefaultAppController::typesLeftText(1),
               DefaultAppController::typesLeftText(88) })
            widest = qMax(widest, metrics.horizontalAdvance(text));
        defaultAppLabel->setMinimumWidth(widest);
    }
    defaultAppButton = new QPushButton(DefaultAppController::actionText());
    defaultAppButton->setObjectName("defaultAppButton");
    // On the card's well the soft pill wouldn't show (spec §6.1): the white chip
    defaultAppButton->setProperty("bomKind", "chip");
    defaultAppButton->setFont(BomTheme::font(13, 600, -0.005));
    defaultAppButton->setAccessibleName(defaultAppButton->text());
    // Return in this window shouldn't change the default apps
    defaultAppButton->setAutoDefault(false);
    BomControls::applyStyle(defaultAppButton);
    connect(defaultAppButton, &QPushButton::clicked, this,
            [] { DefaultAppController::instance()->makeDefault(); });
    auto *defaultAppRow = new BomRow;
    auto *defaultAppRowLayout = new QHBoxLayout(defaultAppRow);
    // The pill as far from the card's right edge as from its top and bottom
    defaultAppRowLayout->setContentsMargins(BomControls::RowInset, 0,
                                            (BomControls::RowHeight - 28) / 2, 0);
    defaultAppRowLayout->setSpacing(10);
    defaultAppRowLayout->addWidget(defaultAppLabel);
    defaultAppRowLayout->addStretch(1);
    defaultAppRowLayout->addWidget(defaultAppButton);
    auto *defaultAppCard = new BomCard;
    defaultAppCard->setObjectName("defaultAppCard");
    auto *defaultAppCardLayout = new QVBoxLayout(defaultAppCard);
    defaultAppCardLayout->setContentsMargins(0, 0, 0, 0);
    defaultAppCardLayout->addWidget(defaultAppRow);
    defaultAppArea = new QWidget;
    defaultAppArea->setObjectName("defaultAppArea");
    auto *defaultAppLayout = new QVBoxLayout(defaultAppArea);
    defaultAppLayout->setContentsMargins(0, 0, 0, 14);
    defaultAppLayout->setSpacing(0);
    defaultAppLayout->addWidget(defaultAppCard);
    defaultAppArea->hide();

    advancedButton = new BomRowButton;
    advancedButton->setObjectName("advancedButton");
    advancedButton->setText(tr("Advanced Settings…"));
    advancedButton->setFont(rowFont);
    advancedButton->setAccessibleName(advancedButton->text());
    // Return in this window shouldn't open the advanced dialog
    advancedButton->setAutoDefault(false);
    // A window of its own beside this one, as on macOS: with a parent it would be modal to that
    // window on other platforms, and so block this one, which shares the parent
    connect(advancedButton, &QPushButton::clicked, this, [] { qvApp->openOptionsDialog(); });

    captionLabel =
            new QLabel(tr("Changes apply right away. Everything else is in Advanced Settings."));
    captionLabel->setObjectName("captionLabel");
    captionLabel->setFont(BomTheme::font(12, 400));
    captionLabel->setProperty("bomMuted", true);
    captionLabel->setWordWrap(true);
    captionLabel->setContentsMargins(BomControls::RowInset, 0, BomControls::RowInset, 0);

    // A row of the first card: the label on the left, the popup's value at the right, where the
    // popup's chevrons end as far from the edge as a switch does
    const auto makePopupRow = [&rowFont](const QString &text, const char *labelName,
                                         BomPopup *popup, QLabel *&label) {
        auto *row = new BomRow;
        label = new QLabel(text);
        label->setObjectName(QLatin1String(labelName));
        label->setFont(rowFont);
        label->setBuddy(popup);
        popup->setAccessibleName(text);
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(BomControls::RowInset, 0, 5, 0);
        rowLayout->setSpacing(10);
        rowLayout->addWidget(label);
        rowLayout->addStretch(1);
        rowLayout->addWidget(popup);
        return row;
    };
    auto *choices = new BomCard;
    choices->setObjectName("choicesCard");
    auto *choicesLayout = new QVBoxLayout(choices);
    choicesLayout->setContentsMargins(0, 0, 0, 0);
    choicesLayout->setSpacing(1);
    choicesLayout->addWidget(
            makePopupRow(tr("Appearance"), "appearanceLabel", appearanceBox, appearanceLabel));
    choicesLayout->addWidget(makePopupRow(tr("Photo Order"), "sortLabel", sortBox, sortLabel));

    auto *switches = new BomCard;
    switches->setObjectName("switchesCard");
    auto *switchesLayout = new QVBoxLayout(switches);
    switchesLayout->setContentsMargins(0, 0, 0, 0);
    switchesLayout->setSpacing(1);
    for (BomSwitch *checkbox : { loopCheckbox, askDeleteCheckbox, updateCheckbox }) {
        if (checkbox)
            switchesLayout->addWidget(checkbox);
    }

    // Three cards (four while the default app card shows), then the caption under the last
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 20, 20, 16);
    layout->setSpacing(0);
    layout->addWidget(choices);
    layout->addSpacing(14);
    layout->addWidget(switches);
    layout->addSpacing(14);
    layout->addWidget(defaultAppArea);
    layout->addWidget(advancedButton);
    layout->addSpacing(8);
    layout->addWidget(captionLabel);

    // Tab goes top to bottom
    QWidget *previous = appearanceBox;
    for (QWidget *next :
         std::initializer_list<QWidget *>{ sortBox, loopCheckbox, askDeleteCheckbox, updateCheckbox,
                                           defaultAppButton, advancedButton }) {
        if (!next)
            continue;
        setTabOrder(previous, next);
        previous = next;
    }

    // A combo box takes ⌘W / Ctrl+W for type-to-select before this window sees it
    appearanceBox->installEventFilter(this);
    sortBox->installEventFilter(this);

    connect(&qvApp->getSettingsManager(), &SettingsManager::settingsUpdated, this,
            &BomSettingsWindow::syncFromSettings);
    connect(BomTheme::notifier(), &BomThemeNotifier::changed, this, &BomSettingsWindow::applyTheme);

    // The app asks shortly after launch, so there is usually an answer: ask again in the
    // background. Without one yet, wait a moment for it (at most 150 ms, no event loop), so the
    // window lays out once rather than moving Advanced Settings down when the card turns up. Only
    // then does the window follow the answers, so the wait doesn't lay it out half built.
    auto *controller = DefaultAppController::instance();
    const bool known = controller->hasAnswer();
    if (!known)
        controller->waitForAnswer(150);
    connect(controller, &DefaultAppController::changed, this, &BomSettingsWindow::syncDefaultApp);
    if (known)
        controller->check();

    syncFromSettings();
    applyTheme();
    syncDefaultApp();
    fitSize();
}

void BomSettingsWindow::syncDefaultApp()
{
    auto *controller = DefaultAppController::instance();
    const bool offered = controller->offersAction();
    // Why the card is there, or what a run left
    const QString status = controller->statusText();
    defaultAppLabel->setText(status.isEmpty() ? DefaultAppController::promptText() : status);
    defaultAppButton->setEnabled(!controller->isWorking());
    defaultAppButton->setAccessibleDescription(defaultAppLabel->text());
    // Hidden explicitly from the start, so isHidden() says what the window shows
    if (offered == !defaultAppArea->isHidden())
        return;
    defaultAppArea->setVisible(offered);
    fitSize();
}

void BomSettingsWindow::fitSize()
{
    // One size: the approved screen's 500 wide, or wider if a translation needs it, and as high as
    // the wrapped caption needs at that width
    QLayout *windowLayout = layout();
    windowLayout->invalidate();
    windowLayout->activate();
    const int width = qMax(500, windowLayout->minimumSize().width());
    setFixedSize(width, qMax(sizeHint().height(), windowLayout->heightForWidth(width)));
}

bool BomSettingsWindow::event(QEvent *event)
{
    // Keep ⌘W / Ctrl+W for this window rather than the menu bar's Close Window, which looks for a
    // photo window first and may open one
    if (event->type() == QEvent::ShortcutOverride
        && static_cast<QKeyEvent *>(event)->matches(QKeySequence::Close)) {
        event->accept();
        return true;
    }
    return QDialog::event(event);
}

bool BomSettingsWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::KeyPress
        && static_cast<QKeyEvent *>(event)->matches(QKeySequence::Close)) {
        close();
        return true;
    }
    return QDialog::eventFilter(watched, event);
}

void BomSettingsWindow::keyPressEvent(QKeyEvent *event)
{
    // Escape is QDialog's
    if (event->matches(QKeySequence::Close)) {
        close();
        return;
    }
    QDialog::keyPressEvent(event);
}

void BomSettingsWindow::syncFromSettings()
{
    const auto &settingsManager = qvApp->getSettingsManager();

    // Any other value follows the system too
    const int appearance = settingsManager.getInt(SettingsManager::Setting::Appearance);
    appearanceBox->setCurrentIndex(appearance == 1 || appearance == 2 ? appearance : 0);

    // Any other stored sort mode shows as a fifth entry that can't be picked: by its name in the
    // advanced dialog, or as unknown when no sort mode has that value
    const int sortMode = settingsManager.getInt(SettingsManager::Setting::SortMode);
    while (sortBox->count() > offeredSortModes)
        sortBox->removeItem(sortBox->count() - 1);
    if (sortMode >= 0 && sortMode < offeredSortModes) {
        sortBox->setCurrentIndex(sortMode);
    } else {
        const QString advancedName = advancedSortModeName(sortMode);
        sortBox->addItem(advancedName.isEmpty() ? tr("Unknown") : advancedName, sortMode);
        if (auto *model = qobject_cast<QStandardItemModel *>(sortBox->model()))
            model->item(offeredSortModes)->setEnabled(false);
        sortBox->setCurrentIndex(offeredSortModes);
    }

    loopCheckbox->setChecked(settingsManager.getBool(SettingsManager::Setting::LoopFoldersEnabled));
    askDeleteCheckbox->setChecked(settingsManager.getBool(SettingsManager::Setting::AskDelete));
    if (updateCheckbox) {
        updateCheckbox->setChecked(
                settingsManager.getBool(SettingsManager::Setting::UpdateNotifications));
    }
}

void BomSettingsWindow::applyTheme()
{
    BomControls::themeWindow(this);
}

void BomSettingsWindow::saveChoice(SettingsManager::Setting setting, const QComboBox *comboBox,
                                   int index)
{
    // Choosing what is stored already (an advanced sort mode too) leaves it as it is
    auto &settingsManager = qvApp->getSettingsManager();
    const int value = comboBox->itemData(index).toInt();
    if (settingsManager.getInt(setting) != value)
        settingsManager.setSetting(setting, value);
}
