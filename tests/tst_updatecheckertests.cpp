#include "updatechecker.h"

#include <QtTest>

// Release tags as the update check reads them; versions compare part by part, so 1.10 follows 1.9
class UpdateCheckerTests : public QObject
{
    Q_OBJECT

private slots:
    void versionFromTag_data();
    void versionFromTag();
    void newerVersionOrdering();
};

void UpdateCheckerTests::versionFromTag_data()
{
    QTest::addColumn<QString>("tag");
    QTest::addColumn<QVersionNumber>("version");
    QTest::newRow("plain") << "1.0" << QVersionNumber(1, 0);
    QTest::newRow("v prefix") << "v1.0" << QVersionNumber(1, 0);
    QTest::newRow("capital V") << "V2.3.1" << QVersionNumber(2, 3, 1);
    QTest::newRow("two digit minor") << "1.10" << QVersionNumber(1, 10);
    QTest::newRow("upstream style") << "7.1" << QVersionNumber(7, 1);
    QTest::newRow("release") << "release" << QVersionNumber();
    QTest::newRow("nightly") << "nightly" << QVersionNumber();
    QTest::newRow("empty") << "" << QVersionNumber();
}

void UpdateCheckerTests::versionFromTag()
{
    QFETCH(QString, tag);
    QFETCH(QVersionNumber, version);
    QCOMPARE(UpdateChecker::versionFromTag(tag), version);
}

void UpdateCheckerTests::newerVersionOrdering()
{
    QVERIFY(UpdateChecker::versionFromTag("1.10") > UpdateChecker::versionFromTag("1.9"));
    QVERIFY(!(UpdateChecker::versionFromTag("1.0") > UpdateChecker::versionFromTag("1.0")));
}

QTEST_GUILESS_MAIN(UpdateCheckerTests)

#include "tst_updatecheckertests.moc"
