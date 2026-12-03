#ifndef QVAPPLICATION_H
#define QVAPPLICATION_H

#include "mainwindow.h"
#include "settingsmanager.h"
#include "shortcutmanager.h"
#include "actionmanager.h"
#include "updatechecker.h"
#include "bomsettingswindow.h"
#include "qvoptionsdialog.h"
#include "qvaboutdialog.h"

#include <QApplication>
#include <QRegularExpression>

#if defined(qvApp)
#  undef qvApp
#endif

#define qvApp \
    (qobject_cast<QVApplication *>(QCoreApplication::instance())) // global qvapplication object

#define qvGetSettingBool(setting) \
    qvApp->getSettingsManager().getBool(SettingsManager::Setting::setting)
#define qvGetSettingInt(setting) \
    qvApp->getSettingsManager().getInt(SettingsManager::Setting::setting)
#define qvGetSettingDouble(setting) \
    qvApp->getSettingsManager().getDouble(SettingsManager::Setting::setting)
#define qvGetSettingString(setting) \
    qvApp->getSettingsManager().getString(SettingsManager::Setting::setting)

class QVApplication : public QApplication
{
    Q_OBJECT

public:
    explicit QVApplication(int &argc, char **argv);
    ~QVApplication() override;

    bool event(QEvent *event) override;

    static void openFile(MainWindow *window, const QString &file, bool resize = true);

    static void openFile(const QString &file, bool resize = true);

    static void pickFile(MainWindow *parent = nullptr);

    static void pickUrl(MainWindow *parnet = nullptr);

    static MainWindow *newWindow();

    MainWindow *getMainWindow(bool shouldBeEmpty);

    void checkUpdates(bool isStartupCheck);

    void checkedUpdates();

    void recentsMenuUpdated();

    void addToLastActiveWindows(MainWindow *window);

    void deleteFromLastActiveWindows(MainWindow *window);

    // The simple Settings window, once; the advanced dialog is openOptionsDialog
    void openSettingsWindow(QWidget *parent = nullptr);

    void openOptionsDialog(QWidget *parent = nullptr);

    void openAboutDialog(QWidget *parent = nullptr);

#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
    const UpdateChecker &getUpdateChecker() const { return updateChecker; }
#endif // QV_DISABLE_ONLINE_VERSION_CHECK

    void hideIncompatibleActions();

    void defineFilterLists();

    QMenuBar *getMenuBar() const { return menuBar; }

    const QStringList &getNameFilterList() const { return nameFilterList; }

    const QStringList &getFileExtensionList() const { return fileExtensionList; }

    const QStringList &getMimeTypeNameList() const { return mimeTypeNameList; }

    SettingsManager &getSettingsManager() { return settingsManager; }

    ShortcutManager &getShortcutManager() { return shortcutManager; }

    ActionManager &getActionManager() { return actionManager; }

    void ensureFontLoaded(const QString &path);

    static QIcon iconFromFont(const QString &fontFamily, const QChar &codePoint,
                              const int pixelSize, const qreal pixelRatio);

    static qreal getPerceivedBrightness(const QColor &color);

private:
    QList<MainWindow *> lastActiveWindows;

    QMenu *dockMenu;

    QMenuBar *menuBar;

    QStringList nameFilterList;
    QStringList fileExtensionList;
    QStringList mimeTypeNameList;

    // This order is very important
    SettingsManager settingsManager;
    ActionManager actionManager;
    ShortcutManager shortcutManager;

    QPointer<BomSettingsWindow> settingsWindow;
    QPointer<QVOptionsDialog> optionsDialog;
    QPointer<QVAboutDialog> aboutDialog;

#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
    UpdateChecker updateChecker;
#endif // QV_DISABLE_ONLINE_VERSION_CHECK

    QSet<QString> loadedFontPaths;
};

#endif // QVAPPLICATION_H
