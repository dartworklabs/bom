#include "legacysettings.h"

#include <QTemporaryDir>
#include <QtTest>

// The first-run import of qView's settings, on INI files so the tests never touch real settings
class LegacySettingsTests : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void copiesWhatIsMissingOnce();
    void leavesLegacySettingsAlone();
    void marksImportEvenWithNothingToCopy();

private:
    QString legacyPath() const { return dir->filePath("legacy.ini"); }
    QString currentPath() const { return dir->filePath("current.ini"); }

    QScopedPointer<QTemporaryDir> dir;
};

void LegacySettingsTests::init()
{
    dir.reset(new QTemporaryDir());
    QVERIFY(dir->isValid());
}

void LegacySettingsTests::copiesWhatIsMissingOnce()
{
    const QVariantList recents = { QVariantMap { { "path", "/photos/a.jpg" } },
                                   QVariantMap { { "path", "/photos/b.jpg" } } };
    {
        QSettings legacy(legacyPath(), QSettings::IniFormat);
        legacy.setValue("geometry", QByteArray("\x01\x02\x03", 3));
        legacy.setValue("options/askdelete", false);
        legacy.setValue("recents/recentFiles", recents);
        legacy.setValue("NSNavLastRootDirectory", "/Users/someone");
        legacy.setValue("AppleLanguages", QStringList { "ko" });
    }
    {
        QSettings current(currentPath(), QSettings::IniFormat);
        // Already chosen in the new app: the import must not overwrite it
        current.setValue("options/askdelete", true);
    }

    QSettings legacy(legacyPath(), QSettings::IniFormat);
    QSettings current(currentPath(), QSettings::IniFormat);
    QCOMPARE(LegacySettings::importOnce(legacy, current), 2);

    QCOMPARE(current.value("geometry").toByteArray(), QByteArray("\x01\x02\x03", 3));
    QCOMPARE(current.value("recents/recentFiles").toList(), recents);
    QCOMPARE(current.value("options/askdelete").toBool(), true);
    QVERIFY(!current.contains("NSNavLastRootDirectory"));
    QVERIFY(!current.contains("AppleLanguages"));
    QVERIFY(current.value(LegacySettings::markerKey).toBool());

    // Later changes in qView don't follow
    legacy.setValue("options/loopfolders", true);
    current.remove("geometry");
    QCOMPARE(LegacySettings::importOnce(legacy, current), 0);
    QVERIFY(!current.contains("options/loopfolders"));
    QVERIFY(!current.contains("geometry"));
}

void LegacySettingsTests::leavesLegacySettingsAlone()
{
    {
        QSettings legacy(legacyPath(), QSettings::IniFormat);
        legacy.setValue("firstlaunch", true);
        legacy.setValue("options/updatenotifications", false);
    }
    QSettings legacy(legacyPath(), QSettings::IniFormat);
    QSettings current(currentPath(), QSettings::IniFormat);
    LegacySettings::importOnce(legacy, current);

    QSettings reread(legacyPath(), QSettings::IniFormat);
    QCOMPARE(reread.allKeys().size(), 2);
    QCOMPARE(reread.value("firstlaunch").toBool(), true);
    QCOMPARE(reread.value("options/updatenotifications").toBool(), false);
    QVERIFY(!reread.contains(LegacySettings::markerKey));
}

void LegacySettingsTests::marksImportEvenWithNothingToCopy()
{
    QSettings legacy(legacyPath(), QSettings::IniFormat);
    QSettings current(currentPath(), QSettings::IniFormat);
    QCOMPARE(LegacySettings::importOnce(legacy, current), 0);
    QVERIFY(current.value(LegacySettings::markerKey).toBool());

    // qView installed and used afterwards: still no import, the new app already has its settings
    legacy.setValue("firstlaunch", true);
    QCOMPARE(LegacySettings::importOnce(legacy, current), 0);
    QVERIFY(!current.contains("firstlaunch"));
}

QTEST_GUILESS_MAIN(LegacySettingsTests)

#include "tst_legacysettingstests.moc"
