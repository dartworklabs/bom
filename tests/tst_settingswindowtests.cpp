#include <QtTest>

#include "bomcontrols.h"
#include "bomsettingswindow.h"
#include "bomtheme.h"
#include "qvapplication.h"
#include "qvoptionsdialog.h"
#include "qvshortcutdialog.h"

#include <QAccessible>
#include <QCheckBox>
#include <QColorDialog>
#include <QScrollArea>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLayout>
#include <QOperatingSystemVersion>
#include <QPushButton>
#include <QSettings>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTranslator>

// The simple Settings window (spec §6.6, the owner's candidate A): five settings that apply at
// once, on grouped cards, and the advanced dialog behind it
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
    void popupValuesNeverElided();
    void switchRowsToggleOnClickAndSpace();
    void advancedSidebarKeyboard();
    void keyCapsShowSavedShortcut();
    void popupsOpenTheNativeList();
    void backgroundSwatchByKeyboard();
    void everyPageFitsAtTheSmallestSize();
    void smallestSizeFollowsFontChanges_data();
    void smallestSizeFollowsFontChanges();
    void unknownAdvancedValuesKept_data();
    void unknownAdvancedValuesKept();
    void longShortcutsStayReadable();
    void shortcutsSavedElsewhereShow();
    void scrollingBehaviorFromStoredValue();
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

    // What choosing an entry in a combo box's list does: in Qt's own list, and in Qt 5's native
    // macOS menu, which lets an entry that can't be picked be chosen too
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

    // Loads Bom's Korean catalog, built with the tests or named by BOM_RENDER_QM
    static bool loadKorean(QTranslator &translator);

    // The values of a popup that wouldn't fit where it draws its value
    static QStringList elidedValues(const BomPopup *popup);

    // Where a popup's painted value is, from its left to its right inked pixel, in the popup's
    // coordinates at any scale (none: invalid)
    static QPair<int, int> paintedValueSpan(BomPopup *popup);

    // What is wrong with how a popup paints its value: empty if it is all there, ending at the
    // right of where values go
    static QString paintedValueProblem(BomPopup *popup);

    // How many pixels of a grabbed image inside a rectangle (in the grabbed widget's coordinates)
    // are dark, as text in ink is
    static int darkPixels(const QImage &image, const QRectF &rect);

    // What doesn't fit in its page, the first found, when the advanced dialog is at its smallest:
    // a control sticking out of its page's view, or a popup's value not painted in full
    static QString overflowAtTheSmallestSize(QVOptionsDialog *advanced, const QString &language);

    // The languages the windows are checked in: English, and Korean if the catalog was built
    // (failing if it was but doesn't load)
    static QStringList languages();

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

bool SettingsWindowTests::loadKorean(QTranslator &translator)
{
    QString catalog = qEnvironmentVariable("BOM_RENDER_QM");
#ifdef KO_CATALOG_QM
    if (catalog.isEmpty())
        catalog = QStringLiteral(KO_CATALOG_QM);
#endif
    return !catalog.isEmpty() && translator.load(catalog);
}

QStringList SettingsWindowTests::elidedValues(const BomPopup *popup)
{
    // As the popup draws its value
    QStringList elided;
    const QFontMetrics metrics(popup->font());
    const int width = popup->valueRect().width();
    for (int i = 0; i < popup->count(); ++i) {
        const QString text = popup->itemText(i);
        if (metrics.elidedText(text, Qt::ElideRight, width) != text)
            elided << text;
    }
    return elided;
}

QPair<int, int> SettingsWindowTests::paintedValueSpan(BomPopup *popup)
{
    // The value is muted text right of the popup's left padding and left of its chevrons. The
    // image has the screen's pixels, so the value's columns are found there and given back in the
    // popup's own.
    const QImage image = popup->grab().toImage();
    const qreal ratio = image.devicePixelRatio();
    const QRect value = popup->valueRect();
    const int lastColumn = qMin(image.width() - 1, qCeil((value.right() + 2) * ratio) - 1);
    int left = -1;
    int right = -1;
    for (int x = 0; x <= lastColumn; ++x) {
        for (int y = 0; y < image.height(); ++y) {
            const QColor colour = image.pixelColor(x, y);
            if (colour.alpha() > 40 && colour.lightness() < 200) {
                if (left < 0)
                    left = x;
                right = x;
                break;
            }
        }
    }
    if (left < 0)
        return { -1, -1 };
    return { qFloor(left / ratio), qFloor(right / ratio) };
}

QString SettingsWindowTests::paintedValueProblem(BomPopup *popup)
{
    // The whole value right-aligned where values go: its ink from where the font puts the first
    // glyph's to the last one's (which the value's edge may clip), give or take the pixels
    // anti-aliasing and rounding take at any scale, and nothing left of where values go
    const QString text = popup->currentText();
    const QPair<int, int> span = paintedValueSpan(popup);
    const QRect value = popup->valueRect();
    const QFontMetricsF metrics(popup->font());
    const qreal start = value.right() + 1 - metrics.horizontalAdvance(text);
    const QRectF ink = metrics.tightBoundingRect(text);
    const qreal inkLeft = start + ink.left();
    const qreal inkRight = qMin<qreal>(start + ink.right(), value.right());
    if (span.first < 0)
        return QStringLiteral("%1: \"%2\" not painted").arg(popup->objectName(), text);
    if (span.first < value.left() - 1 || span.first > inkLeft + 3 || span.second < inkRight - 3) {
        return QStringLiteral("%1: \"%2\" painted at %3..%4, its ink is at %5..%6, values at "
                              "%7..%8")
                .arg(popup->objectName(), text)
                .arg(span.first)
                .arg(span.second)
                .arg(inkLeft)
                .arg(inkRight)
                .arg(value.left())
                .arg(value.right());
    }
    return QString();
}

int SettingsWindowTests::darkPixels(const QImage &image, const QRectF &rect)
{
    int dark = 0;
    const qreal ratio = image.devicePixelRatio();
    const QRect inside = QRectF(rect.topLeft() * ratio, rect.size() * ratio)
                                 .toAlignedRect()
                                 .intersected(image.rect());
    for (int y = inside.top(); y <= inside.bottom(); ++y) {
        for (int x = inside.left(); x <= inside.right(); ++x) {
            const QColor colour = image.pixelColor(x, y);
            dark += colour.alpha() > 40 && colour.lightness() < 120 ? 1 : 0;
        }
    }
    return dark;
}

QString SettingsWindowTests::overflowAtTheSmallestSize(QVOptionsDialog *advanced,
                                                       const QString &language)
{
    advanced->resize(advanced->minimumSize());
    if (advanced->size() != advanced->minimumSize())
        return QStringLiteral("%1: not at the smallest size").arg(language);
    auto *sidebar = advanced->findChild<BomSidebar *>("categoryList");
    auto *pages = advanced->findChild<QStackedWidget *>("stackedWidget");
    for (int page = 0; page < pages->count(); ++page) {
        sidebar->setCurrentRow(page);
        QCoreApplication::processEvents();
        advanced->layout()->activate();
        QWidget *pageWidget = pages->currentWidget();
        const auto *area = qobject_cast<QScrollArea *>(pageWidget);
        QWidget *view = area ? area->viewport() : pageWidget;
        if (view->width() <= 0)
            return QStringLiteral("%1: page %2 has no width").arg(language).arg(page);
        const auto controls = pageWidget->findChildren<QWidget *>();
        for (QWidget *control : controls) {
            if (!control->isVisibleTo(advanced) || control == view
                || !(qobject_cast<QLabel *>(control) || qobject_cast<QAbstractButton *>(control)
                     || qobject_cast<QComboBox *>(control)
                     || qobject_cast<QAbstractSpinBox *>(control)
                     || qobject_cast<QTableWidget *>(control)))
                continue;
            const QPoint topLeft = control->mapTo(view, QPoint(0, 0));
            if (topLeft.x() < 0 || topLeft.x() + control->width() > view->width()) {
                return QStringLiteral("%1: page %2, %3 at %4..%5, view %6")
                        .arg(language)
                        .arg(page)
                        .arg(control->objectName())
                        .arg(topLeft.x())
                        .arg(topLeft.x() + control->width())
                        .arg(view->width());
            }
            // and the popups' values show in full
            if (auto *popup = qobject_cast<BomPopup *>(control)) {
                const QString problem = paintedValueProblem(popup);
                if (!problem.isEmpty())
                    return language + QStringLiteral(": ") + problem;
            }
        }
    }
    return QString();
}

QStringList SettingsWindowTests::languages()
{
    QStringList list = { QStringLiteral("en") };
#ifdef KO_CATALOG_QM
    list << QStringLiteral("ko");
#else
    qWarning() << "Built without lrelease: checked in English only";
#endif
    return list;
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

    // Today's defaults: loop on, ask off (deleting has Undo instead), update notifications on
    {
        auto *settingsWindow = openSettings();
        QVERIFY(settingsWindow);
        QCOMPARE(child<QCheckBox>(settingsWindow, "loopCheckbox")->isChecked(), true);
        QCOMPARE(child<QCheckBox>(settingsWindow, "askDeleteCheckbox")->isChecked(), false);
#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
        QCOMPARE(child<QCheckBox>(settingsWindow, "updateCheckbox")->isChecked(), true);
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
    QCOMPARE(settingsManager.getBool(SettingsManager::Setting::AskDelete), true);
    QCOMPARE(storedOption("askdelete").toBool(), true);
    askDeleteCheckbox->click();
    QCOMPARE(settingsManager.getBool(SettingsManager::Setting::AskDelete), false);

#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
    auto *updateCheckbox = child<QCheckBox>(settingsWindow, "updateCheckbox");
    updateCheckbox->click();
    QCOMPARE(settingsManager.getBool(SettingsManager::Setting::UpdateNotifications), false);
    QCOMPARE(storedOption("updatenotifications").toBool(), false);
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
    setOption("askdelete", true);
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
    setOption("askdelete", true);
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

    // At the point given in the window's coordinates, at any scale
    const auto pixel = [settingsWindow](const QPoint &point) {
        const QImage image = settingsWindow->grab().toImage();
        return image.pixelColor((QPointF(point) * image.devicePixelRatio()).toPoint());
    };
    // The margin around the cards is plain canvas; inside the first card, left of its label, is
    // the card's well
    auto *choicesCard = child<BomCard>(settingsWindow, "choicesCard");
    QVERIFY(choicesCard);
    const QPoint canvasPoint(4, 4);
    const QPoint wellPoint = choicesCard->geometry().topLeft() + QPoint(6, 20);
    const auto labelColor = [settingsWindow] {
        return child<QLabel>(settingsWindow, "appearanceLabel")
                ->palette()
                .color(QPalette::WindowText);
    };
    const auto captionColor = [settingsWindow] {
        return child<QLabel>(settingsWindow, "captionLabel")->palette().color(QPalette::WindowText);
    };
    QCOMPARE(pixel(canvasPoint), QColor("#FFFFFF"));
    QCOMPARE(pixel(wellPoint), QColor("#F7F7F6"));
    QCOMPARE(labelColor(), QColor("#151515"));
    QCOMPARE(captionColor(), QColor("#858582"));

    // Switched in this window
    pick(child<QComboBox>(settingsWindow, "appearanceBox"), 2);
    QCoreApplication::processEvents();
    QCOMPARE(pixel(canvasPoint), QColor("#161616"));
    QCOMPARE(pixel(wellPoint), QColor("#1E1E1E"));
    QCOMPARE(labelColor(), QColor("#F2F2F0"));
    QCOMPARE(captionColor(), QColor("#9A9A96"));

    // Switched elsewhere
    setOption("appearance", 1);
    QCOMPARE(pixel(canvasPoint), QColor("#FFFFFF"));
    QCOMPARE(pixel(wellPoint), QColor("#F7F7F6"));
    QCOMPARE(labelColor(), QColor("#151515"));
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
    // The window's shortcut holder (the right-click menus have no Tools menu)
    QCOMPARE(otherCount, 1);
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
            // As Tab does, past what doesn't take it and what the window doesn't show (the default
            // app row where Bom can't be or already is the default app)
            QWidget *next = order.at(i)->nextInFocusChain();
            while (next
                   && (!(next->focusPolicy() & Qt::TabFocus) || !next->isVisibleTo(settingsWindow)))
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

    // The approved screen (candidate A): the title bar names the window and nothing inside repeats
    // it; three cards of 40-high rows; the caption under them at 12 pt
    QCOMPARE(settingsWindow->windowTitle(), QString("Settings"));
    QVERIFY(!settingsWindow->findChild<QLabel *>("titleLabel"));
    // (the default app card shows only where Bom can be and isn't the default photo viewer)
    int cards = 0;
    for (const BomCard *card : settingsWindow->findChildren<BomCard *>())
        cards += card->isVisibleTo(settingsWindow) ? 1 : 0;
    QCOMPARE(cards, 2);
    for (QWidget *control : order) {
        // Popups sit in rows; switches and the advanced row are rows
        QWidget *row = qobject_cast<BomPopup *>(control) ? control->parentWidget() : control;
        QCOMPARE(row->height(), BomControls::RowHeight);
    }
    QCOMPARE(child<QLabel>(settingsWindow, "appearanceLabel")->font().pointSizeF(), 13.0);
    auto *caption = child<QLabel>(settingsWindow, "captionLabel");
    QCOMPARE(caption->text(),
             QString("Changes apply right away. Everything else is in Advanced Settings."));
    QCOMPARE(caption->font().pointSizeF(), 12.0);
    QVERIFY(caption->geometry().top() > advancedButton->geometry().bottom());
    // The popups' values and the switches end the same distance from their cards' right edge
    auto *appearanceBox = child<BomPopup>(settingsWindow, "appearanceBox");
    auto *loopCheckbox = child<BomSwitch>(settingsWindow, "loopCheckbox");
    const int popupEnd = appearanceBox->parentWidget()->width() - appearanceBox->geometry().right();
    const int switchEnd = loopCheckbox->width() - loopCheckbox->trackRect().right();
    QVERIFY(qAbs(popupEnd - switchEnd) <= 10);
    // 500 wide, unless the words need more (the offscreen platform has 96 dpi, macOS 72)
    QVERIFY(settingsWindow->width() >= 500);
    if (settingsWindow->layout()->minimumSize().width() <= 500)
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

void SettingsWindowTests::popupValuesNeverElided()
{
    // Every value of every popup, in English and Korean, fits where the popup draws it at the
    // window's size: the real-app capture of the first build cut "시스템 설정 따르기" short
    const QStringList checkedLanguages = languages();
    for (const QString &language : checkedLanguages) {
        QTranslator translator;
        if (language == QLatin1String("ko")) {
            QVERIFY(loadKorean(translator));
            QCoreApplication::installTranslator(&translator);
        }
        // With each name a stored sort mode from elsewhere shows as, too
        for (const QVariant &sortMode : { QVariant(), QVariant(4), QVariant(5), QVariant(9) }) {
            setOption("sortmode", sortMode);
            auto *settingsWindow = openSettings();
            QVERIFY(settingsWindow);
            settingsWindow->layout()->activate();
            const auto popups = settingsWindow->findChildren<BomPopup *>();
            QCOMPARE(popups.count(), 2);
            for (BomPopup *popup : popups) {
                QVERIFY2(elidedValues(popup).isEmpty(),
                         qPrintable(language + ": " + elidedValues(popup).join(", ")));
                QVERIFY(popup->isVisibleTo(settingsWindow));
                // Inside its window
                const QRect inWindow(popup->mapTo(settingsWindow, QPoint(0, 0)), popup->size());
                QVERIFY(settingsWindow->rect().contains(inWindow));
                // and as painted: the whole value, ending at the right of where values go
                const QString problem = paintedValueProblem(popup);
                QVERIFY2(problem.isEmpty(), qPrintable(language + ": " + problem));
            }
            closeAll();
        }
        auto *advanced = openAdvanced(openSettings());
        QVERIFY(advanced);
        const auto advancedPopups = advanced->findChildren<BomPopup *>();
        QVERIFY(advancedPopups.count() >= 8);
        auto *pages = advanced->findChild<QStackedWidget *>("stackedWidget");
        for (int page = 0; page < pages->count(); ++page) {
            pages->setCurrentIndex(page);
            QCoreApplication::processEvents();
            for (BomPopup *popup : advancedPopups) {
                if (!popup->isVisibleTo(advanced))
                    continue;
                QVERIFY2(elidedValues(popup).isEmpty(),
                         qPrintable(language + ": " + elidedValues(popup).join(", ")));
                // Each value as painted, shown without changing a setting
                const QSignalBlocker blocker(popup);
                const int shown = popup->currentIndex();
                for (int i = 0; i < popup->count(); ++i) {
                    popup->setCurrentIndex(i);
                    const QString problem = paintedValueProblem(popup);
                    QVERIFY2(problem.isEmpty(), qPrintable(language + ": " + problem));
                }
                popup->setCurrentIndex(shown);
            }
        }
        closeAll();
        QCoreApplication::removeTranslator(&translator);
    }
    setOption("sortmode", QVariant());
}

void SettingsWindowTests::switchRowsToggleOnClickAndSpace()
{
    auto *settingsWindow = openSettings();
    QVERIFY(settingsWindow);
    auto *loopCheckbox = child<BomSwitch>(settingsWindow, "loopCheckbox");
    QVERIFY(loopCheckbox);
    QVERIFY(loopCheckbox->isChecked());
    // A switch is the whole row: as wide as its card
    QCOMPARE(loopCheckbox->width(), loopCheckbox->parentWidget()->width());

    // A click on the row's words, far from the switch, flips it and saves at once
    const QPoint onWords(BomControls::RowInset + 4, loopCheckbox->height() / 2);
    QVERIFY(!loopCheckbox->trackRect().contains(onWords));
    QTest::mouseClick(loopCheckbox, Qt::LeftButton, Qt::NoModifier, onWords);
    QVERIFY(!loopCheckbox->isChecked());
    QCOMPARE(storedOption("loopfoldersenabled").toBool(), false);

    // Space flips it back
    loopCheckbox->setFocus(Qt::TabFocusReason);
    QTest::keyClick(loopCheckbox, Qt::Key_Space);
    QVERIFY(loopCheckbox->isChecked());
    QCOMPARE(storedOption("loopfoldersenabled").toBool(), true);

    // In Advanced Settings too
    auto *advanced = openAdvanced(settingsWindow);
    QVERIFY(advanced);
    auto *sidebar = advanced->findChild<BomSidebar *>("categoryList");
    sidebar->setCurrentRow(1);
    auto *filtering = child<BomSwitch>(advanced, "filteringCheckbox");
    QVERIFY(filtering->isChecked());
    QTest::mouseClick(filtering, Qt::LeftButton, Qt::NoModifier, onWords);
    QVERIFY(!filtering->isChecked());
    filtering->setFocus(Qt::TabFocusReason);
    QTest::keyClick(filtering, Qt::Key_Space);
    QVERIFY(filtering->isChecked());

    // The background colour's row has its own label and a lone switch; a click on the label
    // flips the switch
    sidebar->setCurrentRow(0);
    auto *bgColorCheckbox = child<BomSwitch>(advanced, "bgColorCheckbox");
    auto *bgColorLabel = child<QLabel>(advanced, "bgColorLabel");
    const bool wasChecked = bgColorCheckbox->isChecked();
    QTest::mouseClick(bgColorLabel, Qt::LeftButton, Qt::NoModifier, QPoint(2, 2));
    QCOMPARE(bgColorCheckbox->isChecked(), !wasChecked);
    QVERIFY(child<QPushButton>(advanced, "bgColorButton")->isEnabled() == !wasChecked);
    QCOMPARE(bgColorCheckbox->accessibleName(), bgColorLabel->text());

    // A choice row is picked by a click anywhere on it; it shows a check, not a radio dot
    auto *minimal = child<BomChoiceRow>(advanced, "titlebarRadioButton1");
    auto *verbose = child<BomChoiceRow>(advanced, "titlebarRadioButton3");
    QVERIFY(minimal->isChecked());
    QTest::mouseClick(verbose, Qt::LeftButton, Qt::NoModifier, onWords);
    QVERIFY(verbose->isChecked());
    QVERIFY(!minimal->isChecked());
}

void SettingsWindowTests::advancedSidebarKeyboard()
{
    auto *advanced = openAdvanced(openSettings());
    QVERIFY(advanced);
    auto *sidebar = advanced->findChild<BomSidebar *>("categoryList");
    auto *pages = advanced->findChild<QStackedWidget *>("stackedWidget");
    QVERIFY(sidebar);
    QVERIFY(pages);
    QCOMPARE(sidebar->width(), int(BomSidebar::Width));
    QVERIFY(sidebar->focusPolicy() & Qt::TabFocus);

    // Arrows move between the pages
    sidebar->setCurrentRow(0);
    sidebar->setFocus(Qt::TabFocusReason);
    QCOMPARE(pages->currentIndex(), 0);
    for (const int expected : { 1, 2, 3, 3 }) {
        QTest::keyClick(sidebar, Qt::Key_Down);
        QCOMPARE(sidebar->currentRow(), expected);
        QCOMPARE(pages->currentIndex(), expected);
    }
    QTest::keyClick(sidebar, Qt::Key_Up);
    QCOMPARE(pages->currentIndex(), 2);

    // Screen readers find a list of named pages
    const QStringList names = { "Window", "Image", "Miscellaneous", "Shortcuts" };
    QAccessibleInterface *list = QAccessible::queryAccessibleInterface(sidebar);
    QVERIFY(list);
    QCOMPARE(list->role(), QAccessible::List);
    QCOMPARE(list->childCount(), names.count());
    for (int i = 0; i < names.count(); ++i) {
        QAccessibleInterface *item = list->child(i);
        QVERIFY(item);
        QCOMPARE(item->role(), QAccessible::ListItem);
        QCOMPARE(item->text(QAccessible::Name), names.at(i));
    }

    // Each page has its title; a switch is a checkable button with a name and a state; a choice
    // is a radio button
    QCOMPARE(child<QLabel>(advanced, "imagePageTitle")->text(), QString("Image"));
    QCOMPARE(child<QLabel>(advanced, "imagePageTitle")->font().pointSizeF(), 17.0);
    QCOMPARE(child<QLabel>(advanced, "scalingHeading")->text(), QString("Scaling"));
    QCOMPARE(child<QLabel>(advanced, "scalingHeading")->font().pointSizeF(), 12.0);
    auto *filtering = child<BomSwitch>(advanced, "filteringCheckbox");
    QAccessibleInterface *switchInterface = QAccessible::queryAccessibleInterface(filtering);
    QVERIFY(switchInterface);
    QCOMPARE(switchInterface->role(), QAccessible::CheckBox);
    QCOMPARE(switchInterface->text(QAccessible::Name), QString("Bilinear filtering"));
    QVERIFY(switchInterface->state().checkable);
    QCOMPARE(bool(switchInterface->state().checked), filtering->isChecked());
    QAccessibleInterface *choice = QAccessible::queryAccessibleInterface(
            child<BomChoiceRow>(advanced, "titlebarRadioButton0"));
    QCOMPARE(choice->role(), QAccessible::RadioButton);
    QCOMPARE(choice->text(QAccessible::Name), QString("Basic"));

    // Labels have no colons or mnemonics
    const auto labels = advanced->findChildren<QLabel *>();
    for (const QLabel *label : labels) {
        QVERIFY2(!label->text().endsWith(u':'), qPrintable(label->text()));
        QVERIFY2(!label->text().contains(u'&'), qPrintable(label->text()));
    }
    const auto buttons = advanced->findChildren<QAbstractButton *>();
    for (const QAbstractButton *button : buttons)
        QVERIFY2(!button->text().contains(u'&'), qPrintable(button->text()));
}

void SettingsWindowTests::keyCapsShowSavedShortcut()
{
    auto &shortcutManager = qvApp->getShortcutManager();
    const int openRow = shortcutRow("open");
    const int folderRow = shortcutRow("opencontainingfolder");
    QVERIFY(openRow >= 0);
    QVERIFY(folderRow >= 0);
    const QStringList saved = { QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_O).toString(),
                                QKeySequence(Qt::Key_F7).toString() };
    {
        QSettings settings;
        settings.setValue("shortcuts/open", saved);
        settings.setValue("shortcuts/opencontainingfolder", QStringList());
    }
    shortcutManager.updateShortcuts();

    auto *advanced = openAdvanced(openSettings());
    QVERIFY(advanced);
    auto *table = advanced->findChild<QTableWidget *>("shortcutsTable");
    QVERIFY(qobject_cast<BomKeyCapDelegate *>(table->itemDelegate()));
    QVERIFY(table->horizontalHeader()->isHidden());
    QCOMPARE(table->rowHeight(openRow), int(BomKeyCapDelegate::RowHeight));

    // One cap for each saved sequence, as the platform writes it
    QStringList expected;
    for (const QString &sequence : saved)
        expected << QKeySequence::fromString(sequence).toString(QKeySequence::NativeText);
    QCOMPARE(BomKeyCapDelegate::keyCaps(table->model()->index(openRow, 1)), expected);
    QCOMPARE(table->item(openRow, 0)->text(),
             shortcutManager.getShortcutsList().at(openRow).readableName);
    // None for a shortcut without keys
    QVERIFY(BomKeyCapDelegate::keyCaps(table->model()->index(folderRow, 1)).isEmpty());

    // An edit shows at once
    const QString edited = QKeySequence(Qt::Key_F8).toString();
    QVERIFY(editShortcut(advanced, openRow, edited));
    QCOMPARE(BomKeyCapDelegate::keyCaps(table->model()->index(openRow, 1)),
             QStringList(QKeySequence::fromString(edited).toString(QKeySequence::NativeText)));

    // The keyboard opens the editor too
    table->setFocus(Qt::TabFocusReason);
    table->setCurrentCell(openRow, 0);
    QTest::keyClick(table, Qt::Key_Return);
    auto *editor = advanced->findChild<QVShortcutDialog *>();
    QVERIFY(editor);
    editor->reject();

    // The caps are painted with their keys on them
    advanced->findChild<BomSidebar *>("categoryList")->setCurrentRow(3);
    table->clearSelection();
    table->scrollToItem(table->item(openRow, 1));
    QCoreApplication::processEvents();
    const QImage painted = table->viewport()->grab().toImage();
    const QModelIndex keys = table->model()->index(openRow, 1);
    const QVector<QRectF> caps =
            BomKeyCapDelegate::capRects(table->visualRect(keys), BomKeyCapDelegate::keyCaps(keys));
    QCOMPARE(caps.count(), 1);
    QVERIFY(darkPixels(painted, caps.constFirst().toRect().adjusted(4, 4, -4, -4)) > 4);
}

void SettingsWindowTests::popupsOpenTheNativeList()
{
    // On macOS every popup opens the system's own menu (the closed popup stays Bom's); elsewhere
    // the platform style decides
    auto *settingsWindow = openSettings();
    auto *advanced = openAdvanced(settingsWindow);
    QVERIFY(advanced);
    QList<BomPopup *> popups = settingsWindow->findChildren<BomPopup *>();
    popups << advanced->findChildren<BomPopup *>();
    QVERIFY(popups.count() >= 10);
    const QList<BomPopup *> allPopups = popups;
    for (BomPopup *popup : allPopups) {
        QStyleOptionComboBox option;
        option.initFrom(popup);
        option.editable = false;
#ifdef Q_OS_MACOS
        QVERIFY(popup->style()->styleHint(QStyle::SH_ComboBox_UseNativePopup, &option, popup));
        QVERIFY(popup->style()->styleHint(QStyle::SH_ComboBox_Popup, &option, popup));
        // and with the item delegate QComboBox requires for it
        QCOMPARE(QByteArray(popup->view()->itemDelegate()->metaObject()->className()),
                 QByteArray("QComboMenuDelegate"));
#else
        QCOMPARE(popup->style()->styleHint(QStyle::SH_ComboBox_UseNativePopup, &option, popup),
                 QApplication::style()->styleHint(QStyle::SH_ComboBox_UseNativePopup, &option,
                                                  popup));
#endif
    }
}

void SettingsWindowTests::backgroundSwatchByKeyboard()
{
    auto *advanced = openAdvanced(openSettings());
    QVERIFY(advanced);
    advanced->findChild<BomSidebar *>("categoryList")->setCurrentRow(0);
    auto *swatch = child<QPushButton>(advanced, "bgColorButton");
    auto *bgSwitch = child<BomSwitch>(advanced, "bgColorCheckbox");
    QVERIFY(swatch->isEnabled());

    // A tab stop, before its switch, named as its row
    QVERIFY(swatch->focusPolicy() & Qt::TabFocus);
    QWidget *next = swatch->nextInFocusChain();
    while (next && !(next->focusPolicy() & Qt::TabFocus))
        next = next->nextInFocusChain();
    QCOMPARE(next, static_cast<QWidget *>(bgSwitch));
    QCOMPARE(swatch->accessibleName(), child<QLabel>(advanced, "bgColorLabel")->text());
    QCOMPARE(swatch->accessibleDescription(), swatch->text());

    // Space and Return open the colour picker
    for (const Qt::Key key : { Qt::Key_Space, Qt::Key_Return }) {
        swatch->setFocus(Qt::TabFocusReason);
        QTest::keyClick(swatch, key);
        QPointer<QColorDialog> picker = advanced->findChild<QColorDialog *>();
        QVERIFY2(picker && picker->isVisible(), key == Qt::Key_Space ? "Space" : "Return");
        picker->reject();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        delete picker;
    }
}

void SettingsWindowTests::everyPageFitsAtTheSmallestSize()
{
    // At the smallest size the window allows, in English and Korean, every control of every page
    // lies within the page's view (rows don't scroll sideways)
    const QStringList checkedLanguages = languages();
    for (const QString &language : checkedLanguages) {
        QTranslator translator;
        if (language == QLatin1String("ko")) {
            QVERIFY(loadKorean(translator));
            QCoreApplication::installTranslator(&translator);
        }
        auto *advanced = openAdvanced(openSettings());
        QVERIFY(advanced);
        QVERIFY(advanced->minimumWidth() >= 640);
        const QString overflow = overflowAtTheSmallestSize(advanced, language);
        QVERIFY2(overflow.isEmpty(), qPrintable(overflow));
        closeAll();
        QCoreApplication::removeTranslator(&translator);
    }
}

void SettingsWindowTests::smallestSizeFollowsFontChanges_data()
{
    QTest::addColumn<bool>("applicationFont");
    QTest::newRow("dialog font") << false;
    QTest::newRow("application font") << true;
}

void SettingsWindowTests::smallestSizeFollowsFontChanges()
{
    QFETCH(bool, applicationFont);

    // Larger text on the pages, then the dialog hears of a font change: its smallest size grows
    // so that every page still fits
    auto *advanced = openAdvanced(openSettings());
    QVERIFY(advanced);
    const int before = advanced->minimumWidth();
    auto *pages = advanced->findChild<QStackedWidget *>("stackedWidget");
    pages->setFont(BomTheme::font(26, 400));
    if (applicationFont) {
        QEvent change(QEvent::ApplicationFontChange);
        QCoreApplication::sendEvent(advanced, &change);
    } else {
        QFont dialogFont = advanced->font();
        dialogFont.setPointSizeF(dialogFont.pointSizeF() + 4);
        advanced->setFont(dialogFont);
    }
    QCoreApplication::processEvents();
    QVERIFY(advanced->minimumWidth() > before);
    const QString overflow = overflowAtTheSmallestSize(advanced, QStringLiteral("26 pt"));
    QVERIFY2(overflow.isEmpty(), qPrintable(overflow));

    // and shrinks back with it
    pages->setFont(BomTheme::font(13, 400, -0.005));
    QEvent change(QEvent::ApplicationFontChange);
    QCoreApplication::sendEvent(advanced, &change);
    QCoreApplication::processEvents();
    QCOMPARE(advanced->minimumWidth(), before);
}

void SettingsWindowTests::unknownAdvancedValuesKept_data()
{
    QTest::addColumn<QString>("key");
    QTest::addColumn<QString>("control");
    QTest::addColumn<QVariant>("stored");
    struct Row
    {
        const char *key;
        const char *control;
    };
    const Row rows[] = { { "windowresizemode", "windowResizeComboBox" },
                         { "scrollzoom", "scrollZoomsComboBox" },
                         { "cropmode", "cropModeComboBox" },
                         { "colorspaceconversion", "colorSpaceConversionComboBox" },
                         { "sortmode", "sortComboBox" },
                         { "preloadingmode", "preloadingComboBox" },
                         { "slideshowreversed", "slideshowDirectionComboBox" },
                         { "afterdelete", "afterDeletionComboBox" },
                         { "titlebarmode", "titlebarRadioButton" },
                         { "sortdescending", "descendingRadioButton" } };
    for (const Row &row : rows) {
        QTest::addRow("%s 17", row.key) << row.key << row.control << QVariant(17);
        QTest::addRow("%s -1", row.key) << row.key << row.control << QVariant(-1);
    }
    QTest::addRow("language xx") << "language"
                                 << "langComboBox" << QVariant(QStringLiteral("xx"));
}

void SettingsWindowTests::unknownAdvancedValuesKept()
{
    QFETCH(QString, key);
    QFETCH(QString, control);
    QFETCH(QVariant, stored);

    // A stored value that is none of the choices opens fine, shows as such, and stays stored
    setOption(key, stored);
    auto *advanced = openAdvanced(openSettings());
    QVERIFY(advanced);
    if (auto *popup = advanced->findChild<BomPopup *>(control)) {
        QCOMPARE(popup->currentText(), QString("Unknown"));
        auto *model = qobject_cast<QStandardItemModel *>(popup->model());
        QVERIFY(!model->item(popup->currentIndex())->isEnabled());
        // On its page, it shows in full
        auto *pages = advanced->findChild<QStackedWidget *>("stackedWidget");
        for (int page = 0; page < pages->count(); ++page) {
            if (pages->widget(page)->isAncestorOf(popup))
                advanced->findChild<BomSidebar *>("categoryList")->setCurrentRow(page);
        }
        QCoreApplication::processEvents();
        QVERIFY(elidedValues(popup).isEmpty());
    } else {
        int checked = 0;
        const auto choices = advanced->findChildren<BomChoiceRow *>();
        for (const BomChoiceRow *choice : choices)
            checked += choice->objectName().startsWith(control) && choice->isChecked() ? 1 : 0;
        QCOMPARE(checked, 0);
    }
    QVERIFY(!advanced->findChild<QDialogButtonBox *>()
                     ->button(QDialogButtonBox::Apply)
                     ->isEnabled());
    // Another change saved leaves it as it is
    child<QCheckBox>(advanced, "loopFoldersCheckbox")->click();
    pressOk(advanced);
    QCOMPARE(storedOption(key), stored);

    // until a choice is picked (not tried for the language, whose change asks for a restart in a
    // message box)
    if (key == QLatin1String("language")) {
        setOption(key, QVariant());
        setOption("loopfoldersenabled", QVariant());
        return;
    }
    advanced = openAdvanced(openSettings());
    if (auto *popup = advanced->findChild<BomPopup *>(control)) {
        QPushButton *apply =
                advanced->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply);
        // Choosing the unknown entry, as Qt 5's native menu lets one, changes nothing
        const int unknown = popup->currentIndex();
        QVERIFY(!popup->isPickable(unknown));
        pick(popup, unknown);
        QVERIFY(!apply->isEnabled());
        QCOMPARE(popup->currentText(), QString("Unknown"));
        // Once a choice is picked, the list offers only choices, so a menu opened again can't
        // take the pick back
        pick(popup, 0);
        QVERIFY(apply->isEnabled());
        QCOMPARE(popup->findText(QStringLiteral("Unknown")), -1);
        for (int i = 0; i < popup->count(); ++i)
            QVERIFY(popup->isPickable(i));
        pressOk(advanced);
        QVERIFY(storedOption(key).isValid());
        QVERIFY(storedOption(key) != stored);
    } else {
        child<BomChoiceRow>(advanced, qPrintable(control + "1"))->click();
        pressOk(advanced);
        QCOMPARE(storedOption(key).toInt(), 1);
    }
    setOption(key, QVariant());
    setOption("loopfoldersenabled", QVariant());
}

void SettingsWindowTests::longShortcutsStayReadable()
{
    // Eight long sequences for one shortcut: the caps' column grows, and what still doesn't fit is
    // one "…" cap, with all of them in the tooltip
    const int openRow = shortcutRow("open");
    const QStringList saved = {
        QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::META | Qt::Key_PageDown).toString(),
        QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::META | Qt::Key_PageUp).toString(),
        QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::META | Qt::Key_End).toString(),
        QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::META | Qt::Key_Home).toString(),
        QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::META | Qt::Key_F9).toString(),
        QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::META | Qt::Key_F10).toString(),
        QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::META | Qt::Key_F11).toString(),
        QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::META | Qt::Key_F12).toString(),
    };
    {
        QSettings settings;
        settings.setValue("shortcuts/open", saved);
    }
    qvApp->getShortcutManager().updateShortcuts();
    auto *advanced = openAdvanced(openSettings());
    QVERIFY(advanced);
    advanced->findChild<BomSidebar *>("categoryList")->setCurrentRow(3);
    auto *table = advanced->findChild<QTableWidget *>("shortcutsTable");
    QCoreApplication::processEvents();
    QVERIFY(table->horizontalHeader()->sectionSize(1) > 230);

    const QModelIndex keys = table->model()->index(openRow, 1);
    const QStringList caps = BomKeyCapDelegate::keyCaps(keys);
    QCOMPARE(caps.count(), 8);
    QCOMPARE(table->horizontalHeader()->sectionSize(1), 360);
    bool elided = false;
    const QRect cell = table->visualRect(keys);
    const QVector<QRectF> shown = BomKeyCapDelegate::capRects(cell, caps, &elided);
    QVERIFY(elided);
    QVERIFY(!shown.isEmpty());
    QVERIFY(shown.count() < caps.count());
    // Every cap shown lies in its cell, and so does the "…" cap before them
    const QRectF ellipsis = BomKeyCapDelegate::ellipsisCap(cell, shown);
    for (const QRectF &cap : shown + QVector<QRectF>{ ellipsis })
        QVERIFY(cell.contains(cap.toRect()));
    QVERIFY(ellipsis.right() < shown.first().left());
    const QString tooltip = table->item(openRow, 1)->toolTip();
    for (const QString &cap : caps)
        QVERIFY2(tooltip.contains(cap), qPrintable(cap));

    // and are painted: the "…" and the keys of the last cap
    table->clearSelection();
    table->scrollToItem(table->item(openRow, 1));
    QCoreApplication::processEvents();
    const QImage painted = table->viewport()->grab().toImage();
    QVERIFY(darkPixels(painted, ellipsis.adjusted(3, 3, -3, -3)) > 0);
    QVERIFY(darkPixels(painted, shown.constLast().adjusted(4, 4, -4, -4)) > 4);
}

void SettingsWindowTests::shortcutsSavedElsewhereShow()
{
    auto &shortcutManager = qvApp->getShortcutManager();
    const int openRow = shortcutRow("open");
    const int urlRow = shortcutRow("openurl");
    auto *advanced = openAdvanced(openSettings());
    QVERIFY(advanced);
    auto *table = advanced->findChild<QTableWidget *>("shortcutsTable");

    // An edit here to another shortcut, pending
    const QString urlKeys = QKeySequence(Qt::Key_F9).toString();
    QVERIFY(editShortcut(advanced, urlRow, urlKeys));

    // Open's shortcut saved elsewhere shows at once
    const QString f10 = QKeySequence(Qt::Key_F10).toString();
    {
        QSettings settings;
        settings.setValue("shortcuts/open", QStringList(f10));
    }
    shortcutManager.updateShortcuts();
    QCOMPARE(BomKeyCapDelegate::keyCaps(table->model()->index(openRow, 1)),
             QStringList(QKeySequence(Qt::Key_F10).toString(QKeySequence::NativeText)));
    // and the pending edit stays
    QCOMPARE(BomKeyCapDelegate::keyCaps(table->model()->index(urlRow, 1)),
             QStringList(QKeySequence(Qt::Key_F9).toString(QKeySequence::NativeText)));

    // Saving keeps Open's new shortcut and saves the edit
    pressOk(advanced);
    QCOMPARE(savedShortcut("open"), QStringList(f10));
    QCOMPARE(savedShortcut("openurl"), QStringList(urlKeys));
}

void SettingsWindowTests::scrollingBehaviorFromStoredValue()
{
    // Scrolling only scrolls: fractional zooming is off as the dialog opens, not only after a
    // change
    setOption("scrollzoom", 2);
    auto *advanced = openAdvanced(openSettings());
    QVERIFY(advanced);
    auto *scrolling = child<BomPopup>(advanced, "scrollZoomsComboBox");
    QCOMPARE(scrolling->currentText(), QString("Scroll"));
    QVERIFY(!child<BomSwitch>(advanced, "fractionalZoomCheckbox")->isEnabled());

    // The items stand for the stored values, also where Qt 5 leaves one out
    for (int i = 0; i < scrolling->count(); ++i) {
        scrolling->setCurrentIndex(i);
        QCOMPARE(child<BomSwitch>(advanced, "fractionalZoomCheckbox")->isEnabled(),
                 scrolling->itemData(i).toInt() != 2);
    }
    scrolling->setCurrentIndex(0);
    pressOk(advanced);
    QCOMPARE(storedOption("scrollzoom").toInt(), 0);
    setOption("scrollzoom", QVariant());
}

void SettingsWindowTests::renderShots()
{
    // For looking at the windows: BOM_RENDER_DIR=<dir> [BOM_RENDER_QM=<qview_ko.qm>]
    const QString outDir = qEnvironmentVariable("BOM_RENDER_DIR");
    if (outDir.isEmpty())
        QSKIP("Set BOM_RENDER_DIR to render the windows");
    QVERIFY(QDir().mkpath(outDir));

    const qreal scale = 2;
    const auto save = [scale](QWidget *widget, const QString &path) {
        QCoreApplication::processEvents();
        QImage image(widget->size() * scale, QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(scale);
        image.fill(Qt::transparent);
        widget->render(&image);
        QVERIFY(image.save(path));
        qInfo() << "Rendered" << path << widget->size();
    };
    for (const QString &language : { QStringLiteral("en"), QStringLiteral("ko") }) {
        QTranslator translator;
        if (language == QLatin1String("ko")) {
            QVERIFY(loadKorean(translator));
            QCoreApplication::installTranslator(&translator);
        }
        // Light and dark, and light with a stored sort mode that isn't one
        for (const int shot : { 0, 1, 2 }) {
            setOption("appearance", shot == 1 ? 2 : 1);
            setOption("sortmode", shot == 2 ? QVariant(9) : QVariant());
            auto *settingsWindow = openSettings();
            QVERIFY(settingsWindow);
            const char *names[] = { "light", "dark", "light-unknown-order" };
            save(settingsWindow,
                 QStringLiteral("%1/settings-%2-%3.png").arg(outDir, language, names[shot]));
            if (shot == 2) {
                closeAll();
                continue;
            }
            // Every page of the advanced dialog, a shortcut row chosen
            auto *advanced = openAdvanced(settingsWindow);
            QVERIFY(advanced);
            auto *sidebar = advanced->findChild<BomSidebar *>("categoryList");
            const char *pageNames[] = { "window", "image", "misc", "shortcuts" };
            if (language == QLatin1String("ko")) {
                auto *table = advanced->findChild<QTableWidget *>("shortcutsTable");
                for (int row = 0; row < table->rowCount(); ++row) {
                    QTableWidgetItem *name = table->item(row, 0);
                    name->setText(QCoreApplication::translate("ShortcutManager",
                                                              name->text().toUtf8().constData()));
                }
            }
            for (const int page : { 0, 1, 2, 3 }) {
                sidebar->setCurrentRow(page);
                if (page == 3)
                    advanced->findChild<QTableWidget *>("shortcutsTable")->selectRow(1);
                save(advanced,
                     QStringLiteral("%1/advanced-%2-%3-%4.png")
                             .arg(outDir, language, names[shot], pageNames[page]));
            }
            closeAll();
        }
        QCoreApplication::removeTranslator(&translator);
    }
    setOption("appearance", QVariant());
    setOption("sortmode", QVariant());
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
