#include <QtTest>
#include <QSettings>
#include <QTemporaryDir>
#include <QThreadPool>

#include "qvapplication.h"
#include "qvimagecore.h"

enum class CacheState { Displayed, PreloadPending, WaitingForPreload, ForcedReload };
Q_DECLARE_METATYPE(CacheState)

#if QT_VERSION >= QT_VERSION_CHECK(5, 10, 0)
static bool setModifiedTime(const QString &path, const QDateTime &time)
{
    QFile file(path);
    return file.open(QIODevice::ReadWrite)
            && file.setFileTime(time, QFileDevice::FileModificationTime);
}
#endif

class ActionManagerTests : public QObject
{
    Q_OBJECT

public:
    ActionManagerTests();
    ~ActionManagerTests();

private slots:
    void testClonedActionsUntracked();
    void replacedImage_data();
    void replacedImage();
#if QT_VERSION >= QT_VERSION_CHECK(5, 10, 0)
    void forceReloadBypassesMatchingPreload();
#endif
};

ActionManagerTests::ActionManagerTests() { }

ActionManagerTests::~ActionManagerTests() { }

void ActionManagerTests::testClonedActionsUntracked()
{
    // Get initial counts of certain actions
    int fullscreenCount = qvApp->getActionManager().getAllInstancesOfAction("fullscreen").length();
    int openCount = qvApp->getActionManager().getAllInstancesOfAction("open").length();
    qDebug() << fullscreenCount;

    // Have window clone actions
    MainWindow window;
    window.show();
    // Make sure they were cloned
    QVERIFY(qvApp->getActionManager().getAllInstancesOfAction("fullscreen").length()
            != fullscreenCount);
    QVERIFY(qvApp->getActionManager().getAllInstancesOfAction("open").length() != openCount);
    // Untrack them
    window.close();

    // Make sure the count has not changed from the initial
    QCOMPARE(qvApp->getActionManager().getAllInstancesOfAction("fullscreen").length(),
             fullscreenCount);
    QCOMPARE(qvApp->getActionManager().getAllInstancesOfAction("open").length(), openCount);
}

void ActionManagerTests::replacedImage_data()
{
    QTest::addColumn<CacheState>("state");
    QTest::newRow("already displayed") << CacheState::Displayed;
    QTest::newRow("edited before opening preload") << CacheState::PreloadPending;
    QTest::newRow("edited while waiting for preload") << CacheState::WaitingForPreload;
#if QT_VERSION >= QT_VERSION_CHECK(5, 10, 0)
    QTest::newRow("forced reload with unchanged timestamp") << CacheState::ForcedReload;
#endif
}

void ActionManagerTests::replacedImage()
{
    QFETCH(CacheState, state);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath("photo.bmp");
    QImage image(8, 8, QImage::Format_RGB32);
    image.fill(Qt::red);
    QVERIFY(image.save(path));
#if QT_VERSION >= QT_VERSION_CHECK(5, 10, 0)
    QVERIFY(setModifiedTime(path, QDateTime::currentDateTimeUtc().addDays(-1)));
#else
    QTest::qSleep(2100);
#endif
    const qint64 originalSize = QFileInfo(path).size();
    const QDateTime originalModified = QFileInfo(path).lastModified();

    QVImageCore core;
    QSignalSpy changed(&core, &QVImageCore::fileChanged);
    if (state == CacheState::Displayed) {
        core.loadFile(path);
        QTRY_COMPARE(changed.count(), 1);
        QCOMPARE(core.getLoadedPixmap().toImage().pixelColor(0, 0), QColor(Qt::red));
        changed.clear();
    } else {
        core.requestCachingFile(path, core.getTargetColorSpace());
        // Finish decoding the old pixels while leaving the completion queued on this thread.
        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        if (state == CacheState::WaitingForPreload)
            core.loadFile(path);
    }

    image.fill(Qt::blue);
    QVERIFY(image.save(path));
    QCOMPARE(QFileInfo(path).size(), originalSize);
#if QT_VERSION >= QT_VERSION_CHECK(5, 10, 0)
    if (state == CacheState::ForcedReload)
        QVERIFY(setModifiedTime(path, originalModified));
#endif
    QCOMPARE(QFileInfo(path).lastModified() == originalModified, state == CacheState::ForcedReload);
    if (state != CacheState::WaitingForPreload)
        core.loadFile(path, state == CacheState::ForcedReload);

    QTRY_COMPARE(changed.count(), 1);
    QCOMPARE(core.getLoadedPixmap().toImage().pixelColor(0, 0), QColor(Qt::blue));
}

#if QT_VERSION >= QT_VERSION_CHECK(5, 10, 0)
void ActionManagerTests::forceReloadBypassesMatchingPreload()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath("unchanged.bmp");
    QImage image(8, 8, QImage::Format_RGB32);
    image.fill(Qt::red);
    QVERIFY(image.save(path));

    QVImageCore core;
    QSignalSpy changed(&core, &QVImageCore::fileChanged);
    core.requestCachingFile(path, core.getTargetColorSpace());
    QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));

    // The preload completion is already queued. A new foreground read can only finish
    // after this checkpoint, even if the worker decodes the file immediately.
    int signalsAtCheckpoint = -1;
    QMetaObject::invokeMethod(
            &core, [&]() { signalsAtCheckpoint = changed.count(); }, Qt::QueuedConnection);
    core.loadFile(path, true);
    QTRY_VERIFY(signalsAtCheckpoint >= 0);
    QCOMPARE(signalsAtCheckpoint, 0);
    QTRY_COMPARE(changed.count(), 1);
    QCOMPARE(core.getLoadedPixmap().toImage().pixelColor(0, 0), QColor(Qt::red));
}
#endif

int main(int argc, char *argv[])
{
    QTemporaryDir settingsDir;
    if (!settingsDir.isValid())
        return 1;
    QCoreApplication::setOrganizationName("qViewTests");
    QCoreApplication::setApplicationName("qViewTests");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
    QSettings settings;
    settings.setValue("options/colorspaceconversion", 0);
    settings.setValue("options/loopfoldersenabled", false);
    settings.setValue("options/updatenotifications", false);
    settings.sync();
    QVApplication app(argc, argv);
    ActionManagerTests actionManagerTests;
    return QTest::qExec(&actionManagerTests, argc, argv);
}

#include "tst_actionmanagertests.moc"
