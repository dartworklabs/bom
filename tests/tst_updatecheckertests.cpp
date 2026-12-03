#include "updatechecker.h"

#include <QtTest>

// An UpdateChecker that lets the test hand it a finished reply
class TestUpdateChecker : public UpdateChecker
{
public:
    using UpdateChecker::readReply;
};

// A finished reply that serves a fixed body
class FakeReply : public QNetworkReply
{
public:
    explicit FakeReply(const QByteArray &body) : data(body)
    {
        open(QIODevice::ReadOnly);
        setFinished(true);
    }

    void abort() override { }

protected:
    qint64 readData(char *buffer, qint64 maxSize) override
    {
        qint64 count = qMin<qint64>(maxSize, data.size() - position);
        memcpy(buffer, data.constData() + position, count);
        position += count;
        return count;
    }

private:
    QByteArray data;
    qint64 position = 0;
};

// Release tags as the update check reads them; versions compare part by part, so 1.10 follows 1.9
class UpdateCheckerTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void versionFromTag_data();
    void versionFromTag();
    void newerVersionOrdering();
    void sameVersionIsNotNewer();
    void readReply_data();
    void readReply();
    void stateFollowsReplies();

private:
    QTemporaryDir settingsDir;
};

void UpdateCheckerTests::initTestCase()
{
    QVERIFY(settingsDir.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
}

void UpdateCheckerTests::init()
{
    // Every test starts as a first launch: nothing asked, nothing found
    QSettings settings;
    settings.remove("lastupdatecheck");
    settings.remove("lastupdaterelease");
    settings.remove("lastupdatereleasefound");
}

void UpdateCheckerTests::versionFromTag_data()
{
    QTest::addColumn<QString>("tag");
    QTest::addColumn<QVersionNumber>("version");
    QTest::newRow("plain") << "1.0" << QVersionNumber(1, 0);
    QTest::newRow("v prefix") << "v1.0" << QVersionNumber(1, 0);
    QTest::newRow("capital V") << "V2.3.1" << QVersionNumber(2, 3, 1);
    QTest::newRow("two digit minor") << "1.10" << QVersionNumber(1, 10);
    QTest::newRow("upstream style") << "7.1" << QVersionNumber(7, 1);
    QTest::newRow("prerelease") << "v1.0-beta" << QVersionNumber();
    QTest::newRow("plus sign") << "1.+10" << QVersionNumber();
    QTest::newRow("space") << "1. 10" << QVersionNumber();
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

void UpdateCheckerTests::sameVersionIsNotNewer()
{
    const QVersionNumber current(1, 0);
    QVERIFY(!UpdateChecker::isNewer(QVersionNumber(1, 0, 0), current));
    QVERIFY(UpdateChecker::isNewer(QVersionNumber(1, 0, 1), current));
    QVERIFY(UpdateChecker::isNewer(QVersionNumber(1, 10), QVersionNumber(1, 9)));
    QVERIFY(!UpdateChecker::isNewer(UpdateChecker::errorVersion(), current));
    QVERIFY(!UpdateChecker::isNewer(QVersionNumber(), current));
}

void UpdateCheckerTests::readReply_data()
{
    QTest::addColumn<QByteArray>("body");
    QTest::addColumn<QVersionNumber>("latest");
    // Whether the release is kept for the next launch
    QTest::addColumn<bool>("recordsRelease");
    QTest::newRow("release") << QByteArray(R"({"tag_name":"v1.10"})") << QVersionNumber(1, 10)
                             << true;
    QTest::newRow("prerelease tag")
            << QByteArray(R"({"tag_name":"1.0-beta"})") << UpdateChecker::errorVersion() << false;
    QTest::newRow("empty tag") << QByteArray(R"({"tag_name":""})") << UpdateChecker::errorVersion()
                               << false;
    QTest::newRow("no tag") << QByteArray("{}") << UpdateChecker::errorVersion() << false;
    QTest::newRow("not json") << QByteArray("<html>") << UpdateChecker::errorVersion() << false;
}

// A finished reply must end as a release or as an error, never as "still checking"
void UpdateCheckerTests::readReply()
{
    QFETCH(QByteArray, body);
    QFETCH(QVersionNumber, latest);
    QFETCH(bool, recordsRelease);

    TestUpdateChecker checker;
    QSignalSpy checked(&checker, &UpdateChecker::checkedUpdates);
    FakeReply reply(body);
    checker.readReply(&reply);

    QCOMPARE(checked.count(), 1);
    QCOMPARE(checker.getLatestVersion(), latest);
    QCOMPARE(QSettings().contains("lastupdaterelease"), recordsRelease);
    if (recordsRelease)
        QCOMPARE(UpdateChecker::savedRelease(), latest);
}

// "Never checked", "failed" and "found a release" stay apart, and a failure stays known until a
// later check succeeds
void UpdateCheckerTests::stateFollowsReplies()
{
    TestUpdateChecker checker;
    QCOMPARE(checker.getState(), UpdateChecker::State::NotChecked);
    QVERIFY(!checker.isChecking());
    QCOMPARE(checker.getLatestVersion(), UpdateChecker::errorVersion());

    {
        FakeReply reply(QByteArray("<html>"));
        checker.readReply(&reply);
    }
    QCOMPARE(checker.getState(), UpdateChecker::State::Failed);
    QCOMPARE(checker.getLatestVersion(), UpdateChecker::errorVersion());

    {
        FakeReply reply(QByteArray(R"({"tag_name":"v1.10"})"));
        checker.readReply(&reply);
    }
    QCOMPARE(checker.getState(), UpdateChecker::State::Checked);
    QCOMPARE(checker.getLatestVersion(), QVersionNumber(1, 10));

    {
        FakeReply reply(QByteArray("{}"));
        checker.readReply(&reply);
    }
    QCOMPARE(checker.getState(), UpdateChecker::State::Failed);
    QVERIFY(!checker.isChecking());
}

QTEST_GUILESS_MAIN(UpdateCheckerTests)

#include "tst_updatecheckertests.moc"
