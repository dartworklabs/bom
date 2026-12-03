#include <QtTest>

#include "bomtheme.h"
#include "qvapplication.h"

#include <QScreen>
#include <QSettings>
#include <QSignalSpy>
#include <QStyleHints>
#include <QTemporaryDir>

// Bom's palette and type (spec §6.1) and the appearance setting that replaces forcedarkmode (§8)
class ThemeTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void init();

    void appearanceDefaultsToSystem();
    void forcedDarkIsIgnored();
    void lightPalette();
    void darkPalette();
    void customBackgroundKept();
    void appearanceChangeRepaints();
    void paletteChangeRepaints();
    void fontFollowsTypeScale();

private:
    // Writes (or with an invalid value, removes) one option, reloads the settings and lets the
    // theme notifier's queued check run
    static void setOption(const QString &key, const QVariant &value);

    // One window for all tests: it is never shown, so it can't be closed the usual way
    MainWindow *window = nullptr;
};

void ThemeTests::setOption(const QString &key, const QVariant &value)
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

void ThemeTests::initTestCase()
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

void ThemeTests::cleanupTestCase()
{
    // What closing does: stop the action manager tracking this window's copies of the actions
    auto &actionManager = qvApp->getActionManager();
    const auto menus = window->findChildren<QMenu *>();
    for (const QMenu *menu : menus)
        actionManager.untrackClonedActions(menu);
    actionManager.untrackClonedActions(window->menuBar());
    delete window;
}

void ThemeTests::init()
{
    {
        QSettings settings;
        settings.remove("options");
    }
    qvApp->getSettingsManager().loadSettings();
    QCoreApplication::processEvents();
}

void ThemeTests::appearanceDefaultsToSystem()
{
    auto &settingsManager = qvApp->getSettingsManager();
    QCOMPARE(settingsManager.getInt(SettingsManager::Setting::Appearance), 0);
    QCOMPARE(settingsManager.getInt(SettingsManager::Setting::Appearance, true), 0);
    QCOMPARE(settingsManager.getInt("appearance"), 0);
}

void ThemeTests::forcedDarkIsIgnored()
{
    // With appearance 0 the system decides, whatever the old key says
    setOption("forcedarkmode", false);
    const bool systemDark = BomTheme::isDark();
    setOption("forcedarkmode", true);
    QCOMPARE(BomTheme::isDark(), systemDark);

    setOption("appearance", 1);
    QVERIFY(!BomTheme::isDark());

    setOption("forcedarkmode", false);
    setOption("appearance", 2);
    QVERIFY(BomTheme::isDark());
}

void ThemeTests::lightPalette()
{
    setOption("appearance", 1);
    QVERIFY(!BomTheme::isDark());

    const BomTheme::Palette p = BomTheme::palette();
    QCOMPARE(p.canvas, QColor("#FFFFFF"));
    QCOMPARE(p.ink, QColor("#151515"));
    QCOMPARE(p.muted, QColor("#858582"));
    QCOMPARE(p.faint, QColor("#A6A6A3"));
    QCOMPARE(p.soft, QColor("#F4F4F3"));
    QCOMPARE(p.softHover, QColor("#ECECEA"));
    // black 5%, black 8%, white 97%
    QCOMPARE(p.hover, QColor(0, 0, 0, 13));
    QCOMPARE(p.hairline, QColor(0, 0, 0, 20));
    QCOMPARE(p.bar, QColor(255, 255, 255, 247));
    QCOMPARE(p.bar.alpha(), 247);
    QCOMPARE(p.accent, QColor("#EC6E5A"));
    // The settings windows' tokens: black 5%, 14%, 25%
    QCOMPARE(p.well, QColor("#F7F7F6"));
    QCOMPARE(p.wellEdge, QColor(0, 0, 0, 13));
    QCOMPARE(p.track, QColor(0, 0, 0, 36));
    QCOMPARE(p.edge, QColor(0, 0, 0, 64));
    QCOMPARE(p.chip, QColor("#FFFFFF"));
}

void ThemeTests::darkPalette()
{
    setOption("appearance", 2);
    QVERIFY(BomTheme::isDark());

    const BomTheme::Palette p = BomTheme::palette();
    QCOMPARE(p.canvas, QColor("#161616"));
    QCOMPARE(p.ink, QColor("#F2F2F0"));
    QCOMPARE(p.muted, QColor("#9A9A96"));
    QCOMPARE(p.faint, QColor("#6B6B68"));
    QCOMPARE(p.soft, QColor("#232323"));
    QCOMPARE(p.softHover, QColor("#2E2E2E"));
    // white 10%, white 10%, #222222 at 96%
    QCOMPARE(p.hover, QColor(255, 255, 255, 26));
    QCOMPARE(p.hairline, QColor(255, 255, 255, 26));
    QCOMPARE(p.bar, QColor(0x22, 0x22, 0x22, 245));
    QCOMPARE(p.accent, QColor("#EC6E5A"));
    // The settings windows' tokens: white 6%, 18%, 28%
    QCOMPARE(p.well, QColor("#1E1E1E"));
    QCOMPARE(p.wellEdge, QColor(255, 255, 255, 15));
    QCOMPARE(p.track, QColor(255, 255, 255, 46));
    QCOMPARE(p.edge, QColor(255, 255, 255, 72));
    QCOMPARE(p.chip, QColor("#3A3A3A"));
}

void ThemeTests::customBackgroundKept()
{
    // The old default #212121 means "use the theme's canvas"
    QCOMPARE(window->getBackgroundColor(), BomTheme::palette().canvas);
    setOption("appearance", 2);
    QCOMPARE(window->getBackgroundColor(), QColor("#161616"));

    // A colour the user picked stays, in either appearance
    setOption("bgcolor", "#336699");
    QCOMPARE(window->getBackgroundColor(), QColor("#336699"));
    setOption("appearance", 1);
    QCOMPARE(window->getBackgroundColor(), QColor("#336699"));

    // Turning the custom colour off goes back to the canvas
    setOption("bgcolorenabled", false);
    QCOMPARE(window->getBackgroundColor(), QColor("#FFFFFF"));
}

void ThemeTests::appearanceChangeRepaints()
{
    QSignalSpy spy(BomTheme::notifier(), &BomThemeNotifier::changed);
    QVERIFY(spy.isValid());

    // Other settings don't touch the theme
    setOption("bgcolor", "#336699");
    setOption("bgcolorenabled", false);
    QCOMPARE(spy.count(), 0);

    const bool systemDark = BomTheme::isDark();
    const QColor systemCanvas = systemDark ? QColor("#161616") : QColor("#FFFFFF");
    QCOMPARE(window->getBackgroundColor(), systemCanvas);

    // Each switch is one change, and the window paints the new canvas
    setOption("appearance", 1);
    QCOMPARE(spy.count(), 1);
    QVERIFY(!BomTheme::isDark());
    QCOMPARE(BomTheme::palette().canvas, QColor("#FFFFFF"));
    QCOMPARE(window->getBackgroundColor(), QColor("#FFFFFF"));

    setOption("appearance", 2);
    QCOMPARE(spy.count(), 2);
    QVERIFY(BomTheme::isDark());
    QCOMPARE(BomTheme::palette().canvas, QColor("#161616"));
    QCOMPARE(window->getBackgroundColor(), QColor("#161616"));

    // Saving the same value again is not a change
    setOption("appearance", 2);
    QCOMPARE(spy.count(), 2);

    // Back to following the system
    setOption("appearance", 0);
    QCOMPARE(spy.count(), 3);
    QCOMPARE(BomTheme::isDark(), systemDark);
    QCOMPARE(BomTheme::palette().canvas, systemCanvas);
    QCOMPARE(window->getBackgroundColor(), systemCanvas);
}

void ThemeTests::paletteChangeRepaints()
{
#ifdef COCOA_LOADED
    // On the Cocoa platform "System" follows AppKit's effective appearance, not Qt's palette
    if (QGuiApplication::platformName() == QLatin1String("cocoa"))
        QSKIP("AppKit decides the system appearance on the Cocoa platform");
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    if (QGuiApplication::styleHints()->colorScheme() != Qt::ColorScheme::Unknown)
        QSKIP("The platform reports a colour scheme, so the palette doesn't decide");
#endif
    QSignalSpy spy(BomTheme::notifier(), &BomThemeNotifier::changed);
    QVERIFY(spy.isValid());

    // With no colour scheme, a palette that turns dark (or light) is a system switch
    const QPalette original = QApplication::palette();
    const bool wasDark = BomTheme::isDark();
    const QColor otherCanvas = wasDark ? QColor("#FFFFFF") : QColor("#161616");
    QPalette other = original;
    other.setColor(QPalette::Window, wasDark ? Qt::white : Qt::black);
    QApplication::setPalette(other);
    QCoreApplication::processEvents();
    QCOMPARE(spy.count(), 1);
    QCOMPARE(BomTheme::isDark(), !wasDark);
    QCOMPARE(window->getBackgroundColor(), otherCanvas);

    // A forced appearance ignores it
    setOption("appearance", wasDark ? 2 : 1);
    QCOMPARE(spy.count(), 2);
    QApplication::setPalette(original);
    QCoreApplication::processEvents();
    QCOMPARE(spy.count(), 2);

    // Back to the system, which shows the original palette again: one change
    setOption("appearance", 0);
    QCOMPARE(spy.count(), 3);
    QCOMPARE(BomTheme::isDark(), wasDark);
    QCOMPARE(window->getBackgroundColor(), wasDark ? QColor("#161616") : QColor("#FFFFFF"));
}

void ThemeTests::fontFollowsTypeScale()
{
    // Weight is an int on Qt 5 and an enum on Qt 6
    const auto weightOf = [](const QFont &font) { return static_cast<int>(font.weight()); };

    // Button and pill text: 13pt, 600, -0.005em. Absolute spacing is in pixels.
    const qreal pixelsPerPoint = QGuiApplication::primaryScreen()->logicalDotsPerInchY() / 72.0;
    const QFont button = BomTheme::font(13, 600, -0.005);
    QCOMPARE(button.pointSizeF(), 13.0);
    QCOMPARE(weightOf(button), static_cast<int>(QFont::DemiBold));
    QCOMPARE(button.letterSpacingType(), QFont::AbsoluteSpacing);
    QVERIFY(qAbs(button.letterSpacing() - (-0.005 * 13 * pixelsPerPoint)) < 0.01);
    QCOMPARE(button.family(), QGuiApplication::font().family());

    // Empty-window sentence: 26pt, -0.024em
    const QFont sentence = BomTheme::font(26, 600, -0.024);
    QVERIFY(qAbs(sentence.letterSpacing() - (-0.024 * 26 * pixelsPerPoint)) < 0.01);

    // Position: 13pt, 500, tabular digits
    const QFont position = BomTheme::font(13, 500, 0, true);
    QCOMPARE(weightOf(position), static_cast<int>(QFont::Medium));
    QCOMPARE(position.letterSpacing(), 0.0);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    QCOMPARE(position.featureValue(QFont::Tag("tnum")), 1U);
#endif

    QCOMPARE(weightOf(BomTheme::font(14, 400)), static_cast<int>(QFont::Normal));
    QCOMPARE(weightOf(BomTheme::font(17, 700)), static_cast<int>(QFont::Bold));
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
    ThemeTests themeTests;
    return QTest::qExec(&themeTests, argc, argv);
}

#include "tst_themetests.moc"
