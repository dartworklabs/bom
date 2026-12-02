#include <QtTest>

#include "bomsettingswindow.h"
#include "bomtheme.h"
#include "qvapplication.h"
#include "qvoptionsdialog.h"
#include "qvshortcutdialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLayout>
#include <QOperatingSystemVersion>
#include <QPushButton>
#include <QSettings>
#include <QStandardItemModel>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTranslator>

// The simple Settings window (spec §6.6): five settings that apply at once, and the advanced
// dialog behind it
class SettingsWindowTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void init();
    void cleanup();

    void appearanceStartsFromStored_data();
    void appearanceStartsFromStored();
    void sortStartsFromStored_data();
    void sortStartsFromStored();
    void checkboxesStartFromStored();
    void controlsWriteImmediately();
    void unknownSortKept();
    void updateRowFollowsBuild();
    void advancedKeepsSimpleChange();
    void advancedChangeShowsInSimple();
    void themeSwitchRepaints();
    void actionOpensOneInstance();
    void keyboardAndAccessibility();
    void closeShortcutClosesFromAnyControl();
    void settingsShortcutFollowsPlatform();
    void shortcutEditorKeepsUnchangedShortcut();
    void restoreDefaultsSeesSavedShortcut();
    void appMenuSaysSettings();
    void renderShots();

private:
    // Writes (or with an invalid value, removes) one option and reloads the settings, as another
    // window or process would
    static void setOption(const QString &key, const QVariant &value);

    // What the settings file holds for an option, not the cached value
    static QVariant storedOption(const QString &key);

    // Opens the Settings window the way the app does
    static BomSettingsWindow *openSettings();

    // Opens the advanced dialog from the Settings window's button
    static QVOptionsDialog *openAdvanced(BomSettingsWindow *settingsWindow);

    // What choosing an entry in a combo box's list does
    static void pick(QComboBox *comboBox, int index);

    // Opens the shortcut editor for a row of the advanced dialog, types keys into it unless they
    // are null, and presses its OK, as the user does. True if the editor closed.
    static bool editShortcut(QVOptionsDialog *advanced, int row, const QString &keys = QString());

    // Presses OK in the advanced dialog and lets it go
    static void pressOk(QVOptionsDialog *advanced);

    static QStringList savedShortcut(const QString &name);

    static int shortcutRow(const QString &name);

    // Closes and deletes every Settings window and advanced dialog
    static void closeAll();

    template <typename T>
    static T *child(QWidget *parent, const char *name)
    {
        return parent->findChild<T *>(QLatin1String(name));
    }

    static QList<BomSettingsWindow *> settingsWindows();

    // One photo window for the actions that look for one; never shown
    MainWindow *window = nullptr;
};

void SettingsWindowTests::setOption(const QString &key, const QVariant &value)
{
    {
        QSettings settings;
        settings.beginGroup("options");
        if (value.isValid())
            settings.setValue(key, value);
        else
            settings.remove(key);
    }
    qvApp->getSettingsManager().loadSettings();
    QCoreApplication::processEvents();
}

QVariant SettingsWindowTests::storedOption(const QString &key)
{
    QSettings settings;
    settings.beginGroup("options");
    return settings.value(key);
}

BomSettingsWindow *SettingsWindowTests::openSettings()
{
    qvApp->openSettingsWindow();
    const auto windows = settingsWindows();
    return windows.isEmpty() ? nullptr : windows.constFirst();
}

QVOptionsDialog *SettingsWindowTests::openAdvanced(BomSettingsWindow *settingsWindow)
{
    auto *button = child<QPushButton>(settingsWindow, "advancedButton");
    if (!button)
        return nullptr;
    button->click();
    const auto widgets = QApplication::topLevelWidgets();
    for (QWidget *widget : widgets) {
        if (auto *dialog = qobject_cast<QVOptionsDialog *>(widget))
            return dialog;
    }
    return nullptr;
}

void SettingsWindowTests::pick(QComboBox *comboBox, int index)
{
    comboBox->setCurrentIndex(index);
    emit comboBox->activated(index);
}

bool SettingsWindowTests::editShortcut(QVOptionsDialog *advanced, int row, const QString &keys)
{
    auto *table = advanced->findChild<QTableWidget *>("shortcutsTable");
    if (!table)
        return false;
    emit table->cellDoubleClicked(row, 1);
    QPointer<QVShortcutDialog> editor = advanced->findChild<QVShortcutDialog *>();
    if (!editor)
        return false;
    if (!keys.isNull())
        editor->findChild<QKeySequenceEdit *>("keySequenceEdit")
                ->setKeySequence(QKeySequence(keys));
    editor->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    return !editor;
}

void SettingsWindowTests::pressOk(QVOptionsDialog *advanced)
{
    advanced->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

QStringList SettingsWindowTests::savedShortcut(const QString &name)
{
    QSettings settings;
    return settings.value("shortcuts/" + name).toStringList();
}

int SettingsWindowTests::shortcutRow(const QString &name)
{
    const auto &shortcuts = qvApp->getShortcutManager().getShortcutsList();
    for (int i = 0; i < shortcuts.count(); ++i) {
        if (shortcuts.at(i).name == name)
            return i;
    }
    return -1;
}

QList<BomSettingsWindow *> SettingsWindowTests::settingsWindows()
{
    QList<BomSettingsWindow *> windows;
    const auto widgets = QApplication::topLevelWidgets();
    for (QWidget *widget : widgets) {
        if (auto *settingsWindow = qobject_cast<BomSettingsWindow *>(widget))
            windows << settingsWindow;
    }
    return windows;
}

void SettingsWindowTests::closeAll()
{
    const auto widgets = QApplication::topLevelWidgets();
    for (QWidget *widget : widgets) {
        if (qobject_cast<BomSettingsWindow *>(widget) || qobject_cast<QVOptionsDialog *>(widget))
            widget->close();
    }
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void SettingsWindowTests::initTestCase()
{
    // main() points QSettings at a temporary INI file before the application reads any settings
    QCOMPARE(QSettings::defaultFormat(), QSettings::IniFormat);
    QSettings settings;
    QCOMPARE(settings.format(), QSettings::IniFormat);
    QVERIFY(!settings.fileName().contains("Library/Preferences"));

    // Keep MainWindow from opening the welcome dialog
    settings.setValue("firstlaunch", true);
    window = new MainWindow;
}

void SettingsWindowTests::cleanupTestCase()
{
    closeAll();
    // What closing does: stop the action manager tracking this window's copies of the actions
    auto &actionManager = qvApp->getActionManager();
    const auto menus = window->findChildren<QMenu *>();
    for (const QMenu *menu : menus)
        actionManager.untrackClonedActions(menu);
    actionManager.untrackClonedActions(window->menuBar());
    delete window;
}

void SettingsWindowTests::init()
{
    {
        QSettings settings;
        settings.remove("options");
    }
    qvApp->getSettingsManager().loadSettings();
    QCoreApplication::processEvents();
}

void SettingsWindowTests::cleanup()
{
    closeAll();
    {
        QSettings settings;
        settings.remove("shortcuts");
    }
    qvApp->getShortcutManager().updateShortcuts();
}

void SettingsWindowTests::appearanceStartsFromStored_data()
{
    QTest::addColumn<int>("stored");
    QTest::addColumn<QString>("shown");
    QTest::newRow("system") << 0 << "Match System";
    QTest::newRow("light") << 1 << "Light";
    QTest::newRow("dark") << 2 << "Dark";
}

void SettingsWindowTests::appearanceStartsFromStored()
{
    QFETCH(int, stored);
    QFETCH(QString, shown);

    setOption("appearance", stored);
    auto *settingsWindow = openSettings();
    QVERIFY(settingsWindow);
    auto *appearanceBox = child<QComboBox>(settingsWindow, "appearanceBox");
    QVERIFY(appearanceBox);
    QCOMPARE(appearanceBox->count(), 3);
    QCOMPARE(appearanceBox->currentIndex(), stored);
    QCOMPARE(appearanceBox->currentText(), shown);

    // A change made elsewhere shows at once
    setOption("appearance", (stored + 1) % 3);
    QCOMPARE(appearanceBox->currentIndex(), (stored + 1) % 3);
}

void SettingsWindowTests::sortStartsFromStored_data()
{
    QTest::addColumn<int>("stored");
    QTest::addColumn<int>("index");
    QTest::addColumn<QString>("shown");
    QTest::addColumn<int>("count");
    QTest::newRow("name") << 0 << 0 << "Name" << 4;
    QTest::newRow("date modified") << 1 << 1 << "Date Modified" << 4;
    QTest::newRow("date created") << 2 << 2 << "Date Created" << 4;
    QTest::newRow("size") << 3 << 3 << "Size" << 4;
    // Chosen in the advanced dialog: shown by its advanced name
    QTest::newRow("type") << 4 << 4 << "Type" << 5;
    QTest::newRow("random") << 5 << 4 << "Random" << 5;
    // Not a sort mode at all: shown as unknown, the same way
    QTest::newRow("unknown") << 9 << 4 << "Unknown" << 5;
    QTest::newRow("negative") << -1 << 4 << "Unknown" << 5;
}

void SettingsWindowTests::sortStartsFromStored()
{
    QFETCH(int, stored);
    QFETCH(int, index);
    QFETCH(QString, shown);
    QFETCH(int, count);

    setOption("sortmode", stored);
    auto *settingsWindow = openSettings();
    QVERIFY(settingsWindow);
    auto *sortBox = child<QComboBox>(settingsWindow, "sortBox");
    QVERIFY(sortBox);
    QCOMPARE(sortBox->count(), count);
    QCOMPARE(sortBox->currentIndex(), index);
    QCOMPARE(sortBox->currentText(), shown);

    // The four offered here can be picked; an advanced mode is shown but not offered
    auto *model = qobject_cast<QStandardItemModel *>(sortBox->model());
    QVERIFY(model);
    for (int row = 0; row < sortBox->count(); ++row)
        QCOMPARE(model->item(row)->isEnabled(), row < 4);
}

void SettingsWindowTests::checkboxesStartFromStored()
{
    const QList<QPair<const char *, QString>> rows = {
        { "loopCheckbox", "loopfoldersenabled" },
        { "askDeleteCheckbox", "askdelete" },
#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
        { "updateCheckbox", "updatenotifications" },
#endif
    };

    // Today's defaults: loop and ask on, update notifications off
    {
        auto *settingsWindow = openSettings();
        QVERIFY(settingsWindow);
        QCOMPARE(child<QCheckBox>(settingsWindow, "loopCheckbox")->isChecked(), true);
        QCOMPARE(child<QCheckBox>(settingsWindow, "askDeleteCheckbox")->isChecked(), true);
#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
        QCOMPARE(child<QCheckBox>(settingsWindow, "updateCheckbox")->isChecked(), false);
#endif
        closeAll();
    }

    for (const bool stored : { true, false }) {
        for (const auto &row : rows)
            setOption(row.second, stored);
        auto *settingsWindow = openSettings();
        QVERIFY(settingsWindow);
        for (const auto &row : rows) {
            auto *checkbox = child<QCheckBox>(settingsWindow, row.first);
            QVERIFY2(checkbox, row.first);
            QCOMPARE(checkbox->isChecked(), stored);
        }
        closeAll();
    }
}

void SettingsWindowTests::controlsWriteImmediately()
{
    auto &settingsManager = qvApp->getSettingsManager();
    auto *settingsWindow = openSettings();
    QVERIFY(settingsWindow);

    // There is nothing to apply: no OK, Cancel or Apply
    QVERIFY(!settingsWindow->findChild<QDialogButtonBox *>());

    auto *appearanceBox = child<QComboBox>(settingsWindow, "appearanceBox");
    pick(appearanceBox, 2);
    QCOMPARE(settingsManager.getInt(SettingsManager::Setting::Appearance), 2);
    QCOMPARE(storedOption("appearance").toInt(), 2);
    pick(appearanceBox, 1);
    QCOMPARE(settingsManager.getInt(SettingsManager::Setting::Appearance), 1);

    auto *sortBox = child<QComboBox>(settingsWindow, "sortBox");
    pick(sortBox, 3);
    QCOMPARE(settingsManager.getInt(SettingsManager::Setting::SortMode), 3);
    QCOMPARE(storedOption("sortmode").toInt(), 3);

    auto *loopCheckbox = child<QCheckBox>(settingsWindow, "loopCheckbox");
    loopCheckbox->click();
    QCOMPARE(settingsManager.getBool(SettingsManager::Setting::LoopFoldersEnabled), false);
    QCOMPARE(storedOption("loopfoldersenabled").toBool(), false);

    auto *askDeleteCheckbox = child<QCheckBox>(settingsWindow, "askDeleteCheckbox");
    askDeleteCheckbox->click();
    QCOMPARE(settingsManager.getBool(SettingsManager::Setting::AskDelete), false);
    askDeleteCheckbox->click();
    QCOMPARE(settingsManager.getBool(SettingsManager::Setting::AskDelete), true);

#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
    auto *updateCheckbox = child<QCheckBox>(settingsWindow, "updateCheckbox");
    updateCheckbox->click();
    QCOMPARE(settingsManager.getBool(SettingsManager::Setting::UpdateNotifications), true);
    QCOMPARE(storedOption("updatenotifications").toBool(), true);
#endif

    // Picking what is already chosen writes nothing
    setOption("appearance", QVariant());
    pick(appearanceBox, 0);
    QVERIFY(!storedOption("appearance").isValid());
}

void SettingsWindowTests::unknownSortKept()
{
    setOption("sortmode", 5);
    auto *settingsWindow = openSettings();
    QVERIFY(settingsWindow);
    auto *sortBox = child<QComboBox>(settingsWindow, "sortBox");
    QCOMPARE(sortBox->currentText(), QString("Random"));

    // Other changes, here or elsewhere, leave it alone
    child<QCheckBox>(settingsWindow, "askDeleteCheckbox")->click();
    pick(child<QComboBox>(settingsWindow, "appearanceBox"), 2);
    setOption("loopfoldersenabled", false);
    QCOMPARE(storedOption("sortmode").toInt(), 5);
    QCOMPARE(sortBox->currentText(), QString("Random"));

    // So does choosing it again
    pick(sortBox, 4);
    QCOMPARE(storedOption("sortmode").toInt(), 5);

    // Picking one of the four replaces it, and it is no longer listed
    pick(sortBox, 3);
    QCOMPARE(storedOption("sortmode").toInt(), 3);
    QCOMPARE(sortBox->count(), 4);
    QCOMPARE(sortBox->currentText(), QString("Size"));

    // A value that is no sort mode shows as unknown and is kept too, until one of four is picked
    setOption("sortmode", 9);
    QCOMPARE(sortBox->currentIndex(), 4);
    QCOMPARE(sortBox->currentText(), QString("Unknown"));
    child<QCheckBox>(settingsWindow, "loopCheckbox")->click();
    pick(sortBox, 4);
    QCOMPARE(storedOption("sortmode").toInt(), 9);
    pick(sortBox, 0);
    QCOMPARE(storedOption("sortmode").toInt(), 0);
    QCOMPARE(sortBox->count(), 4);
}

void SettingsWindowTests::updateRowFollowsBuild()
{
    auto *settingsWindow = openSettings();
    QVERIFY(settingsWindow);
    auto *updateCheckbox = child<QCheckBox>(settingsWindow, "updateCheckbox");
#ifdef QV_DISABLE_ONLINE_VERSION_CHECK
    // A build without the online version check has nothing to notify about
    QVERIFY(!updateCheckbox);
#else
    QVERIFY(updateCheckbox);
    QVERIFY(updateCheckbox->isVisibleTo(settingsWindow));
    QCOMPARE(updateCheckbox->text(), QString("Tell me when a new version is out"));
    setOption("updatenotifications", true);
    QVERIFY(updateCheckbox->isChecked());
    updateCheckbox->click();
    QCOMPARE(storedOption("updatenotifications").toBool(), false);
#endif
}

void SettingsWindowTests::advancedKeepsSimpleChange()
{
    auto *settingsWindow = openSettings();
    QVERIFY(settingsWindow);
    auto *advanced = openAdvanced(settingsWindow);
    QVERIFY(advanced);
    QVERIFY(settingsWindow->isVisible());
    QVERIFY(advanced->isVisible());

    auto *advancedAskDelete = child<QCheckBox>(advanced, "askDeleteCheckbox");
    QVERIFY(advancedAskDelete);
    QVERIFY(advancedAskDelete->isChecked());

    // Changed in the simple window while the advanced one is open: the advanced one shows it
    child<QCheckBox>(settingsWindow, "askDeleteCheckbox")->click();
    QCOMPARE(storedOption("askdelete").toBool(), false);
    QVERIFY(!advancedAskDelete->isChecked());

    // A change made in the advanced dialog is saved by OK, without bringing back the old askdelete
    auto *advancedLoop = child<QCheckBox>(advanced, "loopFoldersCheckbox");
    QVERIFY(advancedLoop);
    advancedLoop->click();
    QVERIFY(!advancedLoop->isChecked());
    auto *buttonBox = advanced->findChild<QDialogButtonBox *>();
    QVERIFY(buttonBox);
    buttonBox->button(QDialogButtonBox::Ok)->click();

    QCOMPARE(storedOption("askdelete").toBool(), false);
    QCOMPARE(qvApp->getSettingsManager().getBool(SettingsManager::Setting::AskDelete), false);
    QCOMPARE(storedOption("loopfoldersenabled").toBool(), false);
    QVERIFY(!child<QCheckBox>(settingsWindow, "loopCheckbox")->isChecked());

    // OK writes only what was changed there
    QVERIFY(!storedOption("sortmode").isValid());
    QVERIFY(!storedOption("titlebarmode").isValid());
}

void SettingsWindowTests::advancedChangeShowsInSimple()
{
    setOption("sortmode", 1);
    auto *settingsWindow = openSettings();
    QVERIFY(settingsWindow);
    auto *advanced = openAdvanced(settingsWindow);
    QVERIFY(advanced);

    // Random, picked in the advanced dialog and applied, shows in the simple window
    auto *advancedSort = child<QComboBox>(advanced, "sortComboBox");
    QVERIFY(advancedSort);
    advancedSort->setCurrentIndex(5);
    auto *buttonBox = advanced->findChild<QDialogButtonBox *>();
    auto *applyButton = buttonBox->button(QDialogButtonBox::Apply);
    QVERIFY(applyButton->isEnabled());
    applyButton->click();
    QVERIFY(!applyButton->isEnabled());

    auto *sortBox = child<QComboBox>(settingsWindow, "sortBox");
    QCOMPARE(storedOption("sortmode").toInt(), 5);
    QCOMPARE(sortBox->currentText(), QString("Random"));

    // And the other way: a change in the simple window leaves Apply off in the advanced one
    pick(sortBox, 0);
    QCOMPARE(advancedSort->currentIndex(), 0);
    QVERIFY(!applyButton->isEnabled());

    // A pending edit in the advanced dialog for a key changed elsewhere gives way to the newer
    // change; other pending edits stay
    auto *advancedAskDelete = child<QCheckBox>(advanced, "askDeleteCheckbox");
    advancedSort->setCurrentIndex(2);
    advancedAskDelete->click();
    pick(sortBox, 3);
    QCOMPARE(advancedSort->currentIndex(), 3);
    QVERIFY(!advancedAskDelete->isChecked());
    QVERIFY(applyButton->isEnabled());
    applyButton->click();
    QCOMPARE(storedOption("sortmode").toInt(), 3);
    QCOMPARE(storedOption("askdelete").toBool(), false);
}

void SettingsWindowTests::themeSwitchRepaints()
{
    setOption("appearance", 1);
    auto *settingsWindow = openSettings();
    QVERIFY(settingsWindow);

    const auto canvasPixel = [settingsWindow] {
        // The margin above the title is plain canvas
        return settingsWindow->grab().toImage().pixelColor(4, 4);
    };
    const auto titleColor = [settingsWindow] {
        return child<QLabel>(settingsWindow, "titleLabel")->palette().color(QPalette::WindowText);
    };
    QCOMPARE(canvasPixel(), QColor("#FFFFFF"));
    QCOMPARE(titleColor(), QColor("#151515"));
    QCOMPARE(child<QLabel>(settingsWindow, "subtitleLabel")->palette().color(QPalette::WindowText),
             QColor("#858582"));

    // Switched in this window
    pick(child<QComboBox>(settingsWindow, "appearanceBox"), 2);
    QCoreApplication::processEvents();
    QCOMPARE(canvasPixel(), QColor("#161616"));
    QCOMPARE(titleColor(), QColor("#F2F2F0"));
    QCOMPARE(child<QLabel>(settingsWindow, "subtitleLabel")->palette().color(QPalette::WindowText),
             QColor("#9A9A96"));

    // Switched elsewhere
    setOption("appearance", 1);
    QCOMPARE(canvasPixel(), QColor("#FFFFFF"));
    QCOMPARE(titleColor(), QColor("#151515"));
}

void SettingsWindowTests::actionOpensOneInstance()
{
    QAction *optionsAction = qvApp->getActionManager().getAction("options");
    QVERIFY(optionsAction);

    ActionManager::actionTriggered(optionsAction);
    QCOMPARE(settingsWindows().count(), 1);
    BomSettingsWindow *first = settingsWindows().constFirst();
    QVERIFY(first->isVisible());
    QVERIFY(!first->isModal());

    // Again: the same window comes forward
    ActionManager::actionTriggered(optionsAction);
    QCOMPARE(settingsWindows().count(), 1);
    QCOMPARE(settingsWindows().constFirst(), first);

    // The advanced dialog is a separate window, also only once
    openAdvanced(first);
    openAdvanced(first);
    int advancedCount = 0;
    const auto widgets = QApplication::topLevelWidgets();
    for (QWidget *widget : widgets)
        advancedCount += qobject_cast<QVOptionsDialog *>(widget) ? 1 : 0;
    QCOMPARE(advancedCount, 1);

    // Closed, it opens anew
    closeAll();
    QCOMPARE(settingsWindows().count(), 0);
    ActionManager::actionTriggered(optionsAction);
    QCOMPARE(settingsWindows().count(), 1);

    // Only menu bars' copies (the app's and each window's) go to the macOS application menu, by
    // role: the Korean "설정…" doesn't start with "Setting" as Qt's guess needs. The context menu
    // keeps its copy.
    const auto isInside = [](QObject *object, QObject *ancestor) {
        for (; object; object = object->parent()) {
            if (object == ancestor)
                return true;
        }
        return false;
    };
    auto &actionManager = qvApp->getActionManager();
    const auto appMenuBarClones =
            actionManager.getAllClonesOfAction("options", qvApp->getMenuBar());
    QVERIFY(!appMenuBarClones.isEmpty());
    for (QAction *clone : appMenuBarClones)
        QCOMPARE(clone->menuRole(), QAction::PreferencesRole);
    int windowMenuBarCount = 0;
    int otherCount = 0;
    const auto windowClones = actionManager.getAllClonesOfAction("options", window);
    for (QAction *clone : windowClones) {
        if (isInside(clone, window->menuBar())) {
            QCOMPARE(clone->menuRole(), QAction::PreferencesRole);
            ++windowMenuBarCount;
        } else {
            QCOMPARE(clone->menuRole(), QAction::TextHeuristicRole);
            ++otherCount;
        }
    }
    QCOMPARE(windowMenuBarCount, 1);
    // The context menu's Tools menu and the window's shortcut holder
    QCOMPARE(otherCount, 2);
}

void SettingsWindowTests::keyboardAndAccessibility()
{
    auto *settingsWindow = openSettings();
    QVERIFY(settingsWindow);

    // Tab goes top to bottom
    QList<QWidget *> order = { child<QComboBox>(settingsWindow, "appearanceBox"),
                               child<QComboBox>(settingsWindow, "sortBox"),
                               child<QCheckBox>(settingsWindow, "loopCheckbox"),
                               child<QCheckBox>(settingsWindow, "askDeleteCheckbox") };
#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
    order << child<QCheckBox>(settingsWindow, "updateCheckbox");
#endif
    order << child<QPushButton>(settingsWindow, "advancedButton");
    for (int i = 0; i < order.count(); ++i) {
        QVERIFY(order.at(i));
        QVERIFY(order.at(i)->focusPolicy() & Qt::TabFocus);
        if (i + 1 < order.count()) {
            QWidget *next = order.at(i)->nextInFocusChain();
            while (next && !(next->focusPolicy() & Qt::TabFocus))
                next = next->nextInFocusChain();
            QCOMPARE(next, order.at(i + 1));
        }
    }

    // Every control has a name for screen readers
    const QStringList names = { "Appearance",
                                "Photo Order",
                                "Go back to the first photo after the last",
                                "Ask before deleting",
                                "Tell me when a new version is out",
                                "Advanced Settings…" };
    for (QWidget *control : order) {
        QVERIFY2(!control->accessibleName().isEmpty(), control->objectName().toLatin1());
        QVERIFY(names.contains(control->accessibleName()));
    }

    // Return doesn't open the advanced dialog behind the user's back
    auto *advancedButton = child<QPushButton>(settingsWindow, "advancedButton");
    QVERIFY(!advancedButton->isDefault());
    QVERIFY(!advancedButton->autoDefault());

    // The title, subtitle and size come from the approved screen
    QCOMPARE(settingsWindow->windowTitle(), QString("Settings"));
    QCOMPARE(child<QLabel>(settingsWindow, "titleLabel")->text(), QString("Settings"));
    QCOMPARE(child<QLabel>(settingsWindow, "titleLabel")->font().pointSizeF(), 22.0);
    QCOMPARE(child<QLabel>(settingsWindow, "subtitleLabel")->text(),
             QString("Changes apply right away. Everything else is in Advanced Settings."));
    // 500 wide, unless the words need more (the offscreen platform has 96 dpi, macOS 72)
    QVERIFY(settingsWindow->width() >= 500);
    if (settingsWindow->layout()->sizeHint().width() <= 500)
        QCOMPARE(settingsWindow->width(), 500);
    QCOMPARE(settingsWindow->minimumSize(), settingsWindow->maximumSize());

    // Escape closes
    QPointer<BomSettingsWindow> guard(settingsWindow);
    QTest::keyClick(settingsWindow, Qt::Key_Escape);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(!guard);
}

void SettingsWindowTests::closeShortcutClosesFromAnyControl()
{
    // ⌘W on macOS, Ctrl+W (and Ctrl+F4 on Windows) elsewhere
    const QKeySequence close(QKeySequence::Close);
    QVERIFY(!close.isEmpty());

    for (const char *name : { "appearanceBox", "sortBox", "askDeleteCheckbox", "advancedButton" }) {
        auto *settingsWindow = openSettings();
        QVERIFY(settingsWindow);
        QPointer<BomSettingsWindow> guard(settingsWindow);
        QWidget *control = settingsWindow->findChild<QWidget *>(QLatin1String(name));
        QVERIFY(control);
        QTest::keySequence(control, close);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY2(!guard, name);
    }
}

void SettingsWindowTests::settingsShortcutFollowsPlatform()
{
    auto &shortcutManager = qvApp->getShortcutManager();
    const auto indexOf = [&shortcutManager](const QString &name) {
        const auto &shortcuts = shortcutManager.getShortcutsList();
        for (int i = 0; i < shortcuts.count(); ++i) {
            if (shortcuts.at(i).name == name)
                return i;
        }
        return -1;
    };
    const int settingsRow = indexOf("options");
    const int openRow = indexOf("open");
    QVERIFY(settingsRow >= 0);
    QVERIFY(openRow >= 0);
#ifdef Q_OS_MACOS
    // What Qt's native menu gives the item (QKeySequence::Preferences with the Cocoa platform;
    // the offscreen platform has no Mac key bindings)
    const QStringList preferencesKeys(QKeySequence(Qt::CTRL | Qt::Key_Comma).toString());
#else
    const QStringList preferencesKeys =
            ShortcutManager::keyBindingsToStringList(QKeySequence::Preferences);
#endif
    const QString customKeys = QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P).toString();
    const QStringList openKeys = shortcutManager.getShortcutsList().at(openRow).defaultShortcuts;

    // Saved by an older version, or by hand: a custom shortcut for Settings, and the Settings key
    // added to Open's
    {
        QSettings settings;
        settings.beginGroup("shortcuts");
        settings.setValue("options", QStringList(customKeys));
        settings.setValue("open", QStringList(openKeys) + preferencesKeys);
    }
    shortcutManager.updateShortcuts();
    const ShortcutManager::SShortcut settingsShortcut =
            shortcutManager.getShortcutsList().at(settingsRow);
    QAction *settingsAction = qvApp->getActionManager().getAction("options");

#ifdef Q_OS_MACOS
    // The application menu's Settings item keeps ⌘,: not editable, and no other shortcut gets it
    QVERIFY(!preferencesKeys.isEmpty());
    QVERIFY(!settingsShortcut.editable);
    QCOMPARE(settingsShortcut.shortcuts, preferencesKeys);
    QCOMPARE(settingsAction->shortcuts(),
             ShortcutManager::stringListToKeySequenceList(preferencesKeys));
    QCOMPARE(shortcutManager.getShortcutsList().at(openRow).shortcuts, openKeys);

    // In the advanced dialog it is listed, greyed, with no editor; another shortcut's editor
    // refuses ⌘, as Settings'
    auto *advanced = openAdvanced(openSettings());
    QVERIFY(advanced);
    auto *table = advanced->findChild<QTableWidget *>("shortcutsTable");
    QVERIFY(table);
    QCOMPARE(table->item(settingsRow, 0)->text(), settingsShortcut.readableName);
    QVERIFY(!(table->item(settingsRow, 0)->flags() & Qt::ItemIsEnabled));
    QVERIFY(!(table->item(settingsRow, 1)->flags() & Qt::ItemIsEnabled));
    QVERIFY(table->item(openRow, 1)->flags() & Qt::ItemIsEnabled);
    emit table->cellDoubleClicked(settingsRow, 1);
    QVERIFY(!advanced->findChild<QVShortcutDialog *>());
    emit table->cellDoubleClicked(openRow, 1);
    auto *editor = advanced->findChild<QVShortcutDialog *>();
    QVERIFY(editor);
    QCOMPARE(editor->shortcutAlreadyBound(QKeySequence(Qt::CTRL | Qt::Key_Comma), "open"),
             settingsShortcut.readableName);
    editor->reject();

    QAction *openAction = qvApp->getActionManager().getAction("open");

    // OK after changing something else rewrites no shortcut: Open's saved ⌘, stays saved, only not
    // in use, and the saved Settings shortcut is left alone
    child<QCheckBox>(advanced, "loopFoldersCheckbox")->click();
    pressOk(advanced);
    QCOMPARE(storedOption("loopfoldersenabled").toBool(), false);
    QCOMPARE(savedShortcut("open"), QStringList(openKeys) + preferencesKeys);
    QCOMPARE(savedShortcut("options"), QStringList(customKeys));
    QCOMPARE(openAction->shortcuts(), ShortcutManager::stringListToKeySequenceList(openKeys));
    QCOMPARE(settingsAction->shortcuts(),
             ShortcutManager::stringListToKeySequenceList(preferencesKeys));

    // Changing Open's shortcut in its editor saves what the editor shows, without ⌘,
    const QStringList editedOpenKeys(
            QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_O).toString());
    advanced = openAdvanced(openSettings());
    QVERIFY(advanced);
    QVERIFY(editShortcut(advanced, openRow, editedOpenKeys.join(", ")));
    pressOk(advanced);
    QCOMPARE(savedShortcut("open"), editedOpenKeys);
    QCOMPARE(savedShortcut("options"), QStringList(customKeys));
    QCOMPARE(openAction->shortcuts(), ShortcutManager::stringListToKeySequenceList(editedOpenKeys));

    // Restore Defaults edits every shortcut but the fixed one
    advanced = openAdvanced(openSettings());
    QVERIFY(advanced);
    QPushButton *restoreButton =
            advanced->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::RestoreDefaults);
    QVERIFY(restoreButton->isEnabled());
    restoreButton->click();
    pressOk(advanced);
    QCOMPARE(savedShortcut("open"), openKeys);
    QCOMPARE(savedShortcut("options"), QStringList(customKeys));
    QCOMPARE(settingsAction->shortcuts(),
             ShortcutManager::stringListToKeySequenceList(preferencesKeys));
#else
    // Elsewhere it stays the user's to change
    QVERIFY(settingsShortcut.editable);
    QCOMPARE(settingsShortcut.shortcuts, QStringList(customKeys));
    QCOMPARE(settingsAction->shortcuts(),
             ShortcutManager::stringListToKeySequenceList(QStringList(customKeys)));
    QCOMPARE(shortcutManager.getShortcutsList().at(openRow).shortcuts,
             QStringList(openKeys) + preferencesKeys);

    // and OK after changing something else rewrites no shortcut
    auto *advanced = openAdvanced(openSettings());
    QVERIFY(advanced);
    child<QCheckBox>(advanced, "loopFoldersCheckbox")->click();
    advanced->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    {
        QSettings settings;
        QCOMPARE(settings.value("shortcuts/open").toStringList(),
                 QStringList(openKeys) + preferencesKeys);
        QCOMPARE(settings.value("shortcuts/options").toStringList(), QStringList(customKeys));
    }
#endif

    {
        QSettings settings;
        settings.remove("shortcuts");
    }
    shortcutManager.updateShortcuts();
}

void SettingsWindowTests::shortcutEditorKeepsUnchangedShortcut()
{
    // Saved for Open: its own keys and ⌘, (on macOS Settings has ⌘,, so it isn't in use there)
    auto &shortcutManager = qvApp->getShortcutManager();
    const int openRow = shortcutRow("open");
    QVERIFY(openRow >= 0);
    const QStringList openKeys = shortcutManager.getShortcutsList().at(openRow).defaultShortcuts;
    const QStringList savedOpenKeys = QStringList(openKeys)
            << QKeySequence(Qt::CTRL | Qt::Key_Comma).toString();
    {
        QSettings settings;
        settings.setValue("shortcuts/open", savedOpenKeys);
    }
    shortcutManager.updateShortcuts();
    // What the editor shows
    const QStringList shownOpenKeys = shortcutManager.getShortcutsList().at(openRow).shortcuts;
#ifdef Q_OS_MACOS
    QCOMPARE(shownOpenKeys, openKeys);
#else
    QCOMPARE(shownOpenKeys, savedOpenKeys);
#endif
    auto *settingsWindow = openSettings();
    QVERIFY(settingsWindow);
    const auto applyButtonOf = [](QVOptionsDialog *advanced) {
        return advanced->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply);
    };

    // Confirming the editor without a change, then OK: nothing saved
    auto *advanced = openAdvanced(settingsWindow);
    QVERIFY(advanced);
    QVERIFY(editShortcut(advanced, openRow));
    QVERIFY(!applyButtonOf(advanced)->isEnabled());
    pressOk(advanced);
    QCOMPARE(savedShortcut("open"), savedOpenKeys);

    // Changing it and changing it back, then OK: nothing saved either
    const QString otherKey = QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_O).toString();
    advanced = openAdvanced(settingsWindow);
    QVERIFY(advanced);
    QVERIFY(editShortcut(advanced, openRow, otherKey));
    QVERIFY(applyButtonOf(advanced)->isEnabled());
    QVERIFY(editShortcut(advanced, openRow, shownOpenKeys.join(", ")));
    QVERIFY(!applyButtonOf(advanced)->isEnabled());
    pressOk(advanced);
    QCOMPARE(savedShortcut("open"), savedOpenKeys);

    // A real change is saved as the editor shows it (on macOS without ⌘,)
    advanced = openAdvanced(settingsWindow);
    QVERIFY(advanced);
    QVERIFY(editShortcut(advanced, openRow, otherKey));
    pressOk(advanced);
    QCOMPARE(savedShortcut("open"), QStringList(otherKey));

    // An older version stored no shortcut as one empty string: confirming it unchanged keeps it
    {
        QSettings settings;
        settings.setValue("shortcuts/open", QStringList(QString()));
    }
    shortcutManager.updateShortcuts();
    const QStringList storedEmpty = savedShortcut("open");
    QCOMPARE(storedEmpty, QStringList(QString()));
    advanced = openAdvanced(settingsWindow);
    QVERIFY(advanced);
    QVERIFY(editShortcut(advanced, openRow));
    QVERIFY(!applyButtonOf(advanced)->isEnabled());
    pressOk(advanced);
    QCOMPARE(savedShortcut("open"), storedEmpty);
}

void SettingsWindowTests::restoreDefaultsSeesSavedShortcut()
{
    // Open's saved shortcut isn't its default, though on macOS what is in use is
    auto &shortcutManager = qvApp->getShortcutManager();
    const int openRow = shortcutRow("open");
    QVERIFY(openRow >= 0);
    const QStringList openKeys = shortcutManager.getShortcutsList().at(openRow).defaultShortcuts;
    const QStringList savedOpenKeys = QStringList(openKeys)
            << QKeySequence(Qt::CTRL | Qt::Key_Comma).toString();
    {
        QSettings settings;
        settings.setValue("shortcuts/open", savedOpenKeys);
    }
    shortcutManager.updateShortcuts();
#ifdef Q_OS_MACOS
    QCOMPARE(shortcutManager.getShortcutsList().at(openRow).shortcuts, openKeys);
#endif

    // Restore Defaults is there to reset it
    auto *settingsWindow = openSettings();
    QVERIFY(settingsWindow);
    auto *advanced = openAdvanced(settingsWindow);
    QVERIFY(advanced);
    auto *buttonBox = advanced->findChild<QDialogButtonBox *>();
    QVERIFY(buttonBox->button(QDialogButtonBox::RestoreDefaults)->isEnabled());
    QVERIFY(!buttonBox->button(QDialogButtonBox::Apply)->isEnabled());
    buttonBox->button(QDialogButtonBox::RestoreDefaults)->click();
    QVERIFY(!buttonBox->button(QDialogButtonBox::RestoreDefaults)->isEnabled());
    QVERIFY(buttonBox->button(QDialogButtonBox::Apply)->isEnabled());
    pressOk(advanced);
    QCOMPARE(savedShortcut("open"), openKeys);

    // and nothing is left to reset next time
    advanced = openAdvanced(settingsWindow);
    QVERIFY(advanced);
    buttonBox = advanced->findChild<QDialogButtonBox *>();
    QVERIFY(!buttonBox->button(QDialogButtonBox::RestoreDefaults)->isEnabled());
    QVERIFY(!buttonBox->button(QDialogButtonBox::Apply)->isEnabled());
}

void SettingsWindowTests::appMenuSaysSettings()
{
#ifdef Q_OS_MACOS
    // Qt titles the application menu's settings item with its own "Preferences..."; Bom answers
    // with the action's words, as macOS names the item (Settings… from macOS 13)
    const bool settingsEra = QOperatingSystemVersion::current()
            >= QOperatingSystemVersion(QOperatingSystemVersion::MacOS, 13);
    const QString expected =
            (settingsEra ? QStringLiteral("Settings") : QStringLiteral("Preferences"))
            + QChar(0x2026);
    QCOMPARE(QCoreApplication::translate("MAC_APPLICATION_MENU", "Preferences..."), expected);
    QCOMPARE(QCoreApplication::translate("QMenuBar", "Preferences..."), expected);
    // The rest of the menu is left to the catalogs
    QCOMPARE(QCoreApplication::translate("MAC_APPLICATION_MENU", "Show All"), QString("Show All"));
#else
    QSKIP("The application menu is macOS only");
#endif
}

void SettingsWindowTests::renderShots()
{
    // For looking at the window: BOM_RENDER_DIR=<dir> BOM_RENDER_QM=<qview_ko.qm>
    const QString outDir = qEnvironmentVariable("BOM_RENDER_DIR");
    if (outDir.isEmpty())
        QSKIP("Set BOM_RENDER_DIR to render the window");
    QVERIFY(QDir().mkpath(outDir));

    for (const QString &language : { QStringLiteral("en"), QStringLiteral("ko") }) {
        QTranslator translator;
        if (language == QLatin1String("ko")) {
            QVERIFY(translator.load(qEnvironmentVariable("BOM_RENDER_QM")));
            QCoreApplication::installTranslator(&translator);
        }
        // Light and dark, and light with a stored sort mode that isn't one
        for (const int shot : { 0, 1, 2 }) {
            setOption("appearance", shot == 1 ? 2 : 1);
            setOption("sortmode", shot == 2 ? QVariant(9) : QVariant());
            auto *settingsWindow = openSettings();
            QVERIFY(settingsWindow);
            const qreal scale = 2;
            QImage image(settingsWindow->size() * scale, QImage::Format_ARGB32_Premultiplied);
            image.setDevicePixelRatio(scale);
            image.fill(Qt::transparent);
            settingsWindow->render(&image);
            const char *names[] = { "light", "dark", "light-unknown-order" };
            const QString path =
                    QStringLiteral("%1/settings-%2-%3.png").arg(outDir, language, names[shot]);
            QVERIFY(image.save(path));
            qInfo() << "Rendered" << path << settingsWindow->size();
            closeAll();
        }
        QCoreApplication::removeTranslator(&translator);
    }
}

int main(int argc, char *argv[])
{
    // Settings go to a temporary INI file, never to the app's real settings
    QTemporaryDir settingsDir;
    if (!settingsDir.isValid())
        return 1;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());

    QVApplication app(argc, argv);
    SettingsWindowTests settingsWindowTests;
    return QTest::qExec(&settingsWindowTests, argc, argv);
}

#include "tst_settingswindowtests.moc"
