#include "bomsettingswindow.h"
#include "bomtheme.h"
#include "qvapplication.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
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
    setWindowTitle(tr("Settings"));

    titleLabel = new QLabel(tr("Settings"));
    titleLabel->setObjectName("titleLabel");
    titleLabel->setFont(BomTheme::font(22, 600, -0.024));

    subtitleLabel =
            new QLabel(tr("Changes apply right away. Everything else is in Advanced Settings."));
    subtitleLabel->setObjectName("subtitleLabel");
    subtitleLabel->setFont(BomTheme::font(12.5, 400));

    // Item data are the values of the appearance setting
    appearanceBox = new QComboBox;
    appearanceBox->setObjectName("appearanceBox");
    appearanceBox->addItem(tr("Match System"), 0);
    appearanceBox->addItem(tr("Light"), 1);
    appearanceBox->addItem(tr("Dark"), 2);
    connect(appearanceBox, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        saveChoice(SettingsManager::Setting::Appearance, appearanceBox, index);
    });

    // Item data are the values of the sort mode setting
    sortBox = new QComboBox;
    sortBox->setObjectName("sortBox");
    sortBox->addItem(tr("Name"), 0);
    sortBox->addItem(tr("Date Modified"), 1);
    sortBox->addItem(tr("Date Created"), 2);
    sortBox->addItem(tr("Size"), 3);
    connect(sortBox, QOverload<int>::of(&QComboBox::activated), this,
            [this](int index) { saveChoice(SettingsManager::Setting::SortMode, sortBox, index); });

    const QFont checkboxFont = BomTheme::font(13.5, 400, -0.01);
    const auto makeCheckbox = [this, &checkboxFont](const QString &text, const char *name,
                                                    SettingsManager::Setting setting) {
        auto *checkbox = new QCheckBox(text);
        checkbox->setObjectName(QLatin1String(name));
        checkbox->setFont(checkboxFont);
        checkbox->setAccessibleName(text);
        connect(checkbox, &QCheckBox::clicked, this, [setting](bool checked) {
            qvApp->getSettingsManager().setSetting(setting, checked);
        });
        return checkbox;
    };
    loopCheckbox = makeCheckbox(tr("Go back to the first photo after the last"), "loopCheckbox",
                                SettingsManager::Setting::LoopFoldersEnabled);
    askDeleteCheckbox = makeCheckbox(tr("Ask before deleting"), "askDeleteCheckbox",
                                     SettingsManager::Setting::AskDelete);
#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
    updateCheckbox = makeCheckbox(tr("Tell me when a new version is out"), "updateCheckbox",
                                  SettingsManager::Setting::UpdateNotifications);
#else
    // Without the online version check there is nothing to tell
    updateCheckbox = nullptr;
#endif

    advancedButton = new QPushButton(tr("Advanced Settings…"));
    advancedButton->setObjectName("advancedButton");
    advancedButton->setAccessibleName(advancedButton->text());
    // Return in this window shouldn't open the advanced dialog
    advancedButton->setAutoDefault(false);
    // A window of its own beside this one, as on macOS: with a parent it would be modal to that
    // window on other platforms, and so block this one, which shares the parent
    connect(advancedButton, &QPushButton::clicked, this, [] { qvApp->openOptionsDialog(); });

    // A left-aligned table of labels and controls, spaced as on the approved screen
    auto *form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    form->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
    form->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);
    form->setRowWrapPolicy(QFormLayout::DontWrapRows);
    form->setHorizontalSpacing(28);
    form->setVerticalSpacing(14);
    const QFont labelFont = BomTheme::font(13.5, 500, -0.01);
    const auto addLabelledRow = [form, &labelFont](const QString &text, QComboBox *comboBox) {
        auto *label = new QLabel(text);
        label->setFont(labelFont);
        label->setBuddy(comboBox);
        comboBox->setAccessibleName(text);
        form->addRow(label, comboBox);
    };
    addLabelledRow(tr("Appearance"), appearanceBox);
    addLabelledRow(tr("Photo Order"), sortBox);
    for (QCheckBox *checkbox : { loopCheckbox, askDeleteCheckbox, updateCheckbox }) {
        if (checkbox)
            form->setWidget(form->rowCount(), QFormLayout::FieldRole, checkbox);
    }

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(28, 24, 28, 24);
    layout->setSpacing(0);
    layout->addWidget(titleLabel);
    layout->addSpacing(6);
    layout->addWidget(subtitleLabel);
    layout->addSpacing(22);
    layout->addLayout(form);
    layout->addSpacing(26);
    layout->addWidget(advancedButton, 0, Qt::AlignLeft);

    // Tab goes top to bottom
    QWidget *previous = appearanceBox;
    for (QWidget *next : std::initializer_list<QWidget *>{ sortBox, loopCheckbox, askDeleteCheckbox,
                                                           updateCheckbox, advancedButton }) {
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

    syncFromSettings();
    applyTheme();

    // One size: the approved screen's 500 wide, or wider if a translation needs it
    const QSize hint = sizeHint();
    setFixedSize(qMax(500, hint.width()), hint.height());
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

    // A sort mode chosen in the advanced dialog shows under its name there, but isn't offered
    // here; anything else shows as no choice, as in the advanced dialog
    const int sortMode = settingsManager.getInt(SettingsManager::Setting::SortMode);
    while (sortBox->count() > offeredSortModes)
        sortBox->removeItem(sortBox->count() - 1);
    const QString advancedName = advancedSortModeName(sortMode);
    if (sortMode >= 0 && sortMode < offeredSortModes) {
        sortBox->setCurrentIndex(sortMode);
    } else if (!advancedName.isEmpty()) {
        sortBox->addItem(advancedName, sortMode);
        if (auto *model = qobject_cast<QStandardItemModel *>(sortBox->model()))
            model->item(offeredSortModes)->setEnabled(false);
        sortBox->setCurrentIndex(offeredSortModes);
    } else {
        sortBox->setCurrentIndex(-1);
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
    const BomTheme::Palette colors = BomTheme::palette();

    QPalette palette = QApplication::palette();
    const auto setRole = [&palette](QPalette::ColorRole role, const QColor &color,
                                    const QColor &disabledColor) {
        palette.setColor(QPalette::Active, role, color);
        palette.setColor(QPalette::Inactive, role, color);
        palette.setColor(QPalette::Disabled, role, disabledColor);
    };
    // Where the style paints with the palette (not native macOS controls), check boxes and
    // combo boxes get the grey of Bom's soft pills
    setRole(QPalette::Window, colors.canvas, colors.canvas);
    setRole(QPalette::Base, colors.soft, colors.soft);
    setRole(QPalette::Button, colors.soft, colors.soft);
    setRole(QPalette::WindowText, colors.ink, colors.faint);
    setRole(QPalette::Text, colors.ink, colors.faint);
    setRole(QPalette::ButtonText, colors.ink, colors.faint);
    setPalette(palette);

    QPalette subtitlePalette = palette;
    subtitlePalette.setColor(QPalette::WindowText, colors.muted);
    subtitleLabel->setPalette(subtitlePalette);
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
