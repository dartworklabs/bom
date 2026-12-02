#include "updatechecker.h"

#include <QtTest>

// Release tags as the update check reads them; versions compare as decimal numbers
class UpdateCheckerTests : public QObject
{
    Q_OBJECT

private slots:
    void versionFromTag_data();
    void versionFromTag();
};

void UpdateCheckerTests::versionFromTag_data()
{
    QTest::addColumn<QString>("tag");
    QTest::addColumn<double>("version");
    QTest::newRow("plain") << "1.0" << 1.0;
    QTest::newRow("v prefix") << "v1.0" << 1.0;
    QTest::newRow("capital V") << "V2.3" << 2.3;
    QTest::newRow("upstream style") << "7.1" << 7.1;
    QTest::newRow("nightly") << "nightly" << 0.0;
    QTest::newRow("suffix") << "v1.0-beta" << 0.0;
    QTest::newRow("empty") << "" << 0.0;
}

void UpdateCheckerTests::versionFromTag()
{
    QFETCH(QString, tag);
    QFETCH(double, version);
    QCOMPARE(UpdateChecker::versionFromTag(tag), version);
}

QTEST_GUILESS_MAIN(UpdateCheckerTests)

#include "tst_updatecheckertests.moc"
