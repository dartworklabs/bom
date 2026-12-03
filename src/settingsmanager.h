#ifndef SETTINGSMANAGER_H
#define SETTINGSMANAGER_H

#include <QVariant>
#include <QVector>

class QLocale;
class QTranslator;

struct SettingData
{
    QVariant defaultValue;
    QVariant value;
};

class SettingsManager : public QObject
{
    Q_OBJECT
public:
    enum class Setting {
        // Window settings
        BgColorEnabled = 0,
        BgColor,
        TitleBarMode,
        WindowResizeMode,
        MinWindowResizedPercentage,
        MaxWindowResizedPercentage,
        HideTitlebar,
        Appearance,
        QuitOnLastWindow,
        MenuBarEnabled,
        FullScreenDetails,
        CtrlDragWindow,
        // Image settings
        FilteringEnabled,
        ScalingEnabled,
        ScalingTwoEnabled,
        ScaleFactor,
        ScrollZoom,
        FractionalZoom,
        CursorZoom,
        CropMode,
        PastActualSizeEnabled,
        ColorSpaceConversion,
        // Miscellaneous settings
        Language,
        SortMode,
        SortDescending,
        PreloadingMode,
        LoopFoldersEnabled,
        SlideshowReversed,
        SlideshowTimer,
        AfterDelete,
        AskDelete,
        AllowMimeContentDetection,
        SaveRecents,
        UpdateNotifications,
        SkipHidden
    };
    Q_ENUM(Setting)

    struct SettingData
    {
        QVariant defaultValue;
        QVariant value;
    };

    explicit SettingsManager(QObject *parent = nullptr);

    QString getSystemLanguage() const;

    bool loadTranslation() const;

    // The language the app's words are in: the translation loaded at startup ("ko", "zh_Hans"),
    // or "en" when it loaded none
    QString getLoadedLanguage() const { return loadedLanguage; }

    // Loads Qt's own translation for a locale from a directory of Qt's catalogs: Qt Base's, or
    // else the qt_<language> one
    static bool loadQtTranslation(QTranslator &translator, const QLocale &locale,
                                  const QString &directory);

    void loadSettings();

    // String-based access (legacy)
    const QVariant getSetting(const QString &key, bool defaults = false) const;
    bool getBool(const QString &key, bool defaults = false) const;
    int getInt(const QString &key, bool defaults = false) const;
    double getDouble(const QString &key, bool defaults = false) const;
    const QString getString(const QString &key, bool defaults = false) const;
    bool isDefault(const QString &key) const;

    // Enum-based access (optimized)
    const QVariant getSetting(Setting setting, bool defaults = false) const;
    bool getBool(Setting setting, bool defaults = false) const;
    int getInt(Setting setting, bool defaults = false) const;
    double getDouble(Setting setting, bool defaults = false) const;
    const QString getString(Setting setting, bool defaults = false) const;
    bool isDefault(Setting setting) const;

    // Direct enum-based access to setting data
    const SettingData &getSettingData(Setting setting) const;

    // Saves one setting and reloads, so every window shows it at once
    void setSetting(Setting setting, const QVariant &value);

signals:
    void settingsUpdated();

private:
    void initializeSettingDataCache();
    QVector<SettingData> settingDataCache;
    mutable QString loadedLanguage = QStringLiteral("en");
    static const QString &getSettingKey(Setting setting);
};

#endif // SETTINGSMANAGER_H
