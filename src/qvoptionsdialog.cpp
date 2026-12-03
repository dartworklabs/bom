#include "qvoptionsdialog.h"
#include "ui_qvoptionsdialog.h"
#include "bomcontrols.h"
#include "bomtheme.h"
#include "qvapplication.h"
#include <QColorDialog>
#include <QHeaderView>
#include <QKeyEvent>
#include <QScrollBar>
#include <QStandardItemModel>
#include <QMessageBox>
#include <QSettings>
#include <QKeySequence>
#include <QTimer>

#include <QDebug>

namespace {

// The window's size on the approved screen (spec §6.6, candidate A)
const QSize defaultSize(780, 640);

// The shortcuts page's key caps column grows from the first to the second for long shortcuts; the
// names keep at least the third
constexpr int minimumKeysColumn = 230;
constexpr int maximumKeysColumn = 360;
constexpr int minimumNamesColumn = 160;

// The value an item of a combo box stands for: its data where it has some (an item one Qt leaves
// out shifts the rest, and an unknown stored value has an item of its own), else its index
int comboValue(const QComboBox *comboBox, int index)
{
    const QVariant data = comboBox->itemData(index);
    return data.isValid() ? data.toInt() : index;
}

// The items a combo box offers, before any added for an unknown stored value
int offeredCount(QComboBox *comboBox)
{
    if (!comboBox->property("bomOffered").isValid())
        comboBox->setProperty("bomOffered", comboBox->count());
    return comboBox->property("bomOffered").toInt();
}

// What a stored value that isn't one of the choices shows as (as in the Settings window)
QString unknownChoice()
{
    return QCoreApplication::translate("BomSettingsWindow", "Unknown");
}

// Shows the stored value. One that isn't a choice gets an item of its own after the choices, which
// can't be picked, so the value stays as it is until one of them is (and then the item goes, see
// BomPopup).
void showComboValue(QComboBox *comboBox, const QVariant &value, bool byData)
{
    const int offered = offeredCount(comboBox);
    while (comboBox->count() > offered)
        comboBox->removeItem(comboBox->count() - 1);
    int index = -1;
    for (int i = 0; i < offered && index < 0; ++i) {
        if (byData ? comboBox->itemData(i) == value : comboValue(comboBox, i) == value.toInt())
            index = i;
    }
    if (index >= 0) {
        comboBox->setCurrentIndex(index);
        return;
    }
    comboBox->addItem(unknownChoice(), value);
    if (auto *model = qobject_cast<QStandardItemModel *>(comboBox->model()))
        model->item(offered)->setEnabled(false);
    comboBox->setCurrentIndex(offered);
}

// A shortcut's key sequences as its key caps show them
QStringList keyCapsOf(const QStringList &shortcuts)
{
    QStringList caps;
    for (const QString &shortcut : shortcuts) {
        if (!shortcut.isEmpty())
            caps << QKeySequence::fromString(shortcut).toString(QKeySequence::NativeText);
    }
    return caps;
}

} // namespace

QVOptionsDialog::QVOptionsDialog(QWidget *parent) : QDialog(parent), ui(new Ui::QVOptionsDialog)
{
    ui->setupUi(this);

    // Set platform-specific modifier text for Ctrl drag checkbox
    QString ctrlString = QKeySequence(Qt::ControlModifier).toString().remove('+');
    ui->ctrlDragCheckbox->setText(ui->ctrlDragCheckbox->text().arg(ctrlString));
    ui->ctrlDragCheckbox->setToolTip(ui->ctrlDragCheckbox->toolTip().arg(ctrlString));

    languageRestartMessageShown = false;

    setAttribute(Qt::WA_DeleteOnClose);
    setWindowFlags(windowFlags() & (~Qt::WindowContextHelpButtonHint | Qt::CustomizeWindowHint));

    resize(defaultSize);

    setUpLook();

    connect(ui->categoryList, &QListWidget::currentRowChanged, this,
            [this](int currentRow) { ui->stackedWidget->setCurrentIndex(currentRow); });
    connect(ui->buttonBox, &QDialogButtonBox::clicked, this, &QVOptionsDialog::buttonBoxClicked);
    connect(ui->shortcutsTable, &QTableWidget::cellDoubleClicked, this,
            &QVOptionsDialog::shortcutCellDoubleClicked);
    connect(ui->bgColorCheckbox, &QCheckBox::stateChanged, this,
            &QVOptionsDialog::bgColorCheckboxStateChanged);
    connect(ui->scalingCheckbox, &QCheckBox::stateChanged, this,
            &QVOptionsDialog::scalingCheckboxStateChanged);

    QSettings settings;

    populateCategories(settings.value("optionstab", 1).toInt());
    populateLanguages();

    // On macOS, the dialog should not be dependent on any window
#ifndef Q_OS_MACOS
    setWindowModality(Qt::WindowModal);
#else
    // Load window geometry, at least as large as the approved screen (an older version saved a
    // smaller window)
    restoreGeometry(settings.value("optionsgeometry").toByteArray());
    if (width() < defaultSize.width() || height() < defaultSize.height())
        resize(size().expandedTo(defaultSize));
#endif

    // Scrolling behavior's items stand for stored values 0 (zoom), 1 (auto) and 2 (scroll), so
    // that leaving out auto below doesn't make scroll store 1
    for (int i = 0; i < ui->scrollZoomsComboBox->count(); ++i)
        ui->scrollZoomsComboBox->setItemData(i, i);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    // Hide scroll zoom auto-detect option if unsupported
    ui->scrollZoomsComboBox->removeItem(1);
#endif

#ifdef QV_DISABLE_ONLINE_VERSION_CHECK
    ui->updateCheckbox->hide();
#endif // QV_DISABLE_ONLINE_VERSION_CHECK

// Platform specific settings
#ifdef Q_OS_MACOS
    ui->menubarCheckbox->hide();
#else
    ui->hideTitlebarCheckbox->hide();
    ui->quitOnLastWindowCheckbox->hide();
#endif

// Hide language selection below 5.12, as 5.12 does not support embedding the translations :(
#if (QT_VERSION < QT_VERSION_CHECK(5, 12, 0))
    ui->languageCard->hide();
#endif

// Hide color space conversion below 5.14, which is when color space support was introduced
#if (QT_VERSION < QT_VERSION_CHECK(5, 14, 0))
    ui->colorCard->hide();
#endif

    syncSettings(false, true);
    connect(ui->windowResizeComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &QVOptionsDialog::windowResizeComboBoxCurrentIndexChanged);
    connect(ui->langComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &QVOptionsDialog::languageComboBoxCurrentIndexChanged);
    connect(ui->scrollZoomsComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &QVOptionsDialog::scrollZoomsComboBoxCurrentIndexChanged);
    syncShortcuts();
    updateButtonBox();

    // The Settings window saves as soon as something changes; show it here too
    connect(&qvApp->getSettingsManager(), &SettingsManager::settingsUpdated, this,
            &QVOptionsDialog::settingsUpdated);
    // and shortcuts saved elsewhere
    connect(&qvApp->getShortcutManager(), &ShortcutManager::shortcutsUpdated, this,
            &QVOptionsDialog::shortcutsUpdated);

    fitMinimumSize();

    connect(BomTheme::notifier(), &BomThemeNotifier::changed, this, &QVOptionsDialog::applyTheme);
    applyTheme();
}

QVOptionsDialog::~QVOptionsDialog()
{
    delete ui;
}

void QVOptionsDialog::setUpLook()
{
    // Rows read at 13 pt; page titles and section headings are larger and smaller
    ui->stackedWidget->setFont(BomTheme::font(13, 400, -0.005));
    const QFont titleFont = BomTheme::font(17, 600, -0.02);
    ui->windowPageTitle->setText(tr("Window"));
    ui->imagePageTitle->setText(tr("Image"));
    ui->miscPageTitle->setText(tr("Miscellaneous"));
    ui->shortcutsPageTitle->setText(tr("Shortcuts"));
    for (QLabel *title :
         { ui->windowPageTitle, ui->imagePageTitle, ui->miscPageTitle, ui->shortcutsPageTitle })
        title->setFont(titleFont);
    for (QLabel *heading : { ui->titlebarHeading, ui->scalingHeading })
        heading->setFont(BomTheme::font(12, 600));

    // The background colour's row: its label names the switch, and a click on the row flips it
    ui->bgColorCheckbox->setAccessibleName(ui->bgColorLabel->text());
    ui->bgColorRow->setClickTarget(ui->bgColorCheckbox);
    // The swatch is a tab stop too; Space or Return opens the colour picker
    ui->bgColorButton->setAccessibleName(ui->bgColorLabel->text());
    ui->bgColorButton->setProperty("bomKind", QStringLiteral("swatch"));
    ui->bgColorButton->setFont(BomTheme::font(12, 500));
    BomControls::applyStyle(ui->bgColorButton);

    // Number fields are white chips on their cards
    for (QAbstractSpinBox *spinBox : std::initializer_list<QAbstractSpinBox *>{
                 ui->minWindowResizeSpinBox, ui->maxWindowResizeSpinBox, ui->scaleFactorSpinBox,
                 ui->slideshowTimerSpinBox }) {
        BomControls::applyStyle(spinBox);
        spinBox->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    }

    // Popups keep room for a stored value that isn't one of their choices
    const auto popups = findChildren<BomPopup *>();
    for (BomPopup *popup : popups)
        popup->setReservedTexts({ unknownChoice() });

    for (QAbstractScrollArea *area : std::initializer_list<QAbstractScrollArea *>{
                 ui->windowScrollArea, ui->imageScrollArea, ui->miscScrollArea, ui->shortcutsTable,
                 ui->categoryList })
        BomControls::applyStyle(area);

    // Shortcuts are rows on a card, each sequence a key cap
    auto *table = ui->shortcutsTable;
    table->setItemDelegate(new BomKeyCapDelegate(table));
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Fixed);
    table->horizontalHeader()->resizeSection(1, minimumKeysColumn);
    table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    table->viewport()->setAutoFillBackground(false);
    table->setAttribute(Qt::WA_MacShowFocusRect, false);
    // Return, Enter or Space edits the chosen shortcut, as a double click does
    table->installEventFilter(this);

    // Restore Defaults is a muted text button, Apply and Cancel soft pills, OK the ink pill
    BomControls::applyStyle(ui->buttonBox);
    const QFont buttonFont = BomTheme::font(13, 600, -0.005);
    const auto buttons = ui->buttonBox->buttons();
    for (QAbstractButton *button : buttons)
        button->setFont(buttonFont);
    if (QPushButton *restoreButton = ui->buttonBox->button(QDialogButtonBox::RestoreDefaults)) {
        restoreButton->setProperty("bomKind", QStringLiteral("text"));
        restoreButton->setFont(BomTheme::font(13, 500, -0.005));
    }
    if (QPushButton *okButton = ui->buttonBox->button(QDialogButtonBox::Ok))
        okButton->setProperty("bomKind", QStringLiteral("primary"));
}

void QVOptionsDialog::applyTheme()
{
    BomControls::themeWindow(this);
}

bool QVOptionsDialog::event(QEvent *event)
{
    // Text of another size needs another width
    if (event->type() == QEvent::FontChange || event->type() == QEvent::ApplicationFontChange)
        fitMinimumSizeLater();
    return QDialog::event(event);
}

bool QVOptionsDialog::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == ui->shortcutsTable && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        const int row = ui->shortcutsTable->currentRow();
        if ((key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Space) && row >= 0) {
            shortcutCellDoubleClicked(row, 1);
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

void QVOptionsDialog::done(int r)
{
    // Save window geometry
    QSettings settings;
    settings.setValue("optionsgeometry", saveGeometry());
    settings.setValue("optionstab", ui->categoryList->currentRow());

    QDialog::done(r);
}

void QVOptionsDialog::modifySetting(QString key, QVariant value)
{
    transientSettings.insert(key, value);
    updateButtonBox();
}

void QVOptionsDialog::saveSettings()
{
    QSettings settings;
    settings.beginGroup("options");

    // Only what was changed here, so a newer value saved elsewhere stays
    const auto keys = transientSettings.keys();
    for (const auto &key : keys) {
        const auto &value = transientSettings[key];
        if (value != savedSettings.value(key))
            settings.setValue(key, value);
    }

    settings.endGroup();
    settings.beginGroup("shortcuts");

    // Only shortcuts edited here: the list shows the ones in use, which on macOS leave out a saved
    // ⌘, (Settings has it), and that saved choice stays until the user edits the shortcut
    const auto &shortcutsList = qvApp->getShortcutManager().getShortcutsList();
    for (int i = 0; i < transientShortcuts.length(); i++) {
        const auto &shortcut = shortcutsList.value(i);
        if (shortcut.editable && isShortcutEdited(i))
            settings.setValue(shortcut.name, transientShortcuts.value(i));
    }
    settings.endGroup();

    // What is saved now is what further edits are compared with
    qvApp->getShortcutManager().updateShortcuts();
    for (int i = 0; i < syncedShortcuts.length(); i++)
        syncedShortcuts.replace(i, shortcutsList.value(i).shortcuts);
    shortcutsRestored = false;

    qvApp->getSettingsManager().loadSettings();
    updateButtonBox();
}

bool QVOptionsDialog::isShortcutEdited(int index) const
{
    return shortcutsRestored || transientShortcuts.value(index) != syncedShortcuts.value(index);
}

void QVOptionsDialog::syncSettings(bool defaults, bool makeConnections)
{
    auto &settingsManager = qvApp->getSettingsManager();
    if (!isCatchingUp)
        settingsManager.loadSettings();

    // bgcolorenabled
    syncCheckbox(ui->bgColorCheckbox, "bgcolorenabled", defaults, makeConnections);
    if (ui->bgColorCheckbox->isChecked())
        ui->bgColorButton->setEnabled(true);
    else
        ui->bgColorButton->setEnabled(false);
    // bgcolor
    if (takeSavedValue("bgcolor", settingsManager.getString("bgcolor"))) {
        ui->bgColorButton->setText(settingsManager.getString("bgcolor", defaults));
        transientSettings.insert("bgcolor", ui->bgColorButton->text());
        updateBgColorButton();
    }
    if (makeConnections) {
        connect(ui->bgColorButton, &QPushButton::clicked, this,
                &QVOptionsDialog::bgColorButtonClicked);
    }
    // titlebarmode
    syncRadioButtons({ ui->titlebarRadioButton0, ui->titlebarRadioButton1, ui->titlebarRadioButton2,
                       ui->titlebarRadioButton3 },
                     "titlebarmode", defaults, makeConnections);
    // windowresizemode
    syncComboBox(ui->windowResizeComboBox, "windowresizemode", defaults, makeConnections);
    windowResizeComboBoxCurrentIndexChanged(ui->windowResizeComboBox->currentIndex());
    // minwindowresizedpercentage
    syncSpinBox(ui->minWindowResizeSpinBox, "minwindowresizedpercentage", defaults,
                makeConnections);
    // maxwindowresizedperecentage
    syncSpinBox(ui->maxWindowResizeSpinBox, "maxwindowresizedpercentage", defaults,
                makeConnections);
    // hidetitlebar
    syncCheckbox(ui->hideTitlebarCheckbox, "hidetitlebar", defaults, makeConnections);
    // quitonlastwindow
    syncCheckbox(ui->quitOnLastWindowCheckbox, "quitonlastwindow", defaults, makeConnections);
    // ctrldragwindow
    syncCheckbox(ui->ctrlDragCheckbox, "ctrldragwindow", defaults, makeConnections);
    // menubarenabled
    syncCheckbox(ui->menubarCheckbox, "menubarenabled", defaults, makeConnections);
    // fullscreendetails
    syncCheckbox(ui->detailsInFullscreen, "fullscreendetails", defaults, makeConnections);
    // filteringenabled
    syncCheckbox(ui->filteringCheckbox, "filteringenabled", defaults, makeConnections);
    // scalingenabled
    syncCheckbox(ui->scalingCheckbox, "scalingenabled", defaults, makeConnections);
    ui->scalingTwoCheckbox->setEnabled(ui->scalingCheckbox->isChecked());
    // scalingtwoenabled
    syncCheckbox(ui->scalingTwoCheckbox, "scalingtwoenabled", defaults, makeConnections);
    // scalefactor
    syncSpinBox(ui->scaleFactorSpinBox, "scalefactor", defaults, makeConnections);
    // scrollzoom
    syncComboBox(ui->scrollZoomsComboBox, "scrollzoom", defaults, makeConnections);
    scrollZoomsComboBoxCurrentIndexChanged(ui->scrollZoomsComboBox->currentIndex());
    // fractionalzoom
    syncCheckbox(ui->fractionalZoomCheckbox, "fractionalzoom", defaults, makeConnections);
    // cursorzoom
    syncCheckbox(ui->cursorZoomCheckbox, "cursorzoom", defaults, makeConnections);
    // cropmode
    syncComboBox(ui->cropModeComboBox, "cropmode", defaults, makeConnections);
    // pastactualsizeenabled
    syncCheckbox(ui->pastActualSizeCheckbox, "pastactualsizeenabled", defaults, makeConnections);
    // colorspaceconversion
    syncComboBox(ui->colorSpaceConversionComboBox, "colorspaceconversion", defaults,
                 makeConnections);
    // language
    syncComboBoxData(ui->langComboBox, "language", defaults, makeConnections);
    // sortmode
    syncComboBox(ui->sortComboBox, "sortmode", defaults, makeConnections);
    // sortdescending
    syncRadioButtons({ ui->descendingRadioButton0, ui->descendingRadioButton1 }, "sortdescending",
                     defaults, makeConnections);
    // preloadingmode
    syncComboBox(ui->preloadingComboBox, "preloadingmode", defaults, makeConnections);
    // loopfolders
    syncCheckbox(ui->loopFoldersCheckbox, "loopfoldersenabled", defaults, makeConnections);
    // slideshowreversed
    syncComboBox(ui->slideshowDirectionComboBox, "slideshowreversed", defaults, makeConnections);
    // slideshowtimer
    syncDoubleSpinBox(ui->slideshowTimerSpinBox, "slideshowtimer", defaults, makeConnections);
    // afterdelete
    syncComboBox(ui->afterDeletionComboBox, "afterdelete", defaults, makeConnections);
    // askdelete
    syncCheckbox(ui->askDeleteCheckbox, "askdelete", defaults, makeConnections);
    // allowmimecontentdetection
    syncCheckbox(ui->mimeContentDetectionCheckbox, "allowmimecontentdetection", defaults,
                 makeConnections);
    // saverecents
    syncCheckbox(ui->saveRecentsCheckbox, "saverecents", defaults, makeConnections);
    // updatenotifications
    syncCheckbox(ui->updateCheckbox, "updatenotifications", defaults, makeConnections);
    // skiphidden
    syncCheckbox(ui->skipHiddenCheckbox, "skiphidden", defaults, makeConnections);
}

void QVOptionsDialog::settingsUpdated()
{
    // A newer value saved elsewhere replaces an unsaved change of the same setting here; changes
    // to other settings stay
    isCatchingUp = true;
    syncSettings();
    isCatchingUp = false;
    updateButtonBox();
}

bool QVOptionsDialog::takeSavedValue(const QString &key, const QVariant &savedValue)
{
    if (isCatchingUp && savedSettings.value(key) == savedValue)
        return false;
    savedSettings.insert(key, savedValue);
    return true;
}

void QVOptionsDialog::syncCheckbox(QCheckBox *checkbox, const QString &key, bool defaults,
                                   bool makeConnection)
{
    auto &settingsManager = qvApp->getSettingsManager();
    if (takeSavedValue(key, settingsManager.getBool(key))) {
        auto val = settingsManager.getBool(key, defaults);
        checkbox->setChecked(val);
        transientSettings.insert(key, val);
    }

    if (makeConnection) {
        connect(checkbox, &QCheckBox::stateChanged, this,
                [this, key](int arg1) { modifySetting(key, static_cast<bool>(arg1)); });
    }
}

void QVOptionsDialog::syncRadioButtons(QList<QRadioButton *> buttons, const QString &key,
                                       bool defaults, bool makeConnection)
{
    auto &settingsManager = qvApp->getSettingsManager();
    if (takeSavedValue(key, settingsManager.getInt(key))) {
        auto val = settingsManager.getInt(key, defaults);
        if (QRadioButton *button = buttons.value(val)) {
            button->setChecked(true);
        } else {
            // A value that isn't one of them: none is chosen, and it stays until one is
            for (QRadioButton *other : buttons) {
                other->setAutoExclusive(false);
                other->setChecked(false);
                other->setAutoExclusive(true);
            }
        }
        transientSettings.insert(key, val);
    }

    if (makeConnection) {
        for (int i = 0; i < buttons.length(); i++) {
            connect(buttons.value(i), &QRadioButton::clicked, this,
                    [this, key, i] { modifySetting(key, i); });
        }
    }
}

void QVOptionsDialog::syncComboBox(QComboBox *comboBox, const QString &key, bool defaults,
                                   bool makeConnection)
{
    auto &settingsManager = qvApp->getSettingsManager();
    if (takeSavedValue(key, settingsManager.getInt(key))) {
        auto val = settingsManager.getInt(key, defaults);
        showComboValue(comboBox, val, false);
        transientSettings.insert(key, val);
    }

    if (makeConnection) {
        connect(comboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this, key, comboBox](int index) {
                    if (index >= 0)
                        modifySetting(key, comboValue(comboBox, index));
                });
    }
}

void QVOptionsDialog::syncComboBoxData(QComboBox *comboBox, const QString &key, bool defaults,
                                       bool makeConnection)
{
    auto &settingsManager = qvApp->getSettingsManager();
    if (takeSavedValue(key, settingsManager.getString(key))) {
        auto val = settingsManager.getString(key, defaults);
        showComboValue(comboBox, val, true);
        transientSettings.insert(key, val);
    }

    if (makeConnection) {
        connect(comboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this, key, comboBox](int index) {
                    if (index >= 0)
                        modifySetting(key, comboBox->currentData());
                });
    }
}

void QVOptionsDialog::syncSpinBox(QSpinBox *spinBox, const QString &key, bool defaults,
                                  bool makeConnection)
{
    auto &settingsManager = qvApp->getSettingsManager();
    if (takeSavedValue(key, settingsManager.getInt(key))) {
        auto val = settingsManager.getInt(key, defaults);
        spinBox->setValue(val);
        transientSettings.insert(key, val);
    }

    if (makeConnection) {
        connect(spinBox, QOverload<int>::of(&QSpinBox::valueChanged), this,
                [this, key](int arg1) { modifySetting(key, arg1); });
    }
}

void QVOptionsDialog::syncDoubleSpinBox(QDoubleSpinBox *doubleSpinBox, const QString &key,
                                        bool defaults, bool makeConnection)
{
    auto &settingsManager = qvApp->getSettingsManager();
    if (takeSavedValue(key, settingsManager.getDouble(key))) {
        auto val = settingsManager.getDouble(key, defaults);
        doubleSpinBox->setValue(val);
        transientSettings.insert(key, val);
    }

    if (makeConnection) {
        connect(doubleSpinBox, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this, key](double arg1) { modifySetting(key, arg1); });
    }
}

void QVOptionsDialog::syncShortcuts(bool defaults)
{
    qvApp->getShortcutManager().updateShortcuts();

    transientShortcuts.clear();
    syncedShortcuts.clear();
    // Restoring the defaults edits every shortcut, even one whose default is what is listed
    shortcutsRestored = defaults;
    const auto &shortcutsList = qvApp->getShortcutManager().getShortcutsList();
    ui->shortcutsTable->setRowCount(shortcutsList.length());

    for (int i = 0; i < shortcutsList.length(); i++) {
        const ShortcutManager::SShortcut &shortcut = shortcutsList.value(i);

        // Add shortcut to transient shortcut list
        syncedShortcuts.append(shortcut.shortcuts);
        if (defaults)
            transientShortcuts.append(shortcut.defaultShortcuts);
        else
            transientShortcuts.append(shortcut.shortcuts);

        // Add shortcut to table widget
        auto *nameItem = new QTableWidgetItem();
        nameItem->setText(shortcut.readableName);
        ui->shortcutsTable->setItem(i, 0, nameItem);

        auto *shortcutsItem = new QTableWidgetItem();
        shortcutsItem->setText(
                ShortcutManager::stringListToReadableString(transientShortcuts.value(i)));
        ui->shortcutsTable->setItem(i, 1, shortcutsItem);

        // Shown, greyed, but not for changing (⌘, for Settings on macOS)
        if (!shortcut.editable) {
            nameItem->setFlags(nameItem->flags() & ~Qt::ItemIsEnabled);
            shortcutsItem->setFlags(shortcutsItem->flags() & ~Qt::ItemIsEnabled);
        }
    }
    updateShortcutsTable();
}

void QVOptionsDialog::updateShortcutsTable()
{
    int widest = 0;
    for (int i = 0; i < transientShortcuts.length(); i++) {
        const QStringList &shortcuts = transientShortcuts.value(i);
        QTableWidgetItem *item = ui->shortcutsTable->item(i, 1);
        // Each sequence on its own: ShortcutManager::stringListToReadableString makes one key
        // sequence of them all, which holds four keys at most
        const QStringList caps = keyCapsOf(shortcuts);
        const QString readable = caps.join(QStringLiteral(", "));
        item->setText(readable);
        // All of them, also where the caps don't all fit
        item->setToolTip(readable);
        item->setData(Qt::UserRole, caps);
        widest = qMax(widest, BomKeyCapDelegate::capsWidth(caps));
    }
    // The caps' column grows for long ones, up to a point; past it the first ones become "…"
    const int column =
            qBound(minimumKeysColumn, widest + 2 * BomControls::RowInset + 4, maximumKeysColumn);
    ui->shortcutsTable->horizontalHeader()->resizeSection(1, column);
    updateButtonBox();
}

void QVOptionsDialog::shortcutsUpdated()
{
    // A shortcut saved elsewhere replaces what this dialog has for it, an unsaved edit of the same
    // shortcut too; other edits stay. (Saving here comes through too, with what was just saved.)
    const auto &shortcutsList = qvApp->getShortcutManager().getShortcutsList();
    for (int i = 0; i < syncedShortcuts.length() && i < shortcutsList.length(); i++) {
        const QStringList &now = shortcutsList.at(i).shortcuts;
        if (now != syncedShortcuts.value(i)) {
            syncedShortcuts.replace(i, now);
            transientShortcuts.replace(i, now);
        }
    }
    updateShortcutsTable();
}

void QVOptionsDialog::fitMinimumSize()
{
    // At its smallest the window is as wide as its widest page needs in this language (labels,
    // popups wide enough for every choice), so nothing is cut off
    const auto scrollBarWidth = [](const QAbstractScrollArea *area) {
        const QScrollBar *bar = area->verticalScrollBar();
        return bar->style()->styleHint(QStyle::SH_ScrollBar_Transient, nullptr, bar)
                ? 0
                : bar->sizeHint().width();
    };
    int pageWidth = 0;
    for (QScrollArea *area : { ui->windowScrollArea, ui->imageScrollArea, ui->miscScrollArea }) {
        pageWidth =
                qMax(pageWidth, area->widget()->minimumSizeHint().width() + scrollBarWidth(area));
    }
    const QMargins margins = ui->shortcutsLayout->contentsMargins();
    pageWidth = qMax(pageWidth,
                     margins.left() + margins.right() + minimumNamesColumn + maximumKeysColumn
                             + scrollBarWidth(ui->shortcutsTable));
    if (formMinimumWidth < 0)
        formMinimumWidth = minimumWidth();
    setMinimumWidth(qMax(formMinimumWidth,
                         BomSidebar::Width + ui->sidebarHairline->minimumWidth() + pageWidth));
}

void QVOptionsDialog::fitMinimumSizeLater()
{
    // The dialog hears of a font change before its pages are laid out with it
    if (fitPending)
        return;
    fitPending = true;
    QTimer::singleShot(0, this, [this] {
        fitPending = false;
        fitMinimumSize();
    });
}

void QVOptionsDialog::shortcutCellDoubleClicked(int row, int column)
{
    Q_UNUSED(column)
    if (!qvApp->getShortcutManager().getShortcutsList().value(row).editable)
        return;

    auto getTransientShortcutCallback = [this](int index) {
        return transientShortcuts.value(index);
    };
    auto *shortcutDialog = new QVShortcutDialog(row, getTransientShortcutCallback, this);
    connect(shortcutDialog, &QVShortcutDialog::shortcutsListChanged, this,
            [this](int index, QStringList stringListShortcuts) {
                // The editor gives an empty shortcut as one empty string
                stringListShortcuts.removeAll(QString());
                // Confirming without a change keeps the value as it is, even in the older form
                // that stored no shortcut as one empty string
                QStringList current = transientShortcuts.value(index);
                current.removeAll(QString());
                if (stringListShortcuts == current)
                    return;
                transientShortcuts.replace(index, stringListShortcuts);
                updateShortcutsTable();
            });
    shortcutDialog->open();
}

void QVOptionsDialog::buttonBoxClicked(QAbstractButton *button)
{
    auto role = ui->buttonBox->buttonRole(button);
    if (role == QDialogButtonBox::AcceptRole || role == QDialogButtonBox::ApplyRole) {
        saveSettings();
        if (role == QDialogButtonBox::ApplyRole)
            button->setEnabled(false);
    } else if (role == QDialogButtonBox::ResetRole) {
        syncSettings(true);
        syncShortcuts(true);
    }
}

void QVOptionsDialog::updateButtonBox()
{
    QPushButton *defaultsButton = ui->buttonBox->button(QDialogButtonBox::RestoreDefaults);
    QPushButton *applyButton = ui->buttonBox->button(QDialogButtonBox::Apply);
    defaultsButton->setEnabled(false);
    applyButton->setEnabled(false);

    // settings
    const QList<QString> settingKeys = transientSettings.keys();
    for (const auto &key : settingKeys) {
        const auto &transientValue = transientSettings.value(key);
        const auto &savedValue = savedSettings.value(key);
        const auto &defaultValue = qvApp->getSettingsManager().getSetting(key, true);

        if (transientValue != savedValue)
            applyButton->setEnabled(true);
        if (transientValue != defaultValue)
            defaultsButton->setEnabled(true);
    }

    // shortcuts: saving writes those edited here and leaves the rest as saved, which can differ
    // from what is listed (on macOS a saved ⌘, of another action isn't in use). A fixed shortcut
    // is never saved.
    const QList<ShortcutManager::SShortcut> &shortcutsList =
            qvApp->getShortcutManager().getShortcutsList();
    for (int i = 0; i < transientShortcuts.length(); i++) {
        const auto &shortcut = shortcutsList.value(i);
        if (!shortcut.editable)
            continue;
        const bool edited = isShortcutEdited(i);
        const QStringList &transientValue = transientShortcuts.value(i);
        const QStringList &afterSaving = edited ? transientValue : shortcut.savedShortcuts;

        if (edited && transientValue != shortcut.savedShortcuts)
            applyButton->setEnabled(true);
        if (afterSaving != shortcut.defaultShortcuts)
            defaultsButton->setEnabled(true);
    }
}

void QVOptionsDialog::bgColorButtonClicked()
{

    auto *colorDialog = new QColorDialog(ui->bgColorButton->text(), this);
    colorDialog->setWindowModality(Qt::WindowModal);
    connect(colorDialog, &QDialog::accepted, colorDialog, [this, colorDialog] {
        auto selectedColor = colorDialog->currentColor();

        if (!selectedColor.isValid())
            return;

        modifySetting("bgcolor", selectedColor.name());
        ui->bgColorButton->setText(selectedColor.name());
        updateBgColorButton();
        colorDialog->deleteLater();
    });
    colorDialog->open();
}

void QVOptionsDialog::updateBgColorButton()
{
    QPixmap newPixmap = QPixmap(32, 32);
    newPixmap.fill(ui->bgColorButton->text());
    ui->bgColorButton->setIcon(QIcon(newPixmap));
    ui->bgColorButton->setAccessibleDescription(ui->bgColorButton->text());
}

void QVOptionsDialog::bgColorCheckboxStateChanged(int arg1)
{
    if (arg1 > 0)
        ui->bgColorButton->setEnabled(true);
    else
        ui->bgColorButton->setEnabled(false);

    updateBgColorButton();
}

void QVOptionsDialog::scalingCheckboxStateChanged(int arg1)
{
    if (arg1 > 0)
        ui->scalingTwoCheckbox->setEnabled(true);
    else
        ui->scalingTwoCheckbox->setEnabled(false);
}

void QVOptionsDialog::windowResizeComboBoxCurrentIndexChanged(int index)
{
    bool enableRelatedControls = comboValue(ui->windowResizeComboBox, index) != 0;
    ui->minWindowResizeLabel->setEnabled(enableRelatedControls);
    ui->minWindowResizeSpinBox->setEnabled(enableRelatedControls);
    ui->maxWindowResizeLabel->setEnabled(enableRelatedControls);
    ui->maxWindowResizeSpinBox->setEnabled(enableRelatedControls);
}

void QVOptionsDialog::populateCategories(int selectedRow)
{
    ui->categoryList->clear();
    ui->categoryList->addPage(BomGlyph::Window, tr("Window"));
    ui->categoryList->addPage(BomGlyph::Photo, tr("Image"));
    ui->categoryList->addPage(BomGlyph::Sliders, tr("Miscellaneous"));
    ui->categoryList->addPage(BomGlyph::Keyboard, tr("Shortcuts"));
    ui->categoryList->setCurrentRow(selectedRow);
}

void QVOptionsDialog::populateLanguages()
{
    ui->langComboBox->clear();

    ui->langComboBox->addItem(tr("System Language"), "system");

    // Put english at the top seperately because it has no file
    QLocale eng("en");
    ui->langComboBox->addItem("English (en)", "en");

    const auto entries = QDir(":/i18n/").entryList();
    for (auto entry : entries) {
        entry.remove(0, 6);
        entry.remove(entry.length() - 3, 3);
        QLocale locale(entry);

        const QString langString = locale.nativeLanguageName() + " (" + entry + ")";

        ui->langComboBox->addItem(langString, entry);
    }
}

void QVOptionsDialog::languageComboBoxCurrentIndexChanged(int index)
{
    Q_UNUSED(index)
    // Not for a language chosen elsewhere
    if (!languageRestartMessageShown && !isCatchingUp) {
        QMessageBox::information(this, tr("Restart Required"),
                                 tr("You must restart Bom to change the language."));
        languageRestartMessageShown = true;
    }
}

void QVOptionsDialog::scrollZoomsComboBoxCurrentIndexChanged(int index)
{
    // Not when scrolling only scrolls (2)
    const bool zoomScrollEnabled = comboValue(ui->scrollZoomsComboBox, index) != 2;
    ui->fractionalZoomCheckbox->setEnabled(zoomScrollEnabled);
}
