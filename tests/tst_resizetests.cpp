#include <QtTest>

#include "actionmanager.h"
#include "bomcontrolbar.h"
#include "bomcontrols.h"
#include "bomrenamewindow.h"
#include "bomresizer.h"
#include "bomresizewindow.h"
#include "bomrotationsaver.h"
#include "bomtoast.h"
#include "mainwindow.h"
#include "photoresize.h"
#include "photorotation.h"
#include "qvapplication.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMutex>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSettings>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QThread>
#include <QTranslator>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <thread>

using PhotoResize::Photo;
using PhotoResize::Preset;
using PhotoResize::Settings;

namespace {

// The Trash as the tests make it: a folder of their own that files move into, keeping their names.
// It can refuse files by name (a location without a Trash, say, or one file it can't take), move
// one but not say where, hold a call until let go, or let something happen first or after
// (another app's swap). It is called on the resizer's thread, and records exactly the path it is
// given: the photo's own.
struct FakeTrash
{
    QString folder;
    // Refuses every file, or those of these names
    bool refuseAll = false;
    QStringList refuse;
    // Moves it, but answers with no place (as a Trash whose item can't be looked at)
    bool silent = false;
    // Waits for this before moving a file, and says it started
    QSemaphore *gate = nullptr;
    std::atomic<int> waiting{ 0 };
    // Runs first, with the file asked to go; and after it went, with where it went
    std::function<void(const QString &path)> before;
    std::function<void(const QString &path, const QString &inTrash)> after;

    QMutex mutex;
    QStringList asked;
    // Where the files that went went
    QStringList moved;
    int count = 0;

    QVCocoaFunctions::TrashResult operator()(const QString &path)
    {
        {
            const QMutexLocker lock(&mutex);
            asked.append(path);
        }
        if (gate) {
            ++waiting;
            gate->acquire();
        }
        if (before)
            before(path);
        QVCocoaFunctions::TrashResult result;
        const QString name = QFileInfo(path).fileName();
        if (refuseAll || refuse.contains(name)) {
            result.trashUnsupported = true;
            result.errorDescription = QStringLiteral("The operation couldn't be completed.");
            return result;
        }
        // Under its own name, in a place of its own (as the Trash keeps two of the same name)
        QString target;
        {
            const QMutexLocker lock(&mutex);
            const QString place = QDir(folder).filePath(QString::number(++count));
            QDir().mkpath(place);
            target = QDir(place).filePath(name);
        }
        result.success = QFile::rename(path, target);
        if (result.success) {
            {
                const QMutexLocker lock(&mutex);
                moved.append(target);
            }
            if (!silent)
                result.pathInTrash = target;
            if (after)
                after(path, target);
        }
        return result;
    }

    QStringList askedNames()
    {
        const QMutexLocker lock(&mutex);
        const QStringList paths = asked;
        QStringList names;
        for (const QString &path : paths)
            names << QFileInfo(path).fileName();
        return names;
    }

    QString lastAsked()
    {
        const QMutexLocker lock(&mutex);
        return asked.isEmpty() ? QString() : asked.constLast();
    }

    QString lastMoved()
    {
        const QMutexLocker lock(&mutex);
        return moved.isEmpty() ? QString() : moved.constLast();
    }

    void reset()
    {
        const QMutexLocker lock(&mutex);
        refuseAll = false;
        refuse.clear();
        silent = false;
        gate = nullptr;
        waiting = 0;
        before = nullptr;
        after = nullptr;
        asked.clear();
        moved.clear();
    }
};

QByteArray digest(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256);
}

QByteArray magic(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return file.read(3).toHex();
}

// The files in a folder, hidden ones too, by name
QStringList filesIn(const QString &folder)
{
    return QDir(folder).entryList(QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                                  QDir::Name);
}

// A made-up picture (never a real photo): sky, sun and a hill, so that it compresses like one
QImage scene(const QSize &size)
{
    QImage image(size, QImage::Format_RGB32);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    QLinearGradient sky(0, 0, 0, size.height());
    sky.setColorAt(0, QColor("#8EB8DE"));
    sky.setColorAt(0.7, QColor("#F3D2B5"));
    painter.fillRect(image.rect(), sky);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor("#FBE6A2"));
    painter.drawEllipse(QPointF(size.width() * 0.7, size.height() * 0.35), size.height() * 0.1,
                        size.height() * 0.1);
    painter.setBrush(QColor("#5E7F5A"));
    painter.drawEllipse(QRectF(-size.width() * 0.2, size.height() * 0.62, size.width() * 1.4,
                               size.height() * 0.9));
    // Grain, as a camera's has
    for (int i = 0; i < size.width() * size.height() / 40; ++i) {
        const int x = (i * 7919) % size.width();
        const int y = (i * 104729) % size.height();
        painter.setPen(QColor::fromHsv((i * 13) % 360, 40, 200));
        painter.drawPoint(x, y);
    }
    painter.end();
    return image;
}

// Another app's step: the file at path moves to keptAt, and a picture of its own (67 × 51) takes
// path. Returns what that picture is, by its digest.
QByteArray putTheirs(const QString &path, const QString &keptAt)
{
    if (!BomResizer::exclusiveRename(path, keptAt))
        return {};
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || !scene(QSize(67, 51)).save(&file, "JPG"))
        return {};
    file.close();
    QFile written(path);
    if (!written.open(QIODevice::ReadOnly))
        return {};
    return QCryptographicHash::hash(written.readAll(), QCryptographicHash::Sha256);
}

// A stand-in for writing a photo's orientation (spec §6.13): it turns the file's pixels instead,
// so the file shows turned as it would after a real write. On the rotation saver's thread.
PhotoRotation::SaveResult turnPixels(const QString &path,
                                     const PhotoRotation::FileIdentity &expected, int quarterTurns,
                                     int orientation)
{
    using Status = PhotoRotation::SaveResult::Status;
    PhotoRotation::SaveResult result;
    result.previousOrientation = 1;
    if (!expected.matches(PhotoRotation::identityOf(path))) {
        result.status = Status::Changed;
        return result;
    }
    const int after = PhotoRotation::isOrientation(orientation)
            ? orientation
            : PhotoRotation::turned(1, quarterTurns);
    const int turns = PhotoRotation::turnsBetween(1, after);
    if (turns > 0) {
        const QImage image = QImage(path).transformed(QTransform().rotate(turns * 90));
        if (image.isNull() || !image.save(path, "JPG", 90)) {
            result.status = Status::Failed;
            return result;
        }
    }
    result.status = Status::Saved;
    result.orientation = after;
    const PhotoRotation::FileIdentity now = PhotoRotation::identityOf(path);
    result.version = now.version;
    result.changeTime = now.changeTime;
    return result;
}

bool loadKorean(QTranslator &translator)
{
    QString catalog = qEnvironmentVariable("BOM_RENDER_QM");
#ifdef KO_CATALOG_QM
    if (catalog.isEmpty())
        catalog = QStringLiteral(KO_CATALOG_QM);
#endif
    return !catalog.isEmpty() && translator.load(catalog);
}

} // namespace

// Resize… (spec §6.15): what each choice gives, the copies' names, the work (copies, or originals
// replaced through a stand-in Trash, never for good), Stop, Undo, the window as captured, and the
// way from the photo window. Photos are made by the tests in folders of their own; nothing here
// reaches the real Trash.
class ResizeTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();
    void cleanupTestCase();

    void sizesFromChoices();
    void neverEnlarges();
    void kindsOfFile();
    void copyNames();
    void readsHeadersOnly();
    void qtWriterMakesTheSize();
    void savesCopiesAndUndoes();
    void copyTakesTheNextFreeName();
    void undoLeavesChangedCopies();
    void replacesThroughTheTrashAndUndoes();
    void trashRefusingOneSavesThatOneAsACopy();
    void noTrashSavesCopies();
    void trashThatCantSayWhereSaysSo();
    void swapDuringTheTrashStepIsCaught();
    void trashRefusingAfterASwapTouchesNothing();
    void replacedAsJpegTakesTheNewExtension();
    void failedInstallPutsTheOriginalBack();
    void failedPutBackFindingTheItemGoneSaysSo();
    void undoFindingTheItemGoneSaysSo();
    void undoFindingTheItemReplacedLeavesItAlone();
    void undoFindingTheSmallerPhotoGoneSaysSo();
    void failedInstallOverAnotherFileKeepsTheOriginalInTheTrash();
    void undoThatCantFinishKeepsTryingWithEveryPlace();
    void writtenFileIsTheOnlySmallerPhoto();
    void originalIsTheFileItWas();
    void writtenIdentityHoldsAfterCloseAndMove();
    void originalIsCheckedRightBeforeItMoves();
    void probeFailureIsThePhotosOwn();
    void identitiesWhereVolumesRenumber();
    void linkStandsInForExclusiveRename();
    void linkWithoutUnlinkIsNoMove();
    void noSafeMoveSavesACopy();
    void undoFromWhereTheTrashKeepsItSaysWhy();
    void pendingRetriesSurviveLaterJobs();
    void photoChangedBeforeItsTurnIsLeft();
    void photoChangedWhileMadeSmallerIsLeft();
    void stopEndsBeforeTheNextPhoto();
    void workStaysOffTheGuiThread();
    void quitLetsThePhotoUnderWayFinish();
    void quitWaitsForAnUndo();
    void quitDuringMakingSmallerWritesNothing();
    void quitRemovesOnlyItsOwnHiddenFiles();
    void failuresAreSaid();
    void metadataLossIsSaid();
    void windowForOnePhoto();
    void windowForSmallPhoto();
    void windowForPng();
    void windowForKindBomCantWrite();
    void windowForFolderSkipsSmallOnes();
    void windowWorksAndCloses();
    void choicesAfterThePressDontChangeTheJob();
    void windowLayoutFits();
    void photoWindowOpensIt();
    void photoWindowReplacesAndUndoes();
    void photoWindowNoteStaysAfterTheSheetCloses();
    void photoWindowWritesTurnsFirst();
    void photoWindowWaitsWhileASheetIsOpen();
    void photoWindowWaitsWhileUndoing();
    void photoWindowListsCopiesAtOnce();
    void turnFromAnotherWindowIsReadBeforeTheJob();
    void koreanWords();
    void renderPreviews();
    // Last: once the app quits, nothing resizes again in this process
    void quitStopsEveryResizersWork();

private:
    static void setOption(const QString &key, const QVariant &value);
    static void closeWindow(MainWindow *window);
    // Runs a job, and an Undo, and returns what they did
    static BomResizer::Result runJob(BomResizer &resizer, const BomResizer::Job &job);
    static BomResizer::UndoResult undoJob(BomResizer &resizer, quint64 id);
    static BomResizer::Item itemFor(BomResizer &resizer, const QString &path,
                                    const Settings &settings);
    static BomResizer::Job jobFor(BomResizer &resizer, const QStringList &paths,
                                  const Settings &settings);
    static BomResizeWindow::Source sourceFor(const QString &path, const QStringList &folder = {});
    // A window showing, read and ready
    static BomResizeWindow *openWindow(BomResizer &resizer, const QString &path,
                                       const QStringList &folder = {});
    static QMessageBox *messageBox();

    // A folder of its own with photos of these sizes, IMG_1.jpg on (or .png)
    QStringList makeFolder(const QString &name, const QList<QSize> &sizes,
                           const char *format = "jpg");
    void useTrash(BomResizer &resizer);

    QTemporaryDir dataDir;
    FakeTrash trash;
};

void ResizeTests::initTestCase()
{
    // main() points QSettings at a temporary INI file before the application reads any settings
    QCOMPARE(QSettings::defaultFormat(), QSettings::IniFormat);
    QVERIFY(!QSettings().fileName().contains("Library/Preferences"));
    QVERIFY(dataDir.isValid());
    trash.folder = dataDir.filePath("Trash");
    QVERIFY(QDir().mkpath(trash.folder));
    MainWindow::setTrashForTests([this](const QString &path) { return trash(path); });
}

void ResizeTests::init()
{
    {
        QSettings settings;
        settings.remove("options");
    }
    // There is no display to ask for a color space
    setOption("colorspaceconversion", 2);
    trash.reset();
}

void ResizeTests::cleanup()
{
    // Whatever a failed test left open
    QList<QPointer<QWidget>> left;
    const auto widgets = QApplication::topLevelWidgets();
    for (QWidget *widget : widgets)
        left.append(widget);
    for (const QPointer<QWidget> &widget : left) {
        if (!widget)
            continue;
        if (auto *window = qobject_cast<MainWindow *>(widget.data()))
            closeWindow(window);
        else if (qobject_cast<QDialog *>(widget.data()) && widget->isVisible())
            widget->close();
    }
    QCoreApplication::processEvents();
}

void ResizeTests::cleanupTestCase()
{
    MainWindow::setTrashForTests(nullptr);
}

void ResizeTests::setOption(const QString &key, const QVariant &value)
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

void ResizeTests::closeWindow(MainWindow *window)
{
    auto &actionManager = qvApp->getActionManager();
    const auto menus = window->findChildren<QMenu *>();
    for (const QMenu *menu : menus)
        actionManager.untrackClonedActions(menu);
    actionManager.untrackClonedActions(window->menuBar());
    qvApp->deleteFromLastActiveWindows(window);
    delete window;
}

QStringList ResizeTests::makeFolder(const QString &name, const QList<QSize> &sizes,
                                    const char *format)
{
    const QString folder = dataDir.filePath(name);
    QDir().mkpath(folder);
    QStringList paths;
    for (int i = 0; i < sizes.size(); ++i) {
        const QString path =
                QDir(folder).filePath(QStringLiteral("IMG_%1.%2").arg(i + 1).arg(format));
        if (!scene(sizes.at(i)).save(path, nullptr, 90))
            return {};
        paths << path;
    }
    return paths;
}

void ResizeTests::useTrash(BomResizer &resizer)
{
    resizer.setTrash([this](const QString &path) { return trash(path); });
}

BomResizer::Result ResizeTests::runJob(BomResizer &resizer, const BomResizer::Job &job)
{
    BomResizer::Result result;
    bool done = false;
    const auto connection = QObject::connect(&resizer, &BomResizer::finished,
                                             [&](const BomResizer::Result &finished) {
                                                 result = finished;
                                                 done = true;
                                             });
    resizer.start(job);
    if (!QTest::qWaitFor([&]() { return done; }, 10000))
        qWarning("The job didn't finish");
    QObject::disconnect(connection);
    return result;
}

BomResizer::UndoResult ResizeTests::undoJob(BomResizer &resizer, quint64 id)
{
    BomResizer::UndoResult result;
    bool done = false;
    const auto connection = QObject::connect(&resizer, &BomResizer::undone,
                                             [&](const BomResizer::UndoResult &undone) {
                                                 result = undone;
                                                 done = true;
                                             });
    resizer.undo(id);
    // Nothing to undo: nothing comes back
    if (resizer.isUndoing() && !QTest::qWaitFor([&]() { return done; }, 10000))
        qWarning("Undo didn't finish");
    QObject::disconnect(connection);
    return result;
}

BomResizer::Item ResizeTests::itemFor(BomResizer &resizer, const QString &path,
                                      const Settings &settings)
{
    const Photo photo = PhotoResize::readPhoto(path, resizer.identityFunction());
    return { photo.path,     photo.identity,
             photo.size,     PhotoResize::outputFor(photo, settings),
             photo.baseName, PhotoResize::outputSuffix(photo, settings) };
}

BomResizer::Job ResizeTests::jobFor(BomResizer &resizer, const QStringList &paths,
                                    const Settings &settings)
{
    BomResizer::Job job;
    job.replaceOriginals = settings.replaceOriginal;
    for (const QString &path : paths)
        job.items << itemFor(resizer, path, settings);
    return job;
}

BomResizeWindow::Source ResizeTests::sourceFor(const QString &path, const QStringList &folder)
{
    BomResizeWindow::Source source;
    source.photo = PhotoResize::readPhoto(path);
    source.thumbnail = QImage(path).scaled(160, 160, Qt::KeepAspectRatioByExpanding);
    source.folder = folder;
    return source;
}

BomResizeWindow *ResizeTests::openWindow(BomResizer &resizer, const QString &path,
                                         const QStringList &folder)
{
    auto *window = new BomResizeWindow(nullptr, sourceFor(path, folder), &resizer);
    window->show();
    if (!QTest::qWaitForWindowExposed(window))
        qWarning("The window didn't show");
    if (!QTest::qWaitFor([window]() { return window->isReady(); }, 5000))
        qWarning("The window didn't read its photo");
    return window;
}

QMessageBox *ResizeTests::messageBox()
{
    QMessageBox *found = nullptr;
    const bool shown = QTest::qWaitFor(
            [&]() {
                const auto widgets = QApplication::allWidgets();
                for (QWidget *widget : widgets) {
                    auto *box = qobject_cast<QMessageBox *>(widget);
                    if (box && box->isVisible()) {
                        found = box;
                        return true;
                    }
                }
                return false;
            },
            2000);
    return shown ? found : nullptr;
}

void ResizeTests::sizesFromChoices()
{
    Settings settings;
    const QSize photo(2976, 1600);
    settings.preset = Preset::Long2048;
    QCOMPARE(PhotoResize::targetSize(photo, settings), QSize(2048, 1101));
    settings.preset = Preset::Long1080;
    QCOMPARE(PhotoResize::targetSize(photo, settings), QSize(1080, 581));
    settings.preset = Preset::Half;
    QCOMPARE(PhotoResize::targetSize(photo, settings), QSize(1488, 800));
    settings.preset = Preset::Custom;
    settings.customValue = 1600;
    QCOMPARE(PhotoResize::targetSize(photo, settings), QSize(1600, 860));
    settings.unit = PhotoResize::Unit::Percent;
    settings.customValue = 25;
    QCOMPARE(PhotoResize::targetSize(photo, settings), QSize(744, 400));

    // Portrait: the long edge is the height, and it is exactly the size asked for
    settings = Settings();
    settings.preset = Preset::Long1080;
    QCOMPARE(PhotoResize::targetSize(QSize(1280, 1824), settings), QSize(758, 1080));
    settings.preset = Preset::Long2048;
    QCOMPARE(PhotoResize::targetSize(QSize(3001, 4001), settings), QSize(1536, 2048));
    // A sliver never goes to nothing
    settings.preset = Preset::Long1080;
    QCOMPARE(PhotoResize::targetSize(QSize(6000, 2), settings), QSize(1080, 1));

    // Quality presets
    QCOMPARE(PhotoResize::jpegQuality(PhotoResize::Quality::Best), 95);
    QCOMPARE(PhotoResize::jpegQuality(PhotoResize::Quality::High), 85);
    QCOMPARE(PhotoResize::jpegQuality(PhotoResize::Quality::Medium), 70);
}

void ResizeTests::neverEnlarges()
{
    Settings settings;
    settings.preset = Preset::Long2048;
    QCOMPARE(PhotoResize::targetSize(QSize(1920, 1080), settings), QSize(1920, 1080));
    settings.preset = Preset::Long1080;
    QCOMPARE(PhotoResize::targetSize(QSize(1080, 720), settings), QSize(1080, 720));
    settings.preset = Preset::Custom;
    settings.customValue = 5000;
    QCOMPARE(PhotoResize::targetSize(QSize(1920, 1080), settings), QSize(1920, 1080));
    settings.unit = PhotoResize::Unit::Percent;
    settings.customValue = 100;
    QCOMPARE(PhotoResize::targetSize(QSize(1920, 1080), settings), QSize(1920, 1080));
    settings.customValue = 0;
    QCOMPARE(PhotoResize::targetSize(QSize(1920, 1080), settings), QSize(1920, 1080));

    Photo photo;
    photo.size = QSize(1600, 900);
    photo.resizable = true;
    settings = Settings();
    QVERIFY(!PhotoResize::shrinks(photo, settings));
    settings.preset = Preset::Half;
    QVERIFY(PhotoResize::shrinks(photo, settings));
    // An animation or a drawing never changes
    photo.resizable = false;
    QVERIFY(!PhotoResize::shrinks(photo, settings));

    // What a photo is made into when it is written: the size worked out, unless the photo took
    // another shape since, then its own shape; in every branch never larger in either edge
    QCOMPARE(PhotoResize::fittedSize(QSize(2976, 1600), QSize(2048, 1101)), QSize(2048, 1101));
    QCOMPARE(PhotoResize::fittedSize(QSize(3001, 2001), QSize(1501, 1001)), QSize(1501, 1001));
    const QSize turned = PhotoResize::fittedSize(QSize(1600, 2976), QSize(2048, 1101));
    QCOMPARE(turned.height(), 1101);
    QVERIFY(turned.width() == 591 || turned.width() == 592);
    // The same shape but smaller now (planned from 80 × 60, 39 × 30 by then): itself, not 40 × 30
    QCOMPARE(PhotoResize::fittedSize(QSize(39, 30), QSize(40, 30)), QSize(39, 30));
    QCOMPARE(PhotoResize::fittedSize(QSize(400, 300), QSize(2048, 1101)), QSize(400, 300));
    QCOMPARE(PhotoResize::fittedSize(QSize(300, 400), QSize(2048, 1536)), QSize(300, 400));
    QCOMPARE(PhotoResize::fittedSize(QSize(100, 100), QSize()), QSize(100, 100));
    QVERIFY(!PhotoResize::fittedSize(QSize(), QSize(100, 100)).isValid());
    for (const QSize &shown : { QSize(1, 1), QSize(7, 3), QSize(39, 30), QSize(1000, 2) }) {
        for (const QSize &wanted : { QSize(40, 30), QSize(2, 1), QSize(5000, 3), QSize(1, 999) }) {
            const QSize fitted = PhotoResize::fittedSize(shown, wanted);
            QVERIFY(fitted.width() <= shown.width() && fitted.height() <= shown.height());
            QVERIFY(fitted.width() >= 1 && fitted.height() >= 1);
        }
    }
}

void ResizeTests::kindsOfFile()
{
    Photo jpeg;
    jpeg.format = "jpeg";
    jpeg.suffix = "JPG";
    Photo png;
    png.format = "png";
    png.suffix = "png";
    Photo webp;
    webp.format = "webp";
    webp.suffix = "webp";
    Settings settings;

    QCOMPARE(PhotoResize::outputFormat(jpeg, settings), QByteArray("jpeg"));
    // The extension as the photo writes it
    QCOMPARE(PhotoResize::outputSuffix(jpeg, settings), QStringLiteral("JPG"));
    QCOMPARE(PhotoResize::outputFormat(png, settings), QByteArray("png"));
    QCOMPARE(PhotoResize::outputSuffix(png, settings), QStringLiteral("png"));
    // A kind the writer can't keep becomes a JPEG
    QCOMPARE(PhotoResize::outputFormat(webp, settings), QByteArray("jpeg"));
    QCOMPARE(PhotoResize::outputSuffix(webp, settings), QStringLiteral("jpg"));
    // Asked for JPEG: PNG and HEIC change their extension, a JPEG keeps its own
    settings.toJpeg = true;
    QCOMPARE(PhotoResize::outputFormat(png, settings), QByteArray("jpeg"));
    QCOMPARE(PhotoResize::outputSuffix(png, settings), QStringLiteral("jpg"));
    Photo heic;
    heic.format = "heif";
    heic.suffix = "HEIC";
    QCOMPARE(PhotoResize::outputSuffix(heic, settings), QStringLiteral("jpg"));
    QCOMPARE(PhotoResize::outputSuffix(jpeg, settings), QStringLiteral("JPG"));

    QCOMPARE(PhotoResize::normalizedFormat("JPG"), QByteArray("jpeg"));
    QCOMPARE(PhotoResize::normalizedFormat("tif"), QByteArray("tiff"));
    QCOMPARE(PhotoResize::normalizedFormat("heif"), QByteArray("heic"));
    QVERIFY(PhotoResize::isLossy("jpeg"));
    QVERIFY(PhotoResize::isLossy("heic"));
    QVERIFY(!PhotoResize::isLossy("png"));
    QVERIFY(PhotoResize::canKeepFormat("jpeg"));
    QVERIFY(PhotoResize::canKeepFormat("png"));
    QVERIFY(!PhotoResize::canKeepFormat("webp"));
    QVERIFY(!PhotoResize::canKeepFormat("gif"));
    QVERIFY(!PhotoResize::canKeepFormat("bmp"));
}

void ResizeTests::copyNames()
{
    const QStringList photos = makeFolder("names", { QSize(400, 300) });
    QVERIFY(!photos.isEmpty());
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    Photo photo = PhotoResize::readPhoto(photos.at(0));
    Settings settings;
    const auto takenIn = [](const QStringList &names) {
        return [names](const QString &name) { return names.contains(name); };
    };
    QCOMPARE(PhotoResize::copyName(photo, settings, takenIn(PhotoResize::namesIn(folder))),
             QStringLiteral("IMG_1 (smaller).jpg"));
    // Taken (a file, and a link to nothing): the next number
    QFile taken(QDir(folder).filePath("IMG_1 (smaller).jpg"));
    QVERIFY(taken.open(QIODevice::WriteOnly));
    taken.close();
    QVERIFY(QFile::link(QDir(folder).filePath("nowhere"),
                        QDir(folder).filePath("IMG_1 (smaller 2).jpg")));
    QCOMPARE(PhotoResize::copyName(photo, settings, takenIn(PhotoResize::namesIn(folder))),
             QStringLiteral("IMG_1 (smaller 3).jpg"));
    // A PNG turned into a JPEG
    Photo png = photo;
    png.format = "png";
    png.suffix = "png";
    png.baseName = "Shot";
    settings.toJpeg = true;
    QCOMPARE(PhotoResize::copyName(png, settings, {}), QStringLiteral("Shot (smaller).jpg"));
    QCOMPARE(PhotoResize::copyFileName("Shot", "png", 3), QStringLiteral("Shot (smaller 3).png"));
    QCOMPARE(PhotoResize::copyFileName("README", QString(), 1), QStringLiteral("README (smaller)"));
}

void ResizeTests::readsHeadersOnly()
{
    const QStringList photos = makeFolder("headers", { QSize(640, 480) }, "png");
    QVERIFY(!photos.isEmpty());
    const Photo photo = PhotoResize::readPhoto(
            photos.at(0), [](const QString &path) { return QStringLiteral("id:") + path; });
    QCOMPARE(photo.size, QSize(640, 480));
    QCOMPARE(photo.format, QByteArray("png"));
    QCOMPARE(photo.fileName, QStringLiteral("IMG_1.png"));
    QCOMPARE(photo.baseName, QStringLiteral("IMG_1"));
    QCOMPARE(photo.bytes, QFileInfo(photos.at(0)).size());
    QCOMPARE(photo.identity, QStringLiteral("id:") + photos.at(0));
    QVERIFY(photo.resizable);
    // Qt's writer keeps no metadata
    QVERIFY(!photo.metadataKept);

    // A drawing has no pixels to shrink; something unreadable neither
    const QString svg = dataDir.filePath("headers/drawing.svg");
    QFile svgFile(svg);
    QVERIFY(svgFile.open(QIODevice::WriteOnly));
    svgFile.write("<svg xmlns='http://www.w3.org/2000/svg' width='300' height='200'>"
                  "<rect width='300' height='200' fill='#7FA6C9'/></svg>");
    svgFile.close();
    QVERIFY(!PhotoResize::readPhoto(svg).resizable);
    const QString text = dataDir.filePath("headers/notes.jpg");
    QFile textFile(text);
    QVERIFY(textFile.open(QIODevice::WriteOnly));
    textFile.write("not a photo");
    textFile.close();
    QVERIFY(!PhotoResize::readPhoto(text).resizable);
}

void ResizeTests::qtWriterMakesTheSize()
{
    const QStringList photos = makeFolder("qtwriter", { QSize(1200, 800) });
    QVERIFY(!photos.isEmpty());
    PhotoResize::Output output;
    output.size = QSize(601, 401);
    output.format = "jpeg";
    QString error;
    QMap<int, int> bytes;
    for (const int quality : { 95, 85, 70 }) {
        output.quality = quality;
        bool kept = true;
        const QByteArray data = PhotoResize::encodeWithQt(photos.at(0), output, &error, &kept);
        QVERIFY2(!data.isEmpty(), qPrintable(error));
        QVERIFY(!kept);
        QImage image;
        QVERIFY(image.loadFromData(data, "JPEG"));
        QCOMPARE(image.size(), QSize(601, 401));
        bytes.insert(quality, data.size());
    }
    // Lower quality, fewer bytes
    QVERIFY(bytes.value(95) > bytes.value(85));
    QVERIFY(bytes.value(85) > bytes.value(70));

    // A see-through PNG made a JPEG shows white where it was clear, not black
    QImage clear(200, 100, QImage::Format_ARGB32);
    clear.fill(Qt::transparent);
    {
        QPainter painter(&clear);
        painter.fillRect(QRect(0, 0, 100, 100), QColor("#7FA6C9"));
    }
    const QString png = dataDir.filePath("qtwriter/clear.png");
    QVERIFY(clear.save(png));
    output.size = QSize(100, 50);
    const QByteArray data = PhotoResize::encodeWithQt(png, output, &error);
    QImage flat;
    QVERIFY(flat.loadFromData(data, "JPEG"));
    QVERIFY(qGray(flat.pixel(90, 25)) > 240);
    QVERIFY(qGray(flat.pixel(10, 25)) < 200);

    // Asked for more than the photo has (it changed since): never larger
    output.size = QSize(2400, 1600);
    QImage capped;
    QVERIFY(capped.loadFromData(PhotoResize::encodeWithQt(photos.at(0), output, &error), "JPEG"));
    QCOMPARE(capped.size(), QSize(1200, 800));

    // Something unreadable says why
    QVERIFY(PhotoResize::encodeWithQt(dataDir.filePath("qtwriter/missing.jpg"), output, &error)
                    .isEmpty());
    QVERIFY(!error.isEmpty());
}

void ResizeTests::savesCopiesAndUndoes()
{
    const QStringList photos = makeFolder("copies", { QSize(1600, 1200), QSize(1000, 1500) });
    QVERIFY(photos.size() == 2);
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray first = digest(photos.at(0));
    Settings settings;
    settings.preset = Preset::Half;

    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    QList<int> progress;
    connect(&resizer, &BomResizer::progressed, this,
            [&progress](int done, int total) { progress << done * 100 + total; });
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QVERIFY(!result.stopped);
    QVERIFY(!result.replaceJob);
    QCOMPARE(result.copies, 2);
    QCOMPARE(result.done(), 2);
    QVERIFY(result.undoable);
    QVERIFY(result.failures.isEmpty());
    QCOMPARE(progress, QList<int>({ 102, 202 }));
    QCOMPARE(BomResizer::doneText(result), QStringLiteral("Saved 2 Copies"));

    // Beside their photos, made smaller, and nothing else: no hidden files left
    QCOMPARE(filesIn(folder),
             QStringList(
                     { "IMG_1 (smaller).jpg", "IMG_1.jpg", "IMG_2 (smaller).jpg", "IMG_2.jpg" }));
    QCOMPARE(QImage(QDir(folder).filePath("IMG_1 (smaller).jpg")).size(), QSize(800, 600));
    QCOMPARE(QImage(QDir(folder).filePath("IMG_2 (smaller).jpg")).size(), QSize(500, 750));
    QCOMPARE(digest(photos.at(0)), first);
    QCOMPARE(result.copySources, photos);

    // Undo takes the copies away and leaves the photos
    QVERIFY(resizer.canUndo(result.id));
    const BomResizer::UndoResult undone = undoJob(resizer, result.id);
    QCOMPARE(undone.undone, 2);
    QCOMPARE(undone.left, 0);
    QCOMPARE(undone.retryId, quint64(0));
    QCOMPARE(undone.copySources, photos);
    QCOMPARE(filesIn(folder), QStringList({ "IMG_1.jpg", "IMG_2.jpg" }));
    // Once
    QVERIFY(!resizer.canUndo(result.id));
    QCOMPARE(undoJob(resizer, result.id).undone, 0);

    // One copy: its own words
    QCOMPARE(BomResizer::doneText(runJob(resizer, jobFor(resizer, { photos.at(0) }, settings))),
             QStringLiteral("Saved a Copy"));
}

void ResizeTests::copyTakesTheNextFreeName()
{
    const QStringList photos = makeFolder("collide", { QSize(800, 600) }, "png");
    QVERIFY(!photos.isEmpty());
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    // Names taken by a file and by a link to nothing
    QFile taken(QDir(folder).filePath("IMG_1 (smaller).png"));
    QVERIFY(taken.open(QIODevice::WriteOnly));
    taken.write("mine");
    taken.close();
    QVERIFY(QFile::link(QDir(folder).filePath("nowhere"),
                        QDir(folder).filePath("IMG_1 (smaller 2).png")));

    Settings settings;
    settings.preset = Preset::Half;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(result.copies, 1);
    QCOMPARE(QFileInfo(result.copyPaths.value(0)).fileName(),
             QStringLiteral("IMG_1 (smaller 3).png"));
    QCOMPARE(QImage(result.copyPaths.value(0)).size(), QSize(400, 300));
    // The files that were there are as they were
    QFile mine(QDir(folder).filePath("IMG_1 (smaller).png"));
    QVERIFY(mine.open(QIODevice::ReadOnly));
    QCOMPARE(mine.readAll(), QByteArray("mine"));

    // Turned into a JPEG, the copy is a .jpg
    settings.toJpeg = true;
    const BomResizer::Result jpeg = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(QFileInfo(jpeg.copyPaths.value(0)).fileName(), QStringLiteral("IMG_1 (smaller).jpg"));
    QCOMPARE(magic(jpeg.copyPaths.value(0)), QByteArray("ffd8ff"));
}

void ResizeTests::undoLeavesChangedCopies()
{
    const QStringList photos = makeFolder("changedcopy", { QSize(800, 600), QSize(900, 600) });
    QVERIFY(photos.size() == 2);
    Settings settings;
    settings.preset = Preset::Half;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(result.copies, 2);
    // Someone edits the first copy meanwhile: Undo keeps it, and has nothing to try again
    QFile edited(result.copyPaths.at(0));
    QVERIFY(edited.open(QIODevice::Append));
    edited.write("edited");
    edited.close();
    const BomResizer::UndoResult undone = undoJob(resizer, result.id);
    QCOMPARE(undone.undone, 1);
    QCOMPARE(undone.left, 1);
    QCOMPARE(undone.retryId, quint64(0));
    QVERIFY(QFile::exists(result.copyPaths.at(0)));
    QVERIFY(!QFile::exists(result.copyPaths.at(1)));
    QCOMPARE(BomResizer::undoLeftText(undone), QStringLiteral("Couldn't undo all of it"));
    BomResizer::UndoResult none;
    none.left = 1;
    QCOMPARE(BomResizer::undoLeftText(none), QStringLiteral("Couldn't undo it"));
}

void ResizeTests::replacesThroughTheTrashAndUndoes()
{
    const QStringList photos = makeFolder("replace", { QSize(1600, 1000), QSize(600, 400) });
    QVERIFY(photos.size() == 2);
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray original = digest(photos.at(0));
    QFile::setPermissions(photos.at(0), QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup);
    const QFile::Permissions permissions = QFileInfo(photos.at(0)).permissions();

    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, { photos.at(0) }, settings));
    QCOMPARE(result.replaced, 1);
    QCOMPARE(result.copies, 0);
    QVERIFY(result.replaceJob);
    QVERIFY(result.undoable);
    QCOMPARE(result.replacedSources, QStringList(photos.at(0)));
    QCOMPARE(result.replacedOutputs, QStringList(photos.at(0)));
    QCOMPARE(BomResizer::doneText(result), QStringLiteral("Resized"));

    // The original went to the Trash from its own path (so the Trash keeps its name and folder to
    // put it back to), the smaller photo has its name (and its permissions), and nothing else is
    // left beside it
    QCOMPARE(trash.asked, QStringList(photos.at(0)));
    const QString inTrash = trash.lastMoved();
    QCOMPARE(QFileInfo(inTrash).fileName(), QStringLiteral("IMG_1.jpg"));
    QCOMPARE(digest(inTrash), original);
    QCOMPARE(QImage(photos.at(0)).size(), QSize(800, 500));
    QCOMPARE(QFileInfo(photos.at(0)).permissions(), permissions);
    QCOMPARE(filesIn(folder), QStringList({ "IMG_1.jpg", "IMG_2.jpg" }));

    // Undo puts the original back and the smaller one goes
    const BomResizer::UndoResult undone = undoJob(resizer, result.id);
    QCOMPARE(undone.undone, 1);
    QCOMPARE(undone.restoredSources, QStringList(photos.at(0)));
    QCOMPARE(undone.removedOutputs, QStringList(photos.at(0)));
    QCOMPARE(digest(photos.at(0)), original);
    QVERIFY(!QFile::exists(inTrash));
    QCOMPARE(filesIn(folder), QStringList({ "IMG_1.jpg", "IMG_2.jpg" }));

    // Another item at its place in the Trash by then: nothing moves
    const BomResizer::Result again = runJob(resizer, jobFor(resizer, { photos.at(0) }, settings));
    QCOMPARE(again.replaced, 1);
    const QString secondInTrash = trash.lastMoved();
    QVERIFY(secondInTrash != inTrash);
    QVERIFY(QFile::remove(secondInTrash));
    QVERIFY(scene(QSize(50, 50)).save(secondInTrash));
    const QByteArray smaller = digest(photos.at(0));
    const BomResizer::UndoResult refused = undoJob(resizer, again.id);
    QCOMPARE(refused.undone, 0);
    QCOMPARE(refused.left, 1);
    // Said what was found where it was looked for, never "its original", and not kept to try
    // again (its place isn't checked to hold it any more)
    QCOMPARE(refused.retryId, quint64(0));
    QVERIFY(!resizer.canUndo(again.id));
    QCOMPARE(refused.recovery.size(), 2);
    QVERIFY(refused.recovery.at(0).contains(QDir::toNativeSeparators(secondInTrash)));
    QVERIFY(refused.recovery.at(0).contains(QStringLiteral("a file Bom couldn't check")));
    QCOMPARE(refused.recovery.at(1),
             QStringLiteral("IMG_1.jpg: its original's location is unknown"));
    QCOMPARE(digest(photos.at(0)), smaller);

    // Several at once: "Resized 2 Photos"
    BomResizer::Result two;
    two.replaceJob = true;
    two.replaced = 2;
    QCOMPARE(BomResizer::doneText(two), QStringLiteral("Resized 2 Photos"));
}

void ResizeTests::trashRefusingOneSavesThatOneAsACopy()
{
    // The Trash takes B but not A: A stays and gets a copy, B is replaced, and nothing is ever
    // replaced for good (the review's mixed case)
    const QStringList photos = makeFolder("mixed", { QSize(1200, 800), QSize(1000, 800) }, "png");
    QVERIFY(photos.size() == 2);
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray a = digest(photos.at(0));
    const QByteArray b = digest(photos.at(1));
    trash.refuse = QStringList("IMG_1.png");

    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(result.replaced, 1);
    QCOMPARE(result.copies, 1);
    QVERIFY(result.undoable);
    QVERIFY(result.failures.isEmpty());
    QCOMPARE(trash.asked, photos);
    QCOMPARE(result.trashCopies, 1);
    QCOMPARE(digest(photos.at(0)), a);
    QCOMPARE(QImage(photos.at(1)).size(), QSize(500, 400));
    QCOMPARE(filesIn(folder), QStringList({ "IMG_1 (smaller).png", "IMG_1.png", "IMG_2.png" }));
    QCOMPARE(BomResizer::doneText(result), QStringLiteral("Resized 1, saved 1 as copies"));

    // Undo: A's copy goes, B comes back
    const BomResizer::UndoResult undone = undoJob(resizer, result.id);
    QCOMPARE(undone.undone, 2);
    QCOMPARE(digest(photos.at(0)), a);
    QCOMPARE(digest(photos.at(1)), b);
    QCOMPARE(filesIn(folder), QStringList({ "IMG_1.png", "IMG_2.png" }));
}

void ResizeTests::noTrashSavesCopies()
{
    // A folder without a Trash (a Synology Drive folder): nothing is replaced, for good or
    // otherwise; each original stays as it is, each photo gets a copy, and the note says why
    const QStringList photos = makeFolder("notrash", { QSize(1200, 800), QSize(1000, 700) });
    QVERIFY(photos.size() == 2);
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray first = digest(photos.at(0));
    trash.refuseAll = true;

    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QVERIFY(!messageBox());
    QCOMPARE(trash.asked, photos);
    QCOMPARE(result.replaced, 0);
    QCOMPARE(result.copies, 2);
    QVERIFY(result.undoable);
    QCOMPARE(digest(photos.at(0)), first);
    QCOMPARE(filesIn(folder),
             QStringList(
                     { "IMG_1 (smaller).jpg", "IMG_1.jpg", "IMG_2 (smaller).jpg", "IMG_2.jpg" }));
    QCOMPARE(BomResizer::doneText(result),
             QStringLiteral("Couldn't use the Trash, so saved 2 copies"));
    QCOMPARE(result.trashCopies, 2);
    BomResizer::Result one = result;
    one.copies = 1;
    one.trashCopies = 1;
    QCOMPARE(BomResizer::doneText(one), QStringLiteral("Couldn't use the Trash, so saved a copy"));
    QCOMPARE(undoJob(resizer, result.id).undone, 2);
    QCOMPARE(filesIn(folder), QStringList({ "IMG_1.jpg", "IMG_2.jpg" }));
}

void ResizeTests::trashThatCantSayWhereSaysSo()
{
    // The Trash took it, from its own path, but can't say which item it is: the smaller photo
    // takes its place, no Undo could find it, and the note says to look for it there
    const QStringList photos = makeFolder("silent", { QSize(1200, 800) });
    QVERIFY(!photos.isEmpty());
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    trash.silent = true;
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(result.replaced, 1);
    QVERIFY(!result.undoable);
    QCOMPARE(trash.asked, photos);
    // Exactly that, and no place given for it
    QCOMPARE(result.notes,
             QStringList("IMG_1.jpg: The original went to the Trash, but which item it is there "
                         "couldn't be told; look for it in the Trash."));
    QVERIFY(result.recovery.isEmpty());
    QVERIFY(result.failures.isEmpty());
    QCOMPARE(BomResizer::doneText(result), QStringLiteral("Resized"));
    QCOMPARE(filesIn(folder), QStringList("IMG_1.jpg"));
    QCOMPARE(QImage(photos.at(0)).size(), QSize(600, 400));
    QVERIFY(QFile::exists(trash.lastMoved()));
}

void ResizeTests::swapDuringTheTrashStepIsCaught()
{
    // Another app writes its own file at the photo's name right after the original went to the
    // Trash: that file is never moved, the smaller photo is a copy, and the original stays in the
    // Trash, said where; Undo never puts it over that file, keeps trying, and brings it back once
    // the name is free
    const QStringList photos = makeFolder("swapname", { QSize(1200, 800) });
    QVERIFY(!photos.isEmpty());
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray original = digest(photos.at(0));
    const QString target = photos.at(0);
    trash.after = [target](const QString &, const QString &) { scene(QSize(67, 51)).save(target); };
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    trash.after = nullptr;
    QCOMPARE(trash.asked, photos);
    QCOMPARE(result.replaced, 0);
    QCOMPARE(result.copies, 1);
    QVERIFY(result.undoable);
    const QString inTrash = trash.lastMoved();
    QCOMPARE(digest(inTrash), original);
    QCOMPARE(result.recovery,
             QStringList(QStringLiteral("IMG_1.jpg: its original is at ")
                         + QDir::toNativeSeparators(inTrash)));
    QCOMPARE(result.notes,
             QStringList("IMG_1.jpg: It couldn't take the original's place, so a copy was saved."));
    const QByteArray theirs = digest(photos.at(0));
    QCOMPARE(QImage(photos.at(0)).size(), QSize(67, 51));
    QCOMPARE(QImage(result.copyPaths.value(0)).size(), QSize(600, 400));

    // Undo: the copy goes; the original waits for its name
    const BomResizer::UndoResult undone = undoJob(resizer, result.id);
    QCOMPARE(undone.undone, 1);
    QCOMPARE(undone.left, 1);
    QVERIFY(undone.retryId != 0);
    QVERIFY(undone.recovery.at(0).contains(QDir::toNativeSeparators(inTrash)));
    QCOMPARE(undone.failures, QStringList("IMG_1.jpg: Another file has its name now."));
    QCOMPARE(digest(photos.at(0)), theirs);
    QCOMPARE(digest(inTrash), original);
    QVERIFY(QFile::remove(photos.at(0)));
    QCOMPARE(undoJob(resizer, undone.retryId).undone, 1);
    QCOMPARE(digest(photos.at(0)), original);
    QCOMPARE(filesIn(folder), QStringList("IMG_1.jpg"));

    // Another app's file at the photo's name just as the Trash takes it (the original kept
    // elsewhere): the Trash's item isn't taken for the original, nor said to be it, and has no
    // Undo; the smaller photo takes the name
    const QStringList others = makeFolder("swapaside", { QSize(1200, 800) });
    const QString kept = QFileInfo(others.at(0)).absolutePath() + QStringLiteral("/kept.jpg");
    trash.before = [kept](const QString &path) {
        BomResizer::exclusiveRename(path, kept);
        scene(QSize(67, 51)).save(path, "JPG");
    };
    const QByteArray otherOriginal = digest(others.at(0));
    const BomResizer::Result second = runJob(resizer, jobFor(resizer, others, settings));
    trash.before = nullptr;
    QCOMPARE(trash.lastAsked(), others.at(0));
    QCOMPARE(second.replaced, 1);
    QVERIFY(!second.undoable);
    QCOMPARE(second.notes.size(), 1);
    QVERIFY(second.notes.at(0).contains(QStringLiteral("look for it in the Trash")));
    QCOMPARE(second.recovery.size(), 1);
    QVERIFY(second.recovery.at(0).contains(QStringLiteral("a file Bom couldn't check is at")));
    QVERIFY(!second.recovery.join(' ').contains(QStringLiteral("its original is at")));
    QCOMPARE(QImage(trash.lastMoved()).size(), QSize(67, 51));
    QCOMPARE(QImage(others.at(0)).size(), QSize(600, 400));
    QCOMPARE(digest(kept), otherOriginal);
}

void ResizeTests::trashRefusingAfterASwapTouchesNothing()
{
    // Another app writes its own file at the photo's name, then the Trash refuses: nothing has
    // moved, that file stays, and the smaller photo of the original as read is a copy
    const QStringList photos = makeFolder("swaprefuse", { QSize(1200, 800) });
    QVERIFY(!photos.isEmpty());
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QString target = photos.at(0);
    trash.refuseAll = true;
    trash.before = [target](const QString &) {
        QFile::remove(target);
        scene(QSize(67, 51)).save(target);
    };
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(trash.asked, photos);
    QCOMPARE(result.replaced, 0);
    QCOMPARE(result.copies, 1);
    QCOMPARE(result.trashCopies, 1);
    QVERIFY(result.failures.isEmpty());
    QVERIFY(result.recovery.isEmpty());
    QCOMPARE(QImage(photos.at(0)).size(), QSize(67, 51));
    QCOMPARE(QImage(result.copyPaths.value(0)).size(), QSize(600, 400));
    QCOMPARE(filesIn(folder), QStringList({ "IMG_1 (smaller).jpg", "IMG_1.jpg" }));

    // Made a JPEG (IMG_1.png → IMG_1.jpg), and another app's file at IMG_1.jpg by the time the
    // Trash refuses: the original and that file stay, and the smaller photo is a copy
    const QStringList pngs = makeFolder("swaprefusepng", { QSize(1200, 800) }, "png");
    QVERIFY(!pngs.isEmpty());
    const QString pngFolder = QFileInfo(pngs.at(0)).absolutePath();
    const QByteArray png = digest(pngs.at(0));
    const QString jpeg = QDir(pngFolder).filePath("IMG_1.jpg");
    trash.before = [jpeg](const QString &) { scene(QSize(67, 51)).save(jpeg); };
    settings.toJpeg = true;
    const BomResizer::Result converted = runJob(resizer, jobFor(resizer, pngs, settings));
    QCOMPARE(converted.copies, 1);
    QCOMPARE(converted.trashCopies, 1);
    QCOMPARE(digest(pngs.at(0)), png);
    QCOMPARE(QImage(jpeg).size(), QSize(67, 51));
    QCOMPARE(filesIn(pngFolder), QStringList({ "IMG_1 (smaller).jpg", "IMG_1.jpg", "IMG_1.png" }));
}

void ResizeTests::replacedAsJpegTakesTheNewExtension()
{
    // a.png replaced by a JPEG is a.jpg (and "a (2).jpg" when a.jpg is another file's); Undo
    // keeps the two apart
    const QStringList photos = makeFolder("tojpeg", { QSize(1200, 800), QSize(1000, 800) }, "png");
    QVERIFY(photos.size() == 2);
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray a = digest(photos.at(0));
    QFile other(QDir(folder).filePath("IMG_2.jpg"));
    QVERIFY(other.open(QIODevice::WriteOnly));
    other.write("someone else's");
    other.close();

    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    settings.toJpeg = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(result.replaced, 2);
    // Each original went to the Trash under its own name, extension and all
    QCOMPARE(trash.asked, photos);
    const QString aJpeg = QDir(folder).filePath("IMG_1.jpg");
    const QString bJpeg = QDir(folder).filePath("IMG_2 (2).jpg");
    QCOMPARE(result.replacedSources, photos);
    QCOMPARE(result.replacedOutputs, QStringList({ aJpeg, bJpeg }));
    QCOMPARE(filesIn(folder), QStringList({ "IMG_1.jpg", "IMG_2 (2).jpg", "IMG_2.jpg" }));
    QCOMPARE(magic(aJpeg), QByteArray("ffd8ff"));
    QCOMPARE(QImage(aJpeg).size(), QSize(600, 400));
    QFile kept(QDir(folder).filePath("IMG_2.jpg"));
    QVERIFY(kept.open(QIODevice::ReadOnly));
    QCOMPARE(kept.readAll(), QByteArray("someone else's"));

    const BomResizer::UndoResult undone = undoJob(resizer, result.id);
    QCOMPARE(undone.undone, 2);
    QCOMPARE(undone.restoredSources, photos);
    QCOMPARE(undone.removedOutputs, QStringList({ aJpeg, bJpeg }));
    QCOMPARE(filesIn(folder), QStringList({ "IMG_1.png", "IMG_2.jpg", "IMG_2.png" }));
    QCOMPARE(digest(photos.at(0)), a);
}

void ResizeTests::failedInstallPutsTheOriginalBack()
{
    // The smaller photo can't take the photo's name once the original is in the Trash (a rename
    // refused, as Windows may), and the name is still free: the original, still the Trash's item,
    // goes back to it, the smaller photo is a copy, and the Trash is left as it was. Undo has only
    // the copy to take away.
    const QStringList photos = makeFolder("noinstall", { QSize(1200, 800) });
    QVERIFY(!photos.isEmpty());
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray original = digest(photos.at(0));
    const QString originalIdentity = BomResizer::fileIdentity(photos.at(0));
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    const QString target = photos.at(0);
    // Refuses the smaller photo's hidden file at the photo's name; then (changing) the Trash's
    // item is written to first
    std::atomic<bool> changing(false);
    QString inTrash;
    resizer.setRename([&](const QString &from, const QString &to) {
        if (to == target && QFileInfo(from).fileName().startsWith(QStringLiteral(".bom-resize-"))) {
            if (changing) {
                QFile item(trash.lastMoved());
                if (item.open(QIODevice::Append))
                    item.write("another app's edit");
            }
            return false;
        }
        return BomResizer::exclusiveRename(from, to);
    });
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(trash.asked, photos);
    inTrash = trash.lastMoved();
    QVERIFY(!QFile::exists(inTrash));
    QCOMPARE(digest(photos.at(0)), original);
    QVERIFY(BomResizer::sameFile(BomResizer::fileIdentity(photos.at(0)), originalIdentity));
    QCOMPARE(result.replaced, 0);
    QCOMPARE(result.copies, 1);
    QCOMPARE(result.trashCopies, 0);
    QVERIFY(result.undoable);
    QVERIFY(result.failures.isEmpty());
    QVERIFY(result.recovery.isEmpty());
    // Said as it is: not the Trash's doing
    QCOMPARE(BomResizer::doneText(result), QStringLiteral("Couldn't replace it, so saved a copy"));
    QCOMPARE(result.notes,
             QStringList("IMG_1.jpg: It couldn't take the original's place, so a copy was saved."));
    BomResizer::Result two = result;
    two.copies = 2;
    QCOMPARE(BomResizer::doneText(two), QStringLiteral("Couldn't replace them, so saved 2 copies"));
    QCOMPARE(filesIn(folder), QStringList({ "IMG_1 (smaller).jpg", "IMG_1.jpg" }));
    QCOMPARE(QImage(result.copyPaths.value(0)).size(), QSize(600, 400));
    const BomResizer::UndoResult undone = undoJob(resizer, result.id);
    QCOMPARE(undone.undone, 1);
    QCOMPARE(undone.removedCopies, result.copyPaths);
    QCOMPARE(filesIn(folder), QStringList("IMG_1.jpg"));

    // The Trash's item changed meanwhile: it is never put back nor said to be the original
    changing = true;
    const BomResizer::Result changed = runJob(resizer, jobFor(resizer, photos, settings));
    inTrash = trash.lastMoved();
    QVERIFY(QFile::exists(inTrash));
    QVERIFY(!QFile::exists(photos.at(0)));
    QCOMPARE(changed.copies, 1);
    QVERIFY(!changed.recovery.join(' ').contains(QStringLiteral("its original is at")));
    QCOMPARE(changed.recovery,
             QStringList({ QStringLiteral("IMG_1.jpg: a file Bom couldn't check is at ")
                                   + QDir::toNativeSeparators(inTrash),
                           QStringLiteral("IMG_1.jpg: its original's location is unknown") }));
}

void ResizeTests::failedPutBackFindingTheItemGoneSaysSo()
{
    // The smaller photo can't take the photo's name, and as the original would go back, its item
    // has left the Trash's place (another app, Finder): no stale place is given, nothing is kept
    // for the original's Undo, and the smaller photo is still a copy that Undo can take away
    const QStringList photos = makeFolder("putbackgone", { QSize(1200, 800) });
    QVERIFY(!photos.isEmpty());
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray original = digest(photos.at(0));
    const QString kept = QDir(folder).filePath(QStringLiteral("kept.jpg"));
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    const QString target = photos.at(0);
    const QString trashFolder = trash.folder;
    resizer.setRename([&](const QString &from, const QString &to) {
        // The smaller photo's hidden file to the photo's name: refused
        if (to == target && QFileInfo(from).fileName().startsWith(QStringLiteral(".bom-resize-")))
            return false;
        // The original's way back: its item moves away first
        if (to == target && from.startsWith(trashFolder))
            QFile::rename(from, kept);
        return BomResizer::exclusiveRename(from, to);
    });
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(trash.asked, photos);
    const QString inTrash = trash.lastMoved();
    QVERIFY(!QFile::exists(inTrash));
    QCOMPARE(digest(kept), original);
    QCOMPARE(result.copies, 1);
    QVERIFY(result.undoable);
    QCOMPARE(result.recovery, QStringList("IMG_1.jpg: its original's location is unknown"));
    QVERIFY(!result.recovery.join(' ').contains(QDir::toNativeSeparators(inTrash)));
    QCOMPARE(result.notes,
             QStringList("IMG_1.jpg: It couldn't take the original's place, so a copy was saved."));
    QCOMPARE(QImage(result.copyPaths.value(0)).size(), QSize(600, 400));

    // Undo has the copy alone to take away, and nothing to try again
    const BomResizer::UndoResult undone = undoJob(resizer, result.id);
    QCOMPARE(undone.undone, 1);
    QCOMPARE(undone.left, 0);
    QCOMPARE(undone.retryId, quint64(0));
    QCOMPARE(undone.removedCopies, result.copyPaths);
    QCOMPARE(filesIn(folder), QStringList("kept.jpg"));
}

void ResizeTests::undoFindingTheItemGoneSaysSo()
{
    // Undo (and so Try Again) can't move the original back, and its item has left the Trash's
    // place meanwhile: the smaller photo comes back to the photo's name, no stale place is given
    // for the original, and nothing is kept to try again with it
    const QStringList photos = makeFolder("undogone", { QSize(1200, 800) });
    QVERIFY(!photos.isEmpty());
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray original = digest(photos.at(0));
    const QString kept = QDir(folder).filePath(QStringLiteral("kept.jpg"));
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(result.replaced, 1);
    QVERIFY(result.undoable);
    const QString inTrash = trash.lastMoved();
    const QByteArray smaller = digest(photos.at(0));

    const QString target = photos.at(0);
    const QString trashFolder = trash.folder;
    resizer.setRename([&](const QString &from, const QString &to) {
        if (to == target && from.startsWith(trashFolder))
            QFile::rename(from, kept);
        return BomResizer::exclusiveRename(from, to);
    });
    const BomResizer::UndoResult undone = undoJob(resizer, result.id);
    QCOMPARE(undone.undone, 0);
    QCOMPARE(undone.left, 1);
    QCOMPARE(undone.retryId, quint64(0));
    QCOMPARE(undone.recovery, QStringList("IMG_1.jpg: its original's location is unknown"));
    QVERIFY(!undone.recovery.join(' ').contains(QDir::toNativeSeparators(inTrash)));
    QCOMPARE(undone.failures, QStringList("IMG_1.jpg: It couldn't be moved back."));
    QCOMPARE(digest(photos.at(0)), smaller);
    QCOMPARE(digest(kept), original);
    QVERIFY(!resizer.canUndo(result.id));
}

void ResizeTests::undoFindingTheItemReplacedLeavesItAlone()
{
    // Another app replaces the Trash's item while Undo sets the smaller photo aside: the item is
    // checked again right before it would move, so nothing is moved from the Trash to the photo's
    // name; the smaller photo comes back to it, and the original's place is unknown
    const QStringList photos = makeFolder("undoreplaced", { QSize(1200, 800) });
    QVERIFY(!photos.isEmpty());
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray original = digest(photos.at(0));
    const QString kept = QDir(folder).filePath(QStringLiteral("kept.jpg"));
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(result.replaced, 1);
    const QString inTrash = trash.lastMoved();
    const QByteArray smaller = digest(photos.at(0));

    QByteArray theirs;
    QStringList movedTo;
    resizer.setRename([&](const QString &from, const QString &to) {
        const bool moved = BomResizer::exclusiveRename(from, to);
        movedTo << to;
        if (moved && to.contains(QStringLiteral(".bom-resize-aside-")) && theirs.isEmpty())
            theirs = putTheirs(inTrash, kept);
        return moved;
    });
    const BomResizer::UndoResult undone = undoJob(resizer, result.id);
    QVERIFY(!theirs.isEmpty());
    QCOMPARE(undone.undone, 0);
    QCOMPARE(undone.left, 1);
    QCOMPARE(undone.retryId, quint64(0));
    QCOMPARE(undone.recovery,
             QStringList({ QStringLiteral("IMG_1.jpg: a file Bom couldn't check is at ")
                                   + QDir::toNativeSeparators(inTrash),
                           QStringLiteral("IMG_1.jpg: its original's location is unknown") }));
    // Nothing came from the Trash: their file is still there, the smaller photo is back at the
    // photo's name, and nothing hidden is left
    QCOMPARE(digest(inTrash), theirs);
    QCOMPARE(digest(photos.at(0)), smaller);
    QCOMPARE(digest(kept), original);
    QCOMPARE(filesIn(folder), QStringList({ "IMG_1.jpg", "kept.jpg" }));
    QCOMPARE(movedTo.size(), 2);
    QVERIFY(movedTo.at(0).contains(QStringLiteral(".bom-resize-aside-")));
    QCOMPARE(movedTo.at(1), photos.at(0));
}

void ResizeTests::undoFindingTheSmallerPhotoGoneSaysSo()
{
    // The smaller photo Undo set aside is gone (another app moved or removed it): with nothing at
    // its place, that place is unknown, never a file Bom couldn't check there. Once while it waits
    // to come back (the original can't go back), once right as it is set aside (then the original
    // goes back all the same).
    const QString unchecked = QStringLiteral("a file Bom couldn't check is at");
    const QString unknown = QStringLiteral("IMG_1.jpg: its smaller photo's location is unknown");
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;

    {
        const QStringList photos = makeFolder("smallergone", { QSize(1200, 800) });
        QVERIFY(!photos.isEmpty());
        const QString folder = QFileInfo(photos.at(0)).absolutePath();
        const QByteArray original = digest(photos.at(0));
        BomResizer resizer;
        resizer.setEncoder(&PhotoResize::encodeWithQt);
        useTrash(resizer);
        const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
        QCOMPARE(result.replaced, 1);
        const QString inTrash = trash.lastMoved();

        const QString target = photos.at(0);
        const QString trashFolder = trash.folder;
        QString aside;
        resizer.setRename([&](const QString &from, const QString &to) {
            if (to.contains(QStringLiteral(".bom-resize-aside-")))
                aside = to;
            if (to == target && from.startsWith(trashFolder)) {
                // The original can't go back, and the smaller photo set aside is gone meanwhile
                QFile::remove(aside);
                return false;
            }
            return BomResizer::exclusiveRename(from, to);
        });
        const BomResizer::UndoResult undone = undoJob(resizer, result.id);
        QVERIFY(!aside.isEmpty());
        QCOMPARE(undone.undone, 0);
        QCOMPARE(undone.left, 1);
        QCOMPARE(undone.recovery,
                 QStringList({ unknown,
                               QStringLiteral("IMG_1.jpg: its original is at ")
                                       + QDir::toNativeSeparators(inTrash) }));
        QVERIFY(!undone.recovery.join(' ').contains(unchecked));
        QCOMPARE(undone.failures, QStringList("IMG_1.jpg: It couldn't be moved back."));
        QCOMPARE(digest(inTrash), original);
        QVERIFY(filesIn(folder).isEmpty());
        // The original is still checked to be in the Trash: kept to try again, without the
        // smaller photo
        QVERIFY(undone.retryId != 0);
        resizer.setRename({});
        const BomResizer::UndoResult again = undoJob(resizer, undone.retryId);
        QCOMPARE(again.undone, 1);
        QCOMPARE(again.left, 0);
        QVERIFY(again.recovery.isEmpty());
        QCOMPARE(again.removedOutputs, QStringList(QString()));
        QCOMPARE(digest(photos.at(0)), original);
    }

    {
        const QStringList photos = makeFolder("smallergoneaside", { QSize(1200, 800) });
        QVERIFY(!photos.isEmpty());
        const QString folder = QFileInfo(photos.at(0)).absolutePath();
        const QByteArray original = digest(photos.at(0));
        BomResizer resizer;
        resizer.setEncoder(&PhotoResize::encodeWithQt);
        useTrash(resizer);
        const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
        QCOMPARE(result.replaced, 1);

        resizer.setRename([&](const QString &from, const QString &to) {
            const bool moved = BomResizer::exclusiveRename(from, to);
            // Gone the moment it took its hidden name
            if (moved && to.contains(QStringLiteral(".bom-resize-aside-")))
                QFile::remove(to);
            return moved;
        });
        const BomResizer::UndoResult undone = undoJob(resizer, result.id);
        QCOMPARE(undone.undone, 1);
        QCOMPARE(undone.left, 0);
        QCOMPARE(undone.recovery, QStringList(unknown));
        QCOMPARE(undone.restoredSources, QStringList(photos.at(0)));
        QCOMPARE(undone.removedOutputs, QStringList(QString()));
        QCOMPARE(digest(photos.at(0)), original);
        QCOMPARE(filesIn(folder), QStringList("IMG_1.jpg"));
    }
}

void ResizeTests::failedInstallOverAnotherFileKeepsTheOriginalInTheTrash()
{
    // Another app's file took the photo's name once the original went to the Trash: that file
    // stays, the original stays in the Trash, said where, the smaller photo is a copy, and Undo
    // takes the copy away and brings the original back once the name is free
    const QStringList photos = makeFolder("nameTaken", { QSize(1200, 800) });
    QVERIFY(!photos.isEmpty());
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray original = digest(photos.at(0));
    const QString target = photos.at(0);
    trash.after = [target](const QString &, const QString &) {
        QFile file(target);
        if (file.open(QIODevice::WriteOnly))
            file.write("another app's");
    };
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    trash.after = nullptr;
    QCOMPARE(trash.asked, photos);
    const QString inTrash = trash.lastMoved();
    QCOMPARE(digest(inTrash), original);
    QCOMPARE(result.copies, 1);
    QVERIFY(result.undoable);
    QCOMPARE(result.recovery,
             QStringList(QStringLiteral("IMG_1.jpg: its original is at ")
                         + QDir::toNativeSeparators(inTrash)));
    QFile theirs(target);
    QVERIFY(theirs.open(QIODevice::ReadOnly));
    QCOMPARE(theirs.readAll(), QByteArray("another app's"));
    theirs.close();

    const BomResizer::UndoResult blocked = undoJob(resizer, result.id);
    QCOMPARE(blocked.undone, 1);
    QCOMPARE(blocked.left, 1);
    QCOMPARE(blocked.failures, QStringList("IMG_1.jpg: Another file has its name now."));
    QVERIFY(QFile::remove(target));
    QCOMPARE(undoJob(resizer, blocked.retryId).undone, 1);
    QCOMPARE(digest(photos.at(0)), original);
    QCOMPARE(filesIn(folder), QStringList("IMG_1.jpg"));
}

void ResizeTests::undoThatCantFinishKeepsTryingWithEveryPlace()
{
    // Undo can't move the original back from the Trash (no permission, say): the smaller photo,
    // set aside for it, comes back to the photo's name, the record is kept to try again, and the
    // message says where the original is. When the smaller photo can't come back either, both
    // places are said. Once it can, the original is in its place and nothing is left.
    const QStringList photos = makeFolder("undostuck", { QSize(1200, 800) });
    QVERIFY(!photos.isEmpty());
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray original = digest(photos.at(0));
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(result.replaced, 1);
    const QString inTrash = trash.lastMoved();
    const QByteArray smaller = digest(photos.at(0));

    const QString target = photos.at(0);
    const QString trashFolder = trash.folder;
    std::atomic<bool> refuse(true);
    std::atomic<bool> stuck(false);
    resizer.setRename([&](const QString &from, const QString &to) {
        if (refuse && to == target && from.startsWith(trashFolder))
            return false;
        if (stuck && to == target
            && QFileInfo(from).fileName().contains(QStringLiteral(".bom-resize-aside-")))
            return false;
        return BomResizer::exclusiveRename(from, to);
    });
    const BomResizer::UndoResult first = undoJob(resizer, result.id);
    QCOMPARE(first.undone, 0);
    QCOMPARE(first.left, 1);
    QVERIFY(first.retryId != 0);
    QVERIFY(resizer.canUndo(first.retryId));
    QCOMPARE(first.recovery,
             QStringList(QStringLiteral("IMG_1.jpg: its original is at ")
                         + QDir::toNativeSeparators(inTrash)));
    QCOMPARE(first.failures, QStringList("IMG_1.jpg: It couldn't be moved back."));
    QCOMPARE(digest(photos.at(0)), smaller);
    QCOMPARE(digest(inTrash), original);
    QCOMPARE(filesIn(folder), QStringList("IMG_1.jpg"));
    QCOMPARE(BomResizer::tryAgainText(), QStringLiteral("Try Again"));

    stuck = true;
    const BomResizer::UndoResult second = undoJob(resizer, first.retryId);
    QCOMPARE(second.undone, 0);
    QCOMPARE(second.left, 1);
    QVERIFY(second.retryId != 0);
    QCOMPARE(second.recovery.size(), 2);
    QVERIFY(second.recovery.at(0).contains(QDir::toNativeSeparators(inTrash)));
    QVERIFY(second.recovery.at(1).contains(QStringLiteral("its smaller photo is at")));
    QVERIFY(second.recovery.at(1).contains(QStringLiteral(".bom-resize-aside-")));
    QVERIFY(!QFile::exists(photos.at(0)));
    QCOMPARE(digest(inTrash), original);

    refuse = false;
    stuck = false;
    const BomResizer::UndoResult back = undoJob(resizer, second.retryId);
    QCOMPARE(back.undone, 1);
    QCOMPARE(back.left, 0);
    QCOMPARE(back.retryId, quint64(0));
    QCOMPARE(back.restoredSources, QStringList(photos.at(0)));
    QCOMPARE(back.removedOutputs, QStringList(photos.at(0)));
    QCOMPARE(digest(photos.at(0)), original);
    QCOMPARE(filesIn(folder), QStringList("IMG_1.jpg"));
    QVERIFY(!resizer.canUndo(second.retryId));
}

void ResizeTests::writtenFileIsTheOnlySmallerPhoto()
{
    // Another app's file at the photo's name right after the smaller photo took it, or in place
    // of the hidden file Bom wrote right before it would: never taken for the smaller photo (it
    // isn't the file Bom wrote). It is said to be a file Bom couldn't check, the original stays in
    // the Trash for Undo, and Undo never removes that file (the review's N1).
    for (const bool beforeInstall : { false, true }) {
        const QStringList photos =
                makeFolder(beforeInstall ? "writtenbefore" : "writtenafter", { QSize(1200, 800) });
        QVERIFY(!photos.isEmpty());
        const QString folder = QFileInfo(photos.at(0)).absolutePath();
        const QString target = photos.at(0);
        const QString kept = QDir(folder).filePath(QStringLiteral("kept.jpg"));
        const QByteArray original = digest(target);
        trash.reset();
        Settings settings;
        settings.preset = Preset::Half;
        settings.replaceOriginal = true;
        BomResizer resizer;
        resizer.setEncoder(&PhotoResize::encodeWithQt);
        useTrash(resizer);
        QByteArray theirs;
        std::atomic<bool> swapping(true);
        resizer.setRename([&](const QString &from, const QString &to) {
            const bool written =
                    QFileInfo(from).fileName().startsWith(QStringLiteral(".bom-resize-"));
            if (swapping && beforeInstall && written && to == target)
                theirs = putTheirs(from, kept);
            const bool moved = BomResizer::exclusiveRename(from, to);
            if (swapping && !beforeInstall && moved && written && to == target)
                theirs = putTheirs(target, kept);
            return moved;
        });
        const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
        swapping = false;
        QVERIFY(!theirs.isEmpty());
        QCOMPARE(trash.asked, photos);
        const QString inTrash = trash.lastMoved();
        QCOMPARE(digest(inTrash), original);
        QCOMPARE(result.done(), 0);
        QVERIFY(result.undoable);
        QCOMPARE(result.failures,
                 QStringList("IMG_1.jpg: It changed while Resize… was working on it."));
        QCOMPARE(result.recovery,
                 QStringList({ QStringLiteral("IMG_1.jpg: its original is at ")
                                       + QDir::toNativeSeparators(inTrash),
                               QStringLiteral("IMG_1.jpg: a file Bom couldn't check is at ")
                                       + QDir::toNativeSeparators(target) }));
        QCOMPARE(digest(target), theirs);

        // Undo never removes their file; it keeps the original to try again
        const BomResizer::UndoResult blocked = undoJob(resizer, result.id);
        QCOMPARE(blocked.undone, 0);
        QCOMPARE(blocked.left, 1);
        QVERIFY(blocked.retryId != 0);
        QCOMPARE(blocked.failures, QStringList("IMG_1.jpg: Another file has its name now."));
        QCOMPARE(digest(target), theirs);
        // Their file gone (by them): the original comes back, and nothing of Bom's is removed
        QVERIFY(QFile::remove(target));
        const BomResizer::UndoResult back = undoJob(resizer, blocked.retryId);
        QCOMPARE(back.undone, 1);
        QCOMPARE(back.removedOutputs, QStringList(QString()));
        QCOMPARE(digest(target), original);
        QCOMPARE(QImage(kept).size(), QSize(600, 400));
        QCOMPARE(filesIn(folder), QStringList({ "IMG_1.jpg", "kept.jpg" }));
    }
}

void ResizeTests::originalIsTheFileItWas()
{
    // The original is the file the photo was when its turn came, all through (the review's N2):
    // a Trash item that isn't it is never kept for Undo nor said to be "its original"; it is a file
    // Bom couldn't check, and the note says to look in the Trash. The smaller photo takes the
    // photo's name. When: (0) another app's file at the photo's path just as the Trash takes it,
    // (1) another file at the place the Trash gave, (2) as (0) for a PNG made a JPEG.
    for (int when = 0; when < 3; ++when) {
        const QStringList photos = makeFolder(QStringLiteral("originalswap%1").arg(when),
                                              { QSize(1200, 800) }, when == 2 ? "png" : "jpg");
        QVERIFY(!photos.isEmpty());
        const QString folder = QFileInfo(photos.at(0)).absolutePath();
        const QString target = photos.at(0);
        const QString output = QDir(folder).filePath(QStringLiteral("IMG_1.jpg"));
        const QString kept = QDir(folder).filePath(QStringLiteral("kept.jpg"));
        const QByteArray original = digest(target);
        trash.reset();
        QByteArray theirs;
        if (when == 1)
            trash.after = [&](const QString &, const QString &inTrash) {
                theirs = putTheirs(inTrash, kept);
            };
        else
            trash.before = [&](const QString &path) { theirs = putTheirs(path, kept); };
        Settings settings;
        settings.preset = Preset::Half;
        settings.replaceOriginal = true;
        settings.toJpeg = when == 2;
        BomResizer resizer;
        resizer.setEncoder(&PhotoResize::encodeWithQt);
        useTrash(resizer);
        const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
        trash.before = nullptr;
        trash.after = nullptr;
        QVERIFY(!theirs.isEmpty());
        QCOMPARE(trash.asked, photos);
        const QString inTrash = trash.lastMoved();
        const QString name = QFileInfo(target).fileName();
        QCOMPARE(result.replaced, 1);
        QVERIFY(!result.undoable);
        QVERIFY(result.failures.isEmpty());
        QCOMPARE(result.notes,
                 QStringList(name + QStringLiteral(": ")
                             + QStringLiteral("The original went to the Trash, but "
                                              "which item it is there couldn't be "
                                              "told; look for it in the Trash.")));
        QCOMPARE(result.recovery,
                 QStringList(name + QStringLiteral(": a file Bom couldn't check is at ")
                             + QDir::toNativeSeparators(inTrash)));
        QVERIFY(!result.recovery.join(' ').contains(QStringLiteral("its original is at")));
        // Their file is where it went, the original where it was kept, the smaller photo in place
        QCOMPARE(digest(inTrash), theirs);
        QCOMPARE(digest(kept), original);
        QCOMPARE(QImage(output).size(), QSize(600, 400));
        QVERIFY(when != 2 || !QFile::exists(target));
    }
}

void ResizeTests::writtenIdentityHoldsAfterCloseAndMove()
{
    // The identity Bom keeps for the smaller photo it wrote is the file's as its name shows it once
    // closed, and still is after it moves to a name people see (on this platform: from the open
    // file on Unix, from the name after closing elsewhere, as Windows sets the write time then)
    const QStringList photos = makeFolder("writtenidentity", { QSize(400, 300) });
    QVERIFY(!photos.isEmpty());
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    QByteArray data;
    {
        QBuffer buffer(&data);
        QVERIFY(buffer.open(QIODevice::WriteOnly));
        QVERIFY(scene(QSize(200, 150)).save(&buffer, "JPG"));
    }
    const QFile::Permissions permissions = QFileInfo(photos.at(0)).permissions();
    QString temp;
    QString error;
    const QString written = BomResizer::writeHiddenFile(photos.at(0), QStringLiteral("jpg"), data,
                                                        permissions, &temp, &error);
    QVERIFY2(!written.isEmpty(), qPrintable(error));
    QVERIFY(QFileInfo(temp).fileName().startsWith(QStringLiteral(".bom-resize-")));
    QCOMPARE(digest(temp), QCryptographicHash::hash(data, QCryptographicHash::Sha256));
    QCOMPARE(QFileInfo(temp).permissions(), permissions);
    // After closing: the same file, to its status change time
    QCOMPARE(BomResizer::fileIdentity(temp), written);
    // After its move to a name people see: the same file (a rename changes only that time)
    const QString visible = QDir(folder).filePath(QStringLiteral("IMG_1 (smaller).jpg"));
    QVERIFY(BomResizer::exclusiveRename(temp, visible));
    QVERIFY(BomResizer::sameFile(written, BomResizer::fileIdentity(visible),
                                 BomResizer::hasStableFileIds(folder)));
    QVERIFY(QFile::remove(visible));

    // And so through the resizer: a copy it saved is its own to remove, and a replaced original's
    // smaller photo its own to set aside
    Settings settings;
    settings.preset = Preset::Half;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    const BomResizer::Result copy = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(copy.copies, 1);
    QCOMPARE(undoJob(resizer, copy.id).undone, 1);
    settings.replaceOriginal = true;
    const BomResizer::Result replaced = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(replaced.replaced, 1);
    const BomResizer::UndoResult back = undoJob(resizer, replaced.id);
    QCOMPARE(back.undone, 1);
    QCOMPARE(back.removedOutputs, photos);
    QCOMPARE(filesIn(folder), QStringList("IMG_1.jpg"));
}

void ResizeTests::originalIsCheckedRightBeforeItMoves()
{
    // The photo changes while Bom checks its folder on its own hidden file: the check of the
    // original comes after that, right before it moves, so the changed photo is left as it is at
    // its name (never moved aside and then reported unchecked)
    const QStringList photos = makeFolder("probethenoriginal", { QSize(1200, 800) });
    QVERIFY(!photos.isEmpty());
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QString target = photos.at(0);
    std::atomic<bool> changing(true);
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    resizer.setRename([&](const QString &from, const QString &to) {
        if (changing.exchange(false) && to.contains(QStringLiteral(".bom-resize-probe-")))
            scene(QSize(1000, 700)).save(target, "JPG", 50);
        return BomResizer::exclusiveRename(from, to);
    });
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QVERIFY(!changing.load());
    QCOMPARE(result.done(), 0);
    QVERIFY(!result.undoable);
    QCOMPARE(result.failures,
             QStringList("IMG_1.jpg: It changed since Resize… read it, so it was left as it is."));
    QVERIFY(result.recovery.isEmpty());
    QVERIFY(trash.asked.isEmpty());
    QCOMPARE(QImage(target).size(), QSize(1000, 700));
    QCOMPARE(filesIn(folder), QStringList("IMG_1.jpg"));
}

void ResizeTests::probeFailureIsThePhotosOwn()
{
    // Checking the folder on Bom's own hidden file fails for another reason than the volume (here
    // the hidden file is gone, so the system says so): that photo isn't done, with the system's
    // words, the folder isn't taken for one that can't swap files, and the next photo there is
    // replaced as usual
    const QStringList photos = makeFolder("probefails", { QSize(1200, 800), QSize(1000, 800) });
    QVERIFY(photos.size() == 2);
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray first = digest(photos.at(0));
    std::atomic<bool> failing(true);
    BomResizer::FileSystem calls;
    calls.exclusiveRename = [&](const QString &from, const QString &to) {
        if (to.contains(QStringLiteral(".bom-resize-probe-")) && failing.exchange(false))
            QFile::remove(from);
        return BomResizer::systemFileSystem().exclusiveRename(from, to);
    };
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    resizer.setFileSystem(calls);
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(result.replaced, 1);
    QCOMPARE(result.copies, 0);
    QCOMPARE(result.failedNames, QStringList("IMG_1.jpg"));
#ifdef Q_OS_UNIX
    QCOMPARE(result.failures, QStringList(QStringLiteral("IMG_1.jpg: ") + qt_error_string(ENOENT)));
#endif
    QVERIFY(result.notes.isEmpty());
    QCOMPARE(digest(photos.at(0)), first);
    QCOMPARE(QImage(photos.at(1)).size(), QSize(500, 400));
    QCOMPARE(trash.askedNames(), QStringList("IMG_2.jpg"));
    QCOMPARE(filesIn(folder), QStringList({ "IMG_1.jpg", "IMG_2.jpg" }));

    // A system that gives no words: Bom's own
    failing = true;
    calls.exclusiveRename = [&](const QString &from, const QString &to) {
        if (to.contains(QStringLiteral(".bom-resize-probe-")) && failing.exchange(false))
            return BomResizer::FsStatus::Failed;
        return BomResizer::systemFileSystem().exclusiveRename(from, to);
    };
    resizer.setFileSystem(calls);
    const BomResizer::Result other = runJob(resizer, jobFor(resizer, { photos.at(0) }, settings));
    QCOMPARE(other.failures, QStringList("IMG_1.jpg: A file couldn't be moved in its folder."));
    QCOMPARE(digest(photos.at(0)), first);
}

void ResizeTests::identitiesWhereVolumesRenumber()
{
    // FAT and exFAT give a renamed file another number: there a file is told by its device, size
    // and modification time
    const QString before = QStringLiteral("16777231:1234:5000:1700000000.5|1700000000.5");
    const QString renamed = QStringLiteral("16777231:5678:5000:1700000000.5|1700000100.0");
    QVERIFY(!BomResizer::sameFile(before, renamed));
    QVERIFY(BomResizer::sameFile(before, renamed, false));
    QVERIFY(!BomResizer::sameFile(before, QStringLiteral("16777231:5678:5001:1700000000.5|1"),
                                  false));
    QVERIFY(!BomResizer::sameFile(before, QStringLiteral("16777232:5678:5000:1700000000.5|1"),
                                  false));
    QVERIFY(!BomResizer::sameFile(before, QStringLiteral("16777231:5678:5000:1700000001.5|1"),
                                  false));
    QVERIFY(!BomResizer::sameFile(before, QString(), false));

    // A job where every rename gives the file another number: replaced and undone where the
    // volume says so, and nothing taken for its own where it doesn't
    const QStringList photos = makeFolder("renumber", { QSize(1200, 800) });
    QVERIFY(!photos.isEmpty());
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray original = digest(photos.at(0));
    const auto renumbered = [](const QString &path) {
        QString identity = BomResizer::fileIdentity(path);
        if (identity.isEmpty())
            return identity;
        QStringList fields = identity.split(QLatin1Char(':'));
        fields[1] = QString::number(qHash(QFileInfo(path).absoluteFilePath()));
        return fields.join(QLatin1Char(':'));
    };
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    for (const bool stable : { false, true }) {
        BomResizer resizer;
        resizer.setEncoder(&PhotoResize::encodeWithQt);
        useTrash(resizer);
        resizer.setIdentity(renumbered);
        BomResizer::FileSystem calls;
        calls.stableIds = [stable](const QString &) { return stable; };
        resizer.setFileSystem(calls);
        const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
        if (!stable) {
            QCOMPARE(result.replaced, 1);
            QVERIFY(result.undoable);
            QCOMPARE(undoJob(resizer, result.id).undone, 1);
            QCOMPARE(digest(photos.at(0)), original);
            QCOMPARE(filesIn(folder), QStringList("IMG_1.jpg"));
        } else {
            // Told by number on a volume that renumbers: neither the Trash's item nor the file at
            // the photo's name is taken for Bom's, nor kept for Undo
            QCOMPARE(result.done(), 0);
            QVERIFY(!result.undoable);
            QVERIFY(!result.recovery.join(QLatin1Char(' '))
                             .contains(QStringLiteral("its original is at")));
            QVERIFY(result.recovery.join(QLatin1Char(' '))
                            .contains(QStringLiteral("a file Bom couldn't check is at")));
        }
    }
}

void ResizeTests::linkStandsInForExclusiveRename()
{
    // A volume without the system's exclusive rename (renameat2 refused, say): to a hidden name
    // this transaction just made, a look and a rename; to a name people see, a hard link (never
    // over a file) and the hidden name's unlink
    const QStringList photos = makeFolder("linkonly", { QSize(1200, 800) });
    QVERIFY(!photos.isEmpty());
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray original = digest(photos.at(0));
    std::atomic<int> links(0);
    std::atomic<bool> racing(false);
    BomResizer::FileSystem calls;
    calls.exclusiveRename = [](const QString &, const QString &) {
        return BomResizer::FsStatus::Unsupported;
    };
    calls.hardLink = [&](const QString &from, const QString &to) {
        ++links;
        if (racing && to.endsWith(QStringLiteral("(smaller).jpg"))) {
            // Another app's file appears at the copy's name between the look and the link
            racing = false;
            QFile file(to);
            if (file.open(QIODevice::WriteOnly))
                file.write("theirs");
        }
        return BomResizer::systemFileSystem().hardLink(from, to);
    };
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    resizer.setFileSystem(calls);
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(result.replaced, 1);
    QVERIFY(result.undoable);
    QVERIFY(links.load() >= 2);
    QCOMPARE(digest(trash.lastMoved()), original);
    QCOMPARE(QImage(photos.at(0)).size(), QSize(600, 400));
    QCOMPARE(filesIn(folder), QStringList("IMG_1.jpg"));
    QCOMPARE(undoJob(resizer, result.id).undone, 1);
    QCOMPARE(digest(photos.at(0)), original);
    QCOMPARE(filesIn(folder), QStringList("IMG_1.jpg"));

    // A copy whose name another app takes just before the link: that file stays, and the copy
    // takes the next name
    settings.replaceOriginal = false;
    racing = true;
    const BomResizer::Result copy = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(copy.copies, 1);
    QCOMPARE(QFileInfo(copy.copyPaths.value(0)).fileName(),
             QStringLiteral("IMG_1 (smaller 2).jpg"));
    QFile theirs(QDir(folder).filePath(QStringLiteral("IMG_1 (smaller).jpg")));
    QVERIFY(theirs.open(QIODevice::ReadOnly));
    QCOMPARE(theirs.readAll(), QByteArray("theirs"));
}

void ResizeTests::linkWithoutUnlinkIsNoMove()
{
    // A hard link whose hidden name then can't be unlinked is no move: the name people see goes
    // again (it is still Bom's file), for the photo's name and then the copy's; the original comes
    // back to its name from the Trash (a link, and the Trash's name unlinked), nothing is said to
    // be done, and the hidden file that couldn't be removed stays kept track of until quitting can
    // remove it
    const QStringList photos = makeFolder("linknounlink", { QSize(1200, 800) });
    QVERIFY(!photos.isEmpty());
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray original = digest(photos.at(0));
    std::atomic<bool> stuck(true);
    BomResizer::FileSystem calls;
    calls.exclusiveRename = [](const QString &, const QString &) {
        return BomResizer::FsStatus::Unsupported;
    };
    calls.remove = [&](const QString &path) {
        if (stuck && QFileInfo(path).fileName().startsWith(QStringLiteral(".bom-resize-")))
            return false;
        return QFile::remove(path);
    };
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    resizer.setFileSystem(calls);
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(result.done(), 0);
    QVERIFY(!result.undoable);
    QCOMPARE(result.failures, QStringList("IMG_1.jpg: The copy couldn't be saved."));
    QVERIFY(result.copyPaths.isEmpty());
    QVERIFY(result.recovery.isEmpty());
    QCOMPARE(trash.asked, photos);
    QVERIFY(!QFile::exists(trash.lastMoved()));
    QCOMPARE(digest(photos.at(0)), original);
    const QStringList left = filesIn(folder);
    QCOMPARE(left.size(), 2);
    QVERIFY(left.at(0).startsWith(QStringLiteral(".bom-resize-")));

    QTest::ignoreMessage(QtWarningMsg, QRegularExpression("couldn't remove its hidden file"));
    resizer.stopForQuit();
    QCOMPARE(filesIn(folder), left);
    stuck = false;
    resizer.stopForQuit();
    QCOMPARE(filesIn(folder), QStringList("IMG_1.jpg"));
}

void ResizeTests::noSafeMoveSavesACopy()
{
    // A folder whose volume has neither an exclusive rename nor hard links (FAT, exFAT, some
    // network volumes): replacing would risk another file, so the original stays and a copy is
    // saved, with a look right before and after its rename; the note says why
    const QStringList photos = makeFolder("nosafemove", { QSize(1200, 800) });
    QVERIFY(!photos.isEmpty());
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray original = digest(photos.at(0));
    BomResizer::FileSystem calls;
    calls.exclusiveRename = [](const QString &, const QString &) {
        return BomResizer::FsStatus::Unsupported;
    };
    calls.hardLink = [](const QString &, const QString &) {
        return BomResizer::FsStatus::Unsupported;
    };
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    resizer.setFileSystem(calls);
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(result.replaced, 0);
    QCOMPARE(result.copies, 1);
    QCOMPARE(result.trashCopies, 0);
    QVERIFY(result.failures.isEmpty());
    QVERIFY(trash.asked.isEmpty());
    QCOMPARE(result.notes,
             QStringList("IMG_1.jpg: Files can't be swapped safely in this folder, so a copy was "
                         "saved."));
    QCOMPARE(BomResizer::doneText(result), QStringLiteral("Couldn't replace it, so saved a copy"));
    QCOMPARE(digest(photos.at(0)), original);
    QCOMPARE(filesIn(folder), QStringList({ "IMG_1 (smaller).jpg", "IMG_1.jpg" }));
    QCOMPARE(QImage(result.copyPaths.value(0)).size(), QSize(600, 400));
    QCOMPARE(undoJob(resizer, result.id).undone, 1);
    QCOMPARE(filesIn(folder), QStringList("IMG_1.jpg"));

    // Copies asked for are saved there too
    settings.replaceOriginal = false;
    const BomResizer::Result copy = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(copy.copies, 1);
    QVERIFY(copy.notes.isEmpty());
}

void ResizeTests::undoFromWhereTheTrashKeepsItSaysWhy()
{
    // The Trash keeps the original where Bom can't move it back from (another disk, a different
    // mount): no copy is made instead; Undo keeps it, says where it is and why, and Try Again
    // works once it can
    const QStringList photos = makeFolder("crossdevice", { QSize(1200, 800) });
    QVERIFY(!photos.isEmpty());
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray original = digest(photos.at(0));
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(result.replaced, 1);
    const QString inTrash = trash.lastMoved();
    const QString trashFolder = trash.folder;
    BomResizer::FileSystem calls;
    calls.exclusiveRename = [trashFolder](const QString &from, const QString &to) {
        if (from.startsWith(trashFolder))
            return BomResizer::FsStatus::CrossDevice;
        return BomResizer::systemFileSystem().exclusiveRename(from, to);
    };
    resizer.setFileSystem(calls);
    const BomResizer::UndoResult kept = undoJob(resizer, result.id);
    QCOMPARE(kept.undone, 0);
    QCOMPARE(kept.left, 1);
    QVERIFY(kept.retryId != 0);
    QCOMPARE(kept.failures,
             QStringList("IMG_1.jpg: Bom can't move it back from where the Trash "
                         "keeps it; put it back from the Trash."));
    QCOMPARE(kept.recovery,
             QStringList(QStringLiteral("IMG_1.jpg: its original is at ")
                         + QDir::toNativeSeparators(inTrash)));
    // The smaller photo is back in the photo's place, and nothing was copied
    QCOMPARE(QImage(photos.at(0)).size(), QSize(600, 400));
    QCOMPARE(filesIn(folder), QStringList("IMG_1.jpg"));
    QCOMPARE(digest(inTrash), original);

    resizer.setFileSystem({});
    const BomResizer::UndoResult back = undoJob(resizer, kept.retryId);
    QCOMPARE(back.undone, 1);
    QCOMPARE(digest(photos.at(0)), original);
}

void ResizeTests::pendingRetriesSurviveLaterJobs()
{
    // An Undo that couldn't finish leaves a Try Again; a later job, with an Undo of its own, never
    // drops it (the review's retention case): each acts on its own record
    const QStringList photos = makeFolder("retention", { QSize(1200, 800), QSize(1000, 800) });
    QVERIFY(photos.size() == 2);
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray original = digest(photos.at(0));
    const QString target = photos.at(0);
    const QString trashFolder = trash.folder;
    std::atomic<bool> refuse(true);
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    // The original can't come back from the Trash for now
    resizer.setRename([target, trashFolder, &refuse](const QString &from, const QString &to) {
        if (refuse && to == target && from.startsWith(trashFolder))
            return false;
        return BomResizer::exclusiveRename(from, to);
    });
    const BomResizer::Result first = runJob(resizer, jobFor(resizer, { photos.at(0) }, settings));
    QVERIFY(first.undoable);
    const BomResizer::UndoResult pending = undoJob(resizer, first.id);
    QVERIFY(pending.retryId != 0);

    settings.replaceOriginal = false;
    const BomResizer::Result later = runJob(resizer, jobFor(resizer, { photos.at(1) }, settings));
    QVERIFY(later.undoable);
    QVERIFY(resizer.canUndo(pending.retryId));
    QVERIFY(resizer.canUndo(later.id));

    refuse = false;
    QCOMPARE(undoJob(resizer, pending.retryId).undone, 1);
    QCOMPARE(digest(photos.at(0)), original);
    QVERIFY(resizer.canUndo(later.id));
    QCOMPARE(undoJob(resizer, later.id).undone, 1);
    QCOMPARE(filesIn(folder), QStringList({ "IMG_1.jpg", "IMG_2.jpg" }));
    QVERIFY(!resizer.canUndo(pending.retryId));
    QVERIFY(!resizer.canUndo(later.id));
}

void ResizeTests::photoChangedBeforeItsTurnIsLeft()
{
    // Planned from an 80 × 60 PNG, a 39 × 30 one is there by the time its turn comes (the
    // review's stale case): it is left, said so, and nothing goes to the Trash
    const QStringList photos = makeFolder("stale", { QSize(80, 60) }, "png");
    QVERIFY(!photos.isEmpty());
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    Settings settings;
    settings.preset = Preset::Custom;
    settings.customValue = 40;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    const BomResizer::Job job = jobFor(resizer, photos, settings);
    QCOMPARE(job.items.at(0).output.size, QSize(40, 30));
    QTest::qWait(20);
    QVERIFY(scene(QSize(39, 30)).save(photos.at(0)));
    const QByteArray theirs = digest(photos.at(0));
    const BomResizer::Result result = runJob(resizer, job);
    QCOMPARE(result.done(), 0);
    QVERIFY(!result.undoable);
    QCOMPARE(result.failures.size(), 1);
    QVERIFY(result.failures.at(0).contains(QStringLiteral("changed since")));
    QVERIFY(trash.asked.isEmpty());
    QCOMPARE(digest(photos.at(0)), theirs);
    QCOMPARE(filesIn(folder), QStringList("IMG_1.png"));
}

void ResizeTests::photoChangedWhileMadeSmallerIsLeft()
{
    const QStringList photos = makeFolder("meanwhile", { QSize(1200, 800) });
    QVERIFY(!photos.isEmpty());
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    // Another app saves over the photo while it is being made smaller
    resizer.setEncoder([&](const QString &source, const PhotoResize::Output &output, QString *error,
                           bool *kept) {
        const QByteArray data = PhotoResize::encodeWithQt(source, output, error, kept);
        QThread::msleep(20);
        scene(QSize(300, 300)).save(source, "JPG", 50);
        return data;
    });
    useTrash(resizer);
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(result.done(), 0);
    QCOMPARE(result.failures.size(), 1);
    QVERIFY(result.failures.at(0).contains(QStringLiteral("changed")));
    // Theirs stays, nothing went to the Trash, nothing is left beside it
    QCOMPARE(QImage(photos.at(0)).size(), QSize(300, 300));
    QVERIFY(trash.asked.isEmpty());
    QCOMPARE(filesIn(folder), QStringList({ "IMG_1.jpg" }));
}

void ResizeTests::stopEndsBeforeTheNextPhoto()
{
    // Stop while the second photo is made: it is finished, the third isn't started, and the result
    // says exactly that, with an Undo for the two done
    const QStringList photos =
            makeFolder("stop", { QSize(1200, 800), QSize(1100, 800), QSize(1000, 800) });
    QVERIFY(photos.size() == 3);
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    QSemaphore gate;
    std::atomic<int> started(0);
    BomResizer resizer;
    resizer.setEncoder([&](const QString &source, const PhotoResize::Output &output, QString *error,
                           bool *kept) {
        if (++started == 2)
            gate.acquire();
        return PhotoResize::encodeWithQt(source, output, error, kept);
    });
    Settings settings;
    settings.preset = Preset::Half;
    BomResizer::Result result;
    bool done = false;
    connect(&resizer, &BomResizer::finished, this, [&](const BomResizer::Result &finished) {
        result = finished;
        done = true;
    });
    resizer.start(jobFor(resizer, photos, settings));
    QVERIFY(resizer.isRunning());
    QTRY_COMPARE(started.load(), 2);
    resizer.cancel();
    gate.release();
    QTRY_VERIFY(done);
    QVERIFY(result.stopped);
    QCOMPARE(result.copies, 2);
    QVERIFY(result.undoable);
    QCOMPARE(started.load(), 2);
    QCOMPARE(filesIn(folder),
             QStringList({ "IMG_1 (smaller).jpg", "IMG_1.jpg", "IMG_2 (smaller).jpg", "IMG_2.jpg",
                           "IMG_3.jpg" }));
    QCOMPARE(BomResizer::doneText(result), QStringLiteral("Saved 2 Copies"));
    QCOMPARE(undoJob(resizer, result.id).undone, 2);
    QCOMPARE(filesIn(folder), QStringList({ "IMG_1.jpg", "IMG_2.jpg", "IMG_3.jpg" }));

    // Stopped before the first: nothing done, nothing left
    started = 0;
    resizer.start(jobFor(resizer, photos, settings));
    resizer.cancel();
    done = false;
    QTRY_VERIFY(done);
    QVERIFY(result.stopped);
    QCOMPARE(result.done(), 0);
    QVERIFY(!result.undoable);
    QCOMPARE(filesIn(folder), QStringList({ "IMG_1.jpg", "IMG_2.jpg", "IMG_3.jpg" }));
}

void ResizeTests::workStaysOffTheGuiThread()
{
    // A Trash that takes its time (a cloud drive): the GUI goes on meanwhile, Stop is heard, and
    // the photo under way still ends whole
    const QStringList photos = makeFolder("slowtrash", { QSize(1200, 800), QSize(1100, 800) });
    QVERIFY(photos.size() == 2);
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    QSemaphore gate;
    trash.gate = &gate;
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    BomResizer::Result result;
    bool done = false;
    connect(&resizer, &BomResizer::finished, this, [&](const BomResizer::Result &finished) {
        result = finished;
        done = true;
    });
    resizer.start(jobFor(resizer, photos, settings));
    QTRY_COMPARE(trash.waiting.load(), 1);
    bool ticked = false;
    QTimer::singleShot(10, this, [&ticked]() { ticked = true; });
    QTRY_VERIFY(ticked);
    resizer.cancel();
    gate.release();
    QTRY_VERIFY(done);
    QVERIFY(result.stopped);
    QCOMPARE(result.replaced, 1);
    QCOMPARE(trash.askedNames(), QStringList("IMG_1.jpg"));
    QCOMPARE(QImage(photos.at(0)).size(), QSize(600, 400));
    QCOMPARE(QImage(photos.at(1)).size(), QSize(1100, 800));
    QCOMPARE(filesIn(folder), QStringList({ "IMG_1.jpg", "IMG_2.jpg" }));

    // Undo too: the GUI goes on while a rename waits
    trash.gate = nullptr;
    QSemaphore undoGate;
    std::atomic<bool> holding(true);
    std::atomic<int> held(0);
    resizer.setRename([&](const QString &from, const QString &to) {
        if (holding) {
            ++held;
            undoGate.acquire();
        }
        return QFile::rename(from, to);
    });
    bool undone = false;
    connect(&resizer, &BomResizer::undone, this, [&undone]() { undone = true; });
    resizer.undo(result.id);
    QVERIFY(resizer.isUndoing());
    QTRY_COMPARE(held.load(), 1);
    ticked = false;
    QTimer::singleShot(10, this, [&ticked]() { ticked = true; });
    QTRY_VERIFY(ticked);
    QVERIFY(!undone);
    holding = false;
    undoGate.release();
    QTRY_VERIFY(undone);
    QCOMPARE(QImage(photos.at(0)).size(), QSize(1200, 800));
}

void ResizeTests::quitLetsThePhotoUnderWayFinish()
{
    // The app quits while a photo's original is on its way to the Trash: that photo's steps run to
    // their end on the worker while quitting waits (no event loop), and no other photo starts
    const QStringList photos = makeFolder("quitfinish", { QSize(1200, 800), QSize(1100, 800) });
    QVERIFY(photos.size() == 2);
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray original = digest(photos.at(0));
    const QByteArray second = digest(photos.at(1));
    QSemaphore gate;
    trash.gate = &gate;
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    resizer.start(jobFor(resizer, photos, settings));
    QTRY_COMPARE(trash.waiting.load(), 1);
    bool ticked = false;
    QTimer::singleShot(0, this, [&ticked]() { ticked = true; });

    // Another thread lets the Trash go on a moment later, as a slow one would
    std::thread later([&gate]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        gate.release(2);
    });
    QElapsedTimer clock;
    clock.start();
    resizer.stopForQuit();
    const qint64 waited = clock.elapsed();
    later.join();
    QVERIFY(waited >= 100);
    // No event loop ran while it waited
    QVERIFY(!ticked);

    // The photo under way is done whole, the next never started, and nothing hidden is left
    QCOMPARE(trash.askedNames(), QStringList("IMG_1.jpg"));
    QCOMPARE(digest(trash.lastMoved()), original);
    QCOMPARE(QImage(photos.at(0)).size(), QSize(600, 400));
    QCOMPARE(digest(photos.at(1)), second);
    QCOMPARE(filesIn(folder), QStringList({ "IMG_1.jpg", "IMG_2.jpg" }));
    QTRY_VERIFY(!resizer.isRunning());
}

void ResizeTests::quitWaitsForAnUndo()
{
    // The app quits while an Undo is putting an original back from the Trash: quitting waits for
    // that to finish, without an event loop and without a time limit, so the photo's name is never
    // left empty
    const QStringList photos = makeFolder("quitundo", { QSize(1200, 800) });
    QVERIFY(!photos.isEmpty());
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray original = digest(photos.at(0));
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(result.replaced, 1);

    QSemaphore gate;
    std::atomic<int> held(0);
    const QString trashFolder = trash.folder;
    resizer.setRename([&](const QString &from, const QString &to) {
        if (from.startsWith(trashFolder)) {
            ++held;
            gate.acquire();
        }
        return BomResizer::exclusiveRename(from, to);
    });
    BomResizer::UndoResult undone;
    bool answered = false;
    connect(&resizer, &BomResizer::undone, this, [&](const BomResizer::UndoResult &got) {
        undone = got;
        answered = true;
    });
    resizer.undo(result.id);
    QTRY_COMPARE(held.load(), 1);
    // Meanwhile the smaller photo has stepped aside: the photo's name is empty
    QVERIFY(!QFile::exists(photos.at(0)));
    bool ticked = false;
    QTimer::singleShot(0, this, [&ticked]() { ticked = true; });
    std::thread later([&gate]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        gate.release();
    });
    QElapsedTimer clock;
    clock.start();
    resizer.stopForQuit();
    const qint64 waited = clock.elapsed();
    later.join();
    QVERIFY(waited >= 250);
    QVERIFY(!ticked);
    // Done whole: the original back, the smaller photo gone
    QCOMPARE(digest(photos.at(0)), original);
    QCOMPARE(filesIn(folder), QStringList("IMG_1.jpg"));
    QTRY_VERIFY(answered);
    QCOMPARE(undone.undone, 1);
}

void ResizeTests::quitDuringMakingSmallerWritesNothing()
{
    // The app quits while a photo is being made smaller: nothing has changed yet, so quitting
    // doesn't wait for it, and nothing is written once it is made
    const QStringList photos = makeFolder("quitencode", { QSize(1200, 800), QSize(1100, 800) });
    QVERIFY(photos.size() == 2);
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray original = digest(photos.at(0));
    QSemaphore gate;
    std::atomic<int> started(0);
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    BomResizer resizer;
    resizer.setEncoder([&](const QString &source, const PhotoResize::Output &output, QString *error,
                           bool *kept) {
        ++started;
        gate.acquire();
        return PhotoResize::encodeWithQt(source, output, error, kept);
    });
    useTrash(resizer);
    resizer.start(jobFor(resizer, photos, settings));
    QTRY_COMPARE(started.load(), 1);
    // Returns with the photo still being made (it would never, were it waited for)
    resizer.stopForQuit();
    gate.release(2);
    QTRY_VERIFY(!resizer.isRunning());
    QCOMPARE(started.load(), 1);
    QVERIFY(trash.asked.isEmpty());
    QCOMPARE(digest(photos.at(0)), original);
    QCOMPARE(filesIn(folder), QStringList({ "IMG_1.jpg", "IMG_2.jpg" }));
    QTRY_VERIFY(!resizer.isRunning());
}

void ResizeTests::quitRemovesOnlyItsOwnHiddenFiles()
{
    // A copy's hidden file that couldn't take its name and couldn't be removed then (no
    // permission, say): kept track of, tried again when the app quits (and once more), logged
    // while it still can't be, and removed once it can. A file of the same kind of name that this
    // session didn't make, or one it made that changed since, stays.
    const QStringList photos = makeFolder("quittemps", { QSize(1200, 800) });
    QVERIFY(!photos.isEmpty());
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QString foreign = QDir(folder).filePath(QStringLiteral(".bom-resize-AbCdEf.jpg"));
    QFile theirs(foreign);
    QVERIFY(theirs.open(QIODevice::WriteOnly));
    theirs.write("another app's, or an earlier session's");
    theirs.close();
    std::atomic<bool> stuck(true);
    std::atomic<int> removals(0);
    BomResizer::FileSystem calls;
    calls.exclusiveRename = [](const QString &, const QString &) {
        return BomResizer::FsStatus::Failed;
    };
    calls.remove = [&](const QString &path) {
        if (stuck && QFileInfo(path).fileName().startsWith(QStringLiteral(".bom-resize-"))) {
            ++removals;
            return false;
        }
        return QFile::remove(path);
    };
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    resizer.setFileSystem(calls);
    Settings settings;
    settings.preset = Preset::Half;
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(result.done(), 0);
    QCOMPARE(result.failures, QStringList("IMG_1.jpg: The copy couldn't be saved."));
    QCOMPARE(removals.load(), 1);
    QCOMPARE(filesIn(folder).filter(QStringLiteral(".bom-resize-")).size(), 2);

    // Quitting tries twice, and says so in the log
    QTest::ignoreMessage(QtWarningMsg, QRegularExpression("couldn't remove its hidden file"));
    resizer.stopForQuit();
    QCOMPARE(removals.load(), 3);
    QCOMPARE(filesIn(folder).filter(QStringLiteral(".bom-resize-")).size(), 2);
    // Still kept track of: removed once it can be, and only it
    stuck = false;
    resizer.stopForQuit();
    QCOMPARE(filesIn(folder), QStringList({ ".bom-resize-AbCdEf.jpg", "IMG_1.jpg" }));

    // One this session made but that changed since stays (never removed, no longer kept)
    stuck = true;
    BomResizer other;
    other.setEncoder(&PhotoResize::encodeWithQt);
    other.setFileSystem(calls);
    QCOMPARE(runJob(other, jobFor(other, photos, settings)).done(), 0);
    QStringList hidden = filesIn(folder).filter(QStringLiteral(".bom-resize-"));
    hidden.removeAll(QStringLiteral(".bom-resize-AbCdEf.jpg"));
    QCOMPARE(hidden.size(), 1);
    const QString changed = QDir(folder).filePath(hidden.at(0));
    QFile edit(changed);
    QVERIFY(edit.open(QIODevice::Append));
    edit.write("edited");
    edit.close();
    stuck = false;
    other.stopForQuit();
    QVERIFY(QFile::exists(changed));
    QVERIFY(QFile::exists(foreign));
    QVERIFY(QFile::remove(changed));
    QVERIFY(QFile::remove(foreign));
}

void ResizeTests::failuresAreSaid()
{
    const QStringList photos = makeFolder("fails", { QSize(1200, 800) });
    QVERIFY(!photos.isEmpty());
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    Settings settings;
    settings.preset = Preset::Half;
    BomResizer::Job job = jobFor(resizer, photos, settings);
    BomResizer::Item missing = job.items.at(0);
    missing.source = QFileInfo(photos.at(0)).dir().filePath("gone.jpg");
    job.items << missing;
    const BomResizer::Result result = runJob(resizer, job);
    QCOMPARE(result.copies, 1);
    QCOMPARE(result.failedNames, QStringList("gone.jpg"));
    QVERIFY(result.failures.at(0).startsWith(QStringLiteral("gone.jpg: ")));
    QCOMPARE(BomResizer::failedText(result), QStringLiteral("Couldn't resize gone.jpg."));
    BomResizer::Result two = result;
    two.failedNames << "other.jpg";
    QCOMPARE(BomResizer::failedText(two), QStringLiteral("Couldn't resize 2 photos."));

    // Where twelve originals are: every one of them, in the open details that scroll, first
    BomResizer::Result many;
    many.replaceJob = true;
    for (int i = 1; i <= 12; ++i) {
        const QString name = QStringLiteral("IMG_%1.jpg").arg(i);
        many.failedNames << name;
        many.failures << name + QStringLiteral(": why");
        many.recovery << QStringLiteral("%1: its original is at /x/Trash/%2/%1").arg(name).arg(i);
    }
    QWidget parent;
    BomResizer::showFailures(many, &parent);
    QMessageBox *box = messageBox();
    QVERIFY(box);
    QCOMPARE(box->text(), QStringLiteral("Couldn't resize 12 photos."));
    QVERIFY(box->informativeText().startsWith(many.recovery.at(0)));
    const QStringList listed = box->detailedText().split(QLatin1Char('\n'));
    QCOMPARE(listed.size(), 24);
    QCOMPARE(listed.mid(0, 12), many.recovery);
    QTextEdit *details = box->findChild<QTextEdit *>();
    QVERIFY(details);
    QTRY_VERIFY(details->isVisible());
    QVERIFY(details->toPlainText().contains(many.recovery.constLast()));
    box->close();
}

void ResizeTests::metadataLossIsSaid()
{
    // Where the writer is meant to keep the metadata (macOS's ImageIO), a photo saved by Qt's
    // instead is said to have lost it: after the job, and in the window beforehand
    const QStringList photos = makeFolder("metadata", { QSize(1200, 800), QSize(1100, 800) });
    QVERIFY(photos.size() == 2);
    BomResizer resizer;
    resizer.setMetadataExpected(true);
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    Settings settings;
    settings.preset = Preset::Half;
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, photos, settings));
    QCOMPARE(result.notes.size(), 2);
    QVERIFY(result.notes.at(0).startsWith(QStringLiteral("IMG_1.jpg: Saved without")));
    // Kept: nothing said
    resizer.setEncoder([](const QString &source, const PhotoResize::Output &output, QString *error,
                          bool *kept) {
        const QByteArray data = PhotoResize::encodeWithQt(source, output, error);
        if (kept)
            *kept = true;
        return data;
    });
    QVERIFY(runJob(resizer, jobFor(resizer, photos, settings)).notes.isEmpty());

    // The window: the one photo's estimate went through Qt's writer
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    BomResizeWindow *window = openWindow(resizer, photos.at(0));
    auto *note = window->findChild<QLabel *>("metadataNote");
    QTRY_VERIFY(note->isVisible());
    QCOMPARE(note->text(),
             QStringLiteral("This photo won't keep when and where it was taken, or the camera."));
    window->setFolderMode(true);
    window->reject();
    window = openWindow(resizer, photos.at(0), photos);
    window->setFolderMode(true);
    QTRY_VERIFY(window->isReady());
    note = window->findChild<QLabel *>("metadataNote");
    QCOMPARE(note->text(),
             QStringLiteral("2 won't keep when and where they were taken, or the camera."));
    window->reject();
    // Where only Qt writes, the window says it of the system
    resizer.setMetadataExpected(false);
    window = openWindow(resizer, photos.at(0));
    QCOMPARE(window->findChild<QLabel *>("metadataNote")->text(),
             QStringLiteral("On this system, smaller photos don't keep when and where they were "
                            "taken, or the camera."));
    window->reject();
}

void ResizeTests::windowForOnePhoto()
{
    const QStringList photos = makeFolder("one", { QSize(2976, 1600) });
    QVERIFY(!photos.isEmpty());
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    auto *window = new BomResizeWindow(nullptr, sourceFor(photos.at(0), photos), &resizer);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    // Until the photo is read again as a file, the main button waits
    if (!window->isReady())
        QVERIFY(!window->mainButton()->isEnabled());
    QTRY_VERIFY(window->isReady());

    // As captured: the first size that makes it smaller is chosen, each size's result shows
    QCOMPARE(window->settings().preset, Preset::Long2048);
    QCOMPARE(window->presetValue(Preset::Long2048), QStringLiteral("2048 × 1101"));
    QCOMPARE(window->presetValue(Preset::Long1080), QStringLiteral("1080 × 581"));
    QCOMPARE(window->presetValue(Preset::Half), QStringLiteral("1488 × 800"));
    QCOMPARE(window->copyValue(), QStringLiteral("IMG_1 (smaller).jpg"));
    QCOMPARE(window->mainButton()->text(), QStringLiteral("Save Copy"));
    QVERIFY(window->mainButton()->isEnabled());
    QVERIFY(window->mainButton()->isDefault());
    QCOMPARE(window->cancelButton()->text(), QStringLiteral("Cancel"));
    // No folder choice for a folder of one
    QVERIFY(!window->findChild<QWidget *>("scope")->isVisible());
    // A JPEG: no kind-of-file row, but its quality
    QVERIFY(!window->findChild<QWidget *>("format")->isVisible());
    QVERIFY(window->findChild<QWidget *>("quality")->isVisible());
    // The bytes the copy will have, made in memory by the same writer
    QCOMPARE(window->bytesBeforeText(),
             QLocale("en").formattedDataSize(QFileInfo(photos.at(0)).size(), 1,
                                             QLocale::DataSizeSIFormat)
                     + QStringLiteral("  →"));
    PhotoResize::Output output =
            PhotoResize::outputFor(PhotoResize::readPhoto(photos.at(0)), window->settings());
    const qint64 exact = PhotoResize::encodeWithQt(photos.at(0), output, nullptr).size();
    QTRY_COMPARE(window->bytesAfterText(),
                 QStringLiteral("about ")
                         + QLocale("en").formattedDataSize(exact, 1, QLocale::DataSizeSIFormat));

    // A size typed in: pixels, then percent
    window->setCustom(1600, PhotoResize::Unit::Pixels);
    QCOMPARE(window->presetValue(Preset::Custom), QStringLiteral("1600 × 860"));
    QVERIFY(window->findChild<BomEdit::ChoiceRow *>("preset3")->isChecked());
    window->setCustom(25, PhotoResize::Unit::Percent);
    QCOMPARE(window->presetValue(Preset::Custom), QStringLiteral("744 × 400"));
    QCOMPARE(window->findChild<QSpinBox *>("customValue")->value(), 25);
    QCOMPARE(window->findChild<QSpinBox *>("customValue")->maximum(), 99);
    // Larger than it is: never
    window->setCustom(4000, PhotoResize::Unit::Pixels);
    QCOMPARE(window->presetValue(Preset::Custom), QStringLiteral("Already smaller"));
    QVERIFY(!window->mainButton()->isEnabled());
    QCOMPARE(window->bytesAfterText(), QStringLiteral("Already smaller"));

    // Replacing: its own words, and what happens where the Trash can't take an original
    window->setPreset(Preset::Half);
    QVERIFY(!window->findChild<QWidget *>("replaceNote")->isVisible());
    window->setReplaceOriginal(true);
    QCOMPARE(window->mainButton()->text(), QStringLiteral("Resize"));
    QVERIFY(window->findChild<BomEdit::ChoiceRow *>("replace")->isChecked());
    QVERIFY(!window->findChild<BomEdit::ChoiceRow *>("copy")->isChecked());
    QVERIFY(window->findChild<QWidget *>("replaceNote")->isVisible());
    QCOMPARE(window->findChild<BomEdit::ChoiceRow *>("replace")->value(),
#ifdef Q_OS_WIN
             QStringLiteral("Original goes to Recycle Bin"));
#else
             QStringLiteral("Original goes to Trash"));
#endif

    // Closing it leaves the photo as it was
    window->reject();
    QCOMPARE(filesIn(QFileInfo(photos.at(0)).absolutePath()), QStringList("IMG_1.jpg"));
}

void ResizeTests::windowForSmallPhoto()
{
    const QStringList photos = makeFolder("small", { QSize(900, 640) });
    QVERIFY(!photos.isEmpty());
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    BomResizeWindow *window = openWindow(resizer, photos.at(0));
    // Neither long edge makes it smaller: they say so and can't be chosen; half is chosen
    QCOMPARE(window->presetValue(Preset::Long2048), QStringLiteral("Already smaller"));
    QCOMPARE(window->presetValue(Preset::Long1080), QStringLiteral("Already smaller"));
    QVERIFY(!window->isPresetEnabled(Preset::Long2048));
    QVERIFY(!window->isPresetEnabled(Preset::Long1080));
    QVERIFY(!window->findChild<BomEdit::ChoiceRow *>("preset0")->isEnabled());
    QCOMPARE(window->settings().preset, Preset::Half);
    QCOMPARE(window->presetValue(Preset::Half), QStringLiteral("450 × 320"));
    QVERIFY(window->mainButton()->isEnabled());
    window->reject();
}

void ResizeTests::windowForPng()
{
    const QStringList photos = makeFolder("png", { QSize(2400, 1600) }, "png");
    QVERIFY(!photos.isEmpty());
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    BomResizeWindow *window = openWindow(resizer, photos.at(0));
    // Not a JPEG: the kind of file shows, as it is; no quality for a PNG
    auto *format = window->findChild<BomPopup *>("format");
    QVERIFY(format->isVisible());
    QVERIFY(format->isEnabled());
    QCOMPARE(format->itemText(0), QStringLiteral("Original (PNG)"));
    QCOMPARE(format->currentIndex(), 0);
    QVERIFY(!window->findChild<QWidget *>("quality")->isVisible());
    QVERIFY(!window->findChild<QWidget *>("formatNote")->isVisible());
    QCOMPARE(window->copyValue(), QStringLiteral("IMG_1 (smaller).png"));
    // As a JPEG: the quality shows, the copy is a .jpg
    window->setToJpeg(true);
    QCOMPARE(format->currentIndex(), 1);
    QVERIFY(window->findChild<QWidget *>("quality")->isVisible());
    QCOMPARE(window->copyValue(), QStringLiteral("IMG_1 (smaller).jpg"));
    window->reject();
}

void ResizeTests::windowForKindBomCantWrite()
{
    // A BMP (as WebP or GIF): saved as JPEG, and the window says so; JPEG is the only kind offered
    const QStringList photos = makeFolder("bmp", { QSize(1600, 1200) }, "bmp");
    QVERIFY(!photos.isEmpty());
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    BomResizeWindow *window = openWindow(resizer, photos.at(0));
    auto *format = window->findChild<BomPopup *>("format");
    QVERIFY(format->isVisible());
    QCOMPARE(format->count(), 1);
    QCOMPARE(format->currentText(), QStringLiteral("JPEG"));
    QVERIFY(!format->isEnabled());
    auto *note = window->findChild<QLabel *>("formatNote");
    QVERIFY(note->isVisible());
    QCOMPARE(note->text(), QStringLiteral("Bom can't save BMP files, so it's saved as JPEG."));
    QVERIFY(window->findChild<QWidget *>("quality")->isVisible());
    QCOMPARE(window->copyValue(), QStringLiteral("IMG_1 (smaller).jpg"));
    window->reject();

    // In a folder with photos Bom can keep, the others are counted
    const QString png = QFileInfo(photos.at(0)).dir().filePath("shot.png");
    QVERIFY(scene(QSize(1600, 1200)).save(png));
    window = openWindow(resizer, photos.at(0), { photos.at(0), png });
    window->setFolderMode(true);
    QTRY_VERIFY(window->isReady());
    format = window->findChild<BomPopup *>("format");
    QCOMPARE(format->count(), 2);
    QCOMPARE(format->itemText(0), QStringLiteral("Original"));
    QCOMPARE(window->findChild<QLabel *>("formatNote")->text(),
             QStringLiteral("1 can't be saved in their own format, so they're saved as JPEG."));
    window->setToJpeg(true);
    QVERIFY(!window->findChild<QWidget *>("formatNote")->isVisible());
    window->reject();
}

void ResizeTests::windowForFolderSkipsSmallOnes()
{
    const QStringList photos = makeFolder(
            "folder",
            { QSize(2976, 1600), QSize(1600, 1200), QSize(3000, 2000), QSize(4000, 3000) });
    QVERIFY(photos.size() == 4);
    QStringList folder = photos;
    // A drawing in the folder: it can't be resized
    const QString svg = QFileInfo(photos.at(0)).dir().filePath("logo.svg");
    QFile svgFile(svg);
    QVERIFY(svgFile.open(QIODevice::WriteOnly));
    svgFile.write("<svg xmlns='http://www.w3.org/2000/svg' width='3000' height='2000'/>");
    svgFile.close();
    folder << svg;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    BomResizeWindow *window = openWindow(resizer, photos.at(0), folder);
    auto *scope = static_cast<BomEdit::Segmented *>(window->findChild<QWidget *>("scope"));
    QVERIFY(scope->isVisible());
    QCOMPARE(scope->accessibleDescription(), QStringLiteral("This Photo"));

    window->setFolderMode(true);
    QTRY_VERIFY(window->isFolderRead());
    QCOMPARE(scope->current(), 1);
    // The largest each gives, the small one left as it is and said so
    QCOMPARE(window->presetValue(Preset::Long2048), QStringLiteral("Up to 2048 × 1536"));
    QCOMPARE(window->changedCount(), 3);
    QCOMPARE(window->mainButton()->text(), QStringLiteral("Save 3 Copies"));
    QCOMPARE(window->copyValue(), QStringLiteral("3 photos"));
    const auto *note = window->findChild<QLabel *>("sizeNote");
    QVERIFY(note->isVisible());
    QCOMPARE(note->text(),
             QStringLiteral("1 already small enough, left as is · 1 can't be "
                            "resized, left as is"));
    // Half makes every photo smaller
    window->setPreset(Preset::Half);
    QCOMPARE(window->changedCount(), 4);
    QCOMPARE(window->presetValue(Preset::Half), QStringLiteral("Up to 2000 × 1500"));
    // Back to this photo
    window->setFolderMode(false);
    QCOMPARE(scope->current(), 0);
    QCOMPARE(window->mainButton()->text(), QStringLiteral("Save Copy"));
    window->reject();
}

void ResizeTests::windowWorksAndCloses()
{
    const QStringList photos =
            makeFolder("works", { QSize(2400, 1600), QSize(1000, 800), QSize(3000, 2000) });
    QVERIFY(photos.size() == 3);
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    QSemaphore gate;
    std::atomic<int> started(0);
    std::atomic<bool> hold(true);
    BomResizer resizer;
    resizer.setEncoder([&](const QString &source, const PhotoResize::Output &output, QString *error,
                           bool *kept) {
        // The job's first photo is held (the window's own estimate is let through first)
        if (hold && ++started == 1)
            gate.acquire();
        return PhotoResize::encodeWithQt(source, output, error, kept);
    });
    hold = false;
    QPointer<BomResizeWindow> window = openWindow(resizer, photos.at(0), photos);
    QTRY_VERIFY(!window->bytesAfterText().contains(QStringLiteral("…")));
    window->setFolderMode(true);
    QTRY_VERIFY(window->isReady());
    QCOMPARE(window->changedCount(), 2);
    hold = true;
    started = 0;

    // Working: the choices rest, the progress shows, Stop stops before the next photo; with
    // nothing done yet, the window stays
    window->mainButton()->click();
    // (once it has checked, off the GUI thread, that the photos are still the files it read)
    QVERIFY(!window->mainButton()->isEnabled());
    QTRY_VERIFY(window->isWorking());
    QVERIFY(!window->mainButton()->isEnabled());
    QCOMPARE(window->cancelButton()->text(), QStringLiteral("Stop"));
    QVERIFY(!window->findChild<BomEdit::ChoiceRow *>("preset0")->isEnabled());
    QTRY_COMPARE(started.load(), 1);
    auto *progress = window->findChild<BomEdit::ProgressLine *>();
    QVERIFY(progress->isVisible());
    // The first photo can't be stopped half way: Stop comes after it, and it is done
    window->cancelButton()->click();
    gate.release();
    QTRY_VERIFY(!window);
    QTRY_VERIFY(!resizer.isRunning());
    QCOMPARE(filesIn(folder),
             QStringList({ "IMG_1 (smaller).jpg", "IMG_1.jpg", "IMG_2.jpg", "IMG_3.jpg" }));

    // Again, to the end: it closes, the copies are there
    hold = false;
    window = openWindow(resizer, photos.at(0), photos);
    window->setFolderMode(true);
    QTRY_VERIFY(window->isReady());
    BomResizer::Result result;
    connect(&resizer, &BomResizer::finished, this,
            [&result](const BomResizer::Result &finished) { result = finished; });
    window->mainButton()->click();
    QTRY_VERIFY(!window);
    QCOMPARE(result.copies, 2);
    QCOMPARE(QImage(QDir(folder).filePath("IMG_3 (smaller).jpg")).size(), QSize(2048, 1365));
    QCOMPARE(QFileInfo(result.copyPaths.value(0)).fileName(),
             QStringLiteral("IMG_1 (smaller 2).jpg"));

    // The photo changed since the window read it: the press reads it again (its new size, and
    // which file it is now) and nothing is made smaller; the window stays, and the next press
    // makes it smaller as it is now, rather than finding it changed every time
    window = openWindow(resizer, photos.at(2));
    QTRY_VERIFY(window->isReady());
    QCOMPARE(window->presetValue(Preset::Half), QStringLiteral("1500 × 1000"));
    QVERIFY(scene(QSize(2900, 2000)).save(photos.at(2)));
    result = {};
    window->mainButton()->click();
    QTRY_COMPARE(window->presetValue(Preset::Half), QStringLiteral("1450 × 1000"));
    QTRY_VERIFY(window->isReady() && window->mainButton()->isEnabled());
    QVERIFY(window);
    QVERIFY(!window->isWorking());
    QVERIFY(!resizer.isRunning());
    QCOMPARE(result.copies, 0);
    window->setPreset(Preset::Half);
    window->mainButton()->click();
    QTRY_VERIFY(!window);
    QCOMPARE(result.copies, 1);
    QVERIFY(result.failures.isEmpty());
    QCOMPARE(QImage(result.copyPaths.value(0)).size(), QSize(1450, 1000));
}

void ResizeTests::choicesAfterThePressDontChangeTheJob()
{
    // The press makes the job as the choices are then. While the photos are checked to be the
    // files read, before the job starts, the choices rest; and one that slips in all the same
    // (a copy pressed for, then "replace" chosen) doesn't change what is done
    const QStringList photos = makeFolder("pressed", { QSize(1600, 1200) });
    QVERIFY(photos.size() == 1);
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    useTrash(resizer);
    QPointer<BomResizeWindow> window = openWindow(resizer, photos.at(0));
    QTRY_VERIFY(window->isReady());
    window->setPreset(Preset::Half);
    window->setReplaceOriginal(false);
    BomResizer::Result result;
    bool finished = false;
    connect(&resizer, &BomResizer::finished, this, [&](const BomResizer::Result &done) {
        result = done;
        finished = true;
    });

    window->mainButton()->click();
    QVERIFY(!resizer.isRunning());
    QVERIFY(!window->mainButton()->isEnabled());
    for (const char *name : { "preset0", "customValue", "quality", "copy", "replace" }) {
        auto *control = window->findChild<QWidget *>(QLatin1String(name));
        QVERIFY2(control, name);
        QVERIFY2(!control->isEnabled(), name);
    }
    window->setReplaceOriginal(true);
    window->setPreset(Preset::Custom);

    QTRY_VERIFY(finished);
    QCOMPARE(result.copies, 1);
    QCOMPARE(result.replaced, 0);
    QVERIFY(!result.replaceJob);
    QVERIFY(trash.asked.isEmpty());
    QCOMPARE(QImage(photos.at(0)).size(), QSize(1600, 1200));
    QCOMPARE(QImage(result.copyPaths.value(0)).size(), QSize(800, 600));
    QTRY_VERIFY(!window);
}

void ResizeTests::windowLayoutFits()
{
    // In English and Korean, light and dark, each state: 460 wide as captured where points are
    // pixels (macOS; the ResizeTests72 run), wider only where bigger type needs it, every visible
    // part inside the window, no row's words or value cut, the footer's words clear of its buttons
    const QStringList photos = makeFolder("layout", { QSize(2976, 1600), QSize(1200, 900) });
    QVERIFY(photos.size() == 2);
    const QString png = makeFolder("layoutpng", { QSize(2400, 1600) }, "png").value(0);
    QVERIFY(!png.isEmpty());
    const QString bmp = makeFolder("layoutbmp", { QSize(2400, 1600) }, "bmp").value(0);
    QVERIFY(!bmp.isEmpty());
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);

    const auto check = [&](BomResizeWindow *window, const QString &what) {
        QCoreApplication::processEvents();
#ifdef Q_OS_MACOS
        // macOS's own type at its own scale
        if (window->logicalDpiY() == 72)
            QCOMPARE(window->width(), 460);
#endif
        QVERIFY2(window->width() >= 460, qPrintable(what));
        const QRect inside = window->rect();
        const auto widgets = window->findChildren<QWidget *>();
        for (const QWidget *widget : widgets) {
            if (!widget->isVisibleTo(window) || widget->isWindow())
                continue;
            const QRect area(widget->mapTo(window, QPoint(0, 0)), widget->size());
            QVERIFY2(inside.contains(area),
                     qPrintable(QStringLiteral("%1: %2 %3 outside")
                                        .arg(what, widget->metaObject()->className(),
                                             widget->objectName())));
            if (const auto *label = qobject_cast<const QLabel *>(widget)) {
                if (!label->wordWrap() && !label->text().isEmpty()) {
                    QVERIFY2(label->width() >= label->sizeHint().width() - 1,
                             qPrintable(QStringLiteral("%1: \"%2\" cut").arg(what, label->text())));
                }
            }
        }
        // The footer's words end before Cancel starts
        const QWidget *after = window->findChild<QLabel *>("bytesAfter");
        const QRect afterArea(after->mapTo(window, QPoint(0, 0)), after->size());
        const QRect cancelArea(window->cancelButton()->mapTo(window, QPoint(0, 0)),
                               window->cancelButton()->size());
        if (after->isVisible())
            QVERIFY2(afterArea.right() < cancelArea.left(), qPrintable(what));
    };

    for (const QString &language : { QStringLiteral("en"), QStringLiteral("ko") }) {
        QTranslator translator;
        if (language == QLatin1String("ko")) {
            if (!loadKorean(translator))
                continue;
            QCoreApplication::installTranslator(&translator);
        }
        for (const int appearance : { 1, 2 }) {
            setOption("appearance", appearance);
            const QString look = language + (appearance == 1 ? "-light" : "-dark");
            BomResizeWindow *window = openWindow(resizer, photos.at(0), photos);
            check(window, look + "-photo");
            window->setFolderMode(true);
            QTRY_VERIFY(window->isFolderRead());
            check(window, look + "-folder");
            window->setCustom(1600, PhotoResize::Unit::Pixels);
            window->setReplaceOriginal(true);
            window->setMetadataKept(false);
            check(window, look + "-custom-replace");
            window->reject();

            window = openWindow(resizer, png);
            window->setToJpeg(true);
            check(window, look + "-png-jpeg");
            window->reject();

            window = openWindow(resizer, bmp);
            check(window, look + "-bmp");
            window->reject();
        }
        if (language == QLatin1String("ko"))
            QCoreApplication::removeTranslator(&translator);
    }
    setOption("appearance", QVariant());
}

void ResizeTests::photoWindowOpensIt()
{
    const QStringList photos = makeFolder("photowindow", { QSize(1600, 1200), QSize(1200, 900) });
    QVERIFY(photos.size() == 2);
    auto *window = new MainWindow;
    window->resize(780, 560);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->findChild<BomToast *>()->setFadeDuration(0);

    // Without a photo there is nothing to resize
    const auto clones = qvApp->getActionManager().getAllClonesOfAction("resize", window);
    QVERIFY(clones.size() >= 2);
    for (QAction *clone : clones)
        QVERIFY(!clone->isEnabled());

    window->openFile(photos.at(0));
    QTRY_VERIFY(window->getIsPixmapLoaded());
    for (QAction *clone : clones)
        QVERIFY(clone->isEnabled());

    // The right-click menu's, after the rotations
    auto *contextMenu = window->findChild<QMenu *>("contextMenu");
    QAction *resize = nullptr;
    QStringList keys;
    const auto actions = contextMenu->actions();
    for (QAction *action : actions) {
        keys << (action->isSeparator() ? QStringLiteral("-") : ActionManager::actionKey(action));
        if (ActionManager::actionKey(action) == QLatin1String("resize"))
            resize = action;
    }
    QVERIFY(resize);
    QCOMPARE(keys.mid(0, 6),
             QStringList({ "share", "-", "rotateleft", "rotateright", "resize", "-" }));
    QCOMPARE(resize->text(), QStringLiteral("Re&size..."));
    QVERIFY(resize->shortcut().isEmpty());
    resize->trigger();
    BomResizeWindow *sheet = nullptr;
    QTRY_VERIFY((sheet = window->findChild<BomResizeWindow *>()) != nullptr);
    QTRY_VERIFY(sheet->isVisible());
    QTRY_VERIFY(sheet->isReady());
    QCOMPARE(sheet->windowModality(), Qt::WindowModal);
    QCOMPARE(sheet->copyValue(), QStringLiteral("IMG_1 (smaller).jpg"));
    // The folder's photos come from the photo window, in its order
    QVERIFY(sheet->findChild<QWidget *>("scope")->isVisible());

    // Saved: the note, and its Undo takes the copy away
    sheet->setPreset(Preset::Half);
    sheet->mainButton()->click();
    auto *toast = window->findChild<BomToast *>();
    QTRY_VERIFY(toast->isShowing());
    QCOMPARE(toast->text(), QStringLiteral("Saved a Copy"));
    QCOMPARE(toast->actionText(), QStringLiteral("Undo"));
    QTRY_VERIFY(!window->findChild<BomResizeWindow *>());
    const QString copy = QFileInfo(photos.at(0)).dir().filePath("IMG_1 (smaller).jpg");
    QCOMPARE(QImage(copy).size(), QSize(800, 600));
    toast->actionButton()->click();
    QTRY_VERIFY(!QFile::exists(copy));
    QCOMPARE(QImage(photos.at(0)).size(), QSize(1600, 1200));
    closeWindow(window);
}

void ResizeTests::photoWindowReplacesAndUndoes()
{
    const QStringList photos = makeFolder("photoreplace", { QSize(1600, 1200), QSize(1200, 900) });
    QVERIFY(photos.size() == 2);
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray original = digest(photos.at(0));
    auto *window = new MainWindow;
    window->resize(780, 560);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->findChild<BomToast *>()->setFadeDuration(0);
    window->openFile(photos.at(0));
    QTRY_VERIFY(window->getIsPixmapLoaded());
    QCOMPARE(window->getCurrentFileDetails().baseImageSize, QSize(1600, 1200));

    const auto replace = [window](bool toJpeg) {
        window->openResizeWindow();
        BomResizeWindow *sheet = nullptr;
        if (!QTest::qWaitFor(
                    [&]() { return (sheet = window->findChild<BomResizeWindow *>()) != nullptr; },
                    5000)
            || !QTest::qWaitFor([&]() { return sheet->isReady(); }, 5000))
            return false;
        sheet->setPreset(Preset::Half);
        sheet->setReplaceOriginal(true);
        sheet->setToJpeg(toJpeg);
        sheet->mainButton()->click();
        return true;
    };
    QVERIFY(replace(false));
    auto *toast = window->findChild<BomToast *>();
    QTRY_VERIFY(toast->isShowing());
    QCOMPARE(toast->text(), QStringLiteral("Resized"));
    // The original went to the (stand-in) Trash, through deleting's way; the smaller photo shows
    QCOMPARE(trash.askedNames(), QStringList("IMG_1.jpg"));
    QTRY_COMPARE(window->getCurrentFileDetails().baseImageSize, QSize(800, 600));

    // Undo: the original back, and shown
    toast->actionButton()->click();
    QTRY_COMPARE(window->getCurrentFileDetails().baseImageSize, QSize(1600, 1200));
    QCOMPARE(digest(photos.at(0)), original);

    // A folder without a Trash: nothing asked, a copy instead, and the note says so
    trash.refuseAll = true;
    QVERIFY(replace(false));
    QTRY_COMPARE(toast->text(), QStringLiteral("Couldn't use the Trash, so saved a copy"));
    QVERIFY(!messageBox());
    QCOMPARE(digest(photos.at(0)), original);
    QVERIFY(QFile::exists(QDir(folder).filePath("IMG_1 (smaller).jpg")));
    toast->actionButton()->click();
    QTRY_VERIFY(!QFile::exists(QDir(folder).filePath("IMG_1 (smaller).jpg")));
    QCOMPARE(window->getCurrentFileDetails().fileInfo.absoluteFilePath(), photos.at(0));
    closeWindow(window);
}

void ResizeTests::photoWindowNoteStaysAfterTheSheetCloses()
{
    // End to end through the photo window, as the menu (and the capture hook) opens it, with the
    // note's own fade and time: the sheet's main button, the job, the sheet closing, and the note
    // that follows it in sight, with its text and Undo, for its whole time (nothing that the new
    // file, the sheet's closing or the shown photo's reload sets off hides or replaces it), and
    // then gone. A copy first, then a replacement through the stand-in Trash.
    const QStringList photos = makeFolder("photonote", { QSize(1600, 1200), QSize(1200, 900) });
    QVERIFY(photos.size() == 2);
    auto *window = new MainWindow;
    window->resize(780, 560);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->openFile(photos.at(0));
    QTRY_VERIFY(window->getIsPixmapLoaded());
    auto *toast = window->findChild<BomToast *>();

    const auto run = [&](bool replace, const QString &text) {
        window->openResizeWindow();
        BomResizeWindow *sheet = nullptr;
        QTRY_VERIFY((sheet = window->findChild<BomResizeWindow *>()) != nullptr);
        QTRY_VERIFY(sheet->isVisible() && sheet->isReady());
        sheet->setPreset(Preset::Half);
        sheet->setReplaceOriginal(replace);
        QVERIFY(sheet->mainButton()->isEnabled());
        QElapsedTimer clock;
        clock.start();
        sheet->mainButton()->click();

        // In sight, faded in, where it belongs, with its words and its action
        QTRY_VERIFY(!window->findChild<BomResizeWindow *>());
        QTRY_VERIFY(toast->isShowing() && toast->isVisible() && toast->revealAmount() == 1.0);
        QCOMPARE(toast->text(), text);
        QCOMPARE(toast->actionText(), QStringLiteral("Undo"));
        QVERIFY(!toast->isHeldBack());
        QVERIFY(window->rect().contains(toast->mapTo(window, toast->rect().center())));

        // Still so well into its time, whatever followed (the job's last steps, the sheet going,
        // a reload of the shown photo, the window laying out again)
        const qint64 shown = clock.elapsed();
        QTest::qWait(qMax<qint64>(0, 3200 - shown));
        QVERIFY(toast->isShowing());
        QVERIFY(toast->isVisible());
        QVERIFY(!toast->isHeldBack());
        QCOMPARE(toast->revealAmount(), 1.0);
        QCOMPARE(toast->text(), text);

        // And gone once its time is up
        QTRY_VERIFY_WITH_TIMEOUT(!toast->isShowing() && !toast->isVisible(), 3000);
    };

    run(false, QStringLiteral("Saved a Copy"));
    if (QTest::currentTestFailed())
        return;
    QVERIFY(QFile::exists(QFileInfo(photos.at(0)).dir().filePath("IMG_1 (smaller).jpg")));
    run(true, QStringLiteral("Resized"));
    if (QTest::currentTestFailed())
        return;
    QCOMPARE(trash.askedNames(), QStringList("IMG_1.jpg"));
    QTRY_COMPARE(window->getCurrentFileDetails().baseImageSize, QSize(800, 600));
    closeWindow(window);
}

void ResizeTests::photoWindowWritesTurnsFirst()
{
    // Turns still waiting to be written into a photo's file (spec §6.13) go in first: before the
    // sheet reads the photo (it shows the turned size), before it reads the folder's photos, and
    // before the job, so the job finds the files it read and refuses none as changed. Once a
    // photo is replaced, the rotation saver keeps no track of the old file.
    BomRotationSaver::setWriterForTests(&turnPixels);
    const auto noWriter = qScopeGuard([]() { BomRotationSaver::setWriterForTests({}); });
    const QStringList photos = makeFolder("turned", { QSize(1200, 800), QSize(1000, 800) });
    QVERIFY(photos.size() == 2);
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    auto *window = new MainWindow;
    window->resize(780, 560);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    auto *saver = window->findChild<BomRotationSaver *>();
    QVERIFY(saver && saver->canSave());
    // Turns wait long enough to still be waiting when Resize… opens
    saver->setCoalesceMsec(60000);
    window->openFile(photos.at(0));
    QTRY_VERIFY(window->getIsPixmapLoaded());

    // Turned a moment ago: the sheet writes it first and shows it turned
    window->rotateRight();
    QVERIFY(saver->isBusy(photos.at(0)));
    QCOMPARE(QImage(photos.at(0)).size(), QSize(1200, 800));
    window->openResizeWindow();
    BomResizeWindow *sheet = nullptr;
    QTRY_VERIFY((sheet = window->findChild<BomResizeWindow *>()) != nullptr);
    QTRY_VERIFY(sheet->isReady());
    QVERIFY(!saver->isBusy(photos.at(0)));
    QCOMPARE(QImage(photos.at(0)).size(), QSize(800, 1200));
    QCOMPARE(sheet->presetValue(Preset::Half), QStringLiteral("400 × 600"));

    // The folder's other photo, turned and waiting too: written before the folder is read
    saver->turned(photos.at(1), QVImageCore::getFileVersion(photos.at(1)), 1, false);
    QVERIFY(saver->isBusy(photos.at(1)));
    sheet->setFolderMode(true);
    QTRY_VERIFY(sheet->isFolderRead());
    QVERIFY(!saver->isBusy(photos.at(1)));
    QCOMPARE(QImage(photos.at(1)).size(), QSize(800, 1000));
    sheet->setPreset(Preset::Half);
    sheet->mainButton()->click();
    auto *toast = window->findChild<BomToast *>();
    QTRY_COMPARE(toast->text(), QStringLiteral("Saved 2 Copies"));
    QVERIFY(!messageBox());
    QCOMPARE(QImage(QDir(folder).filePath("IMG_1 (smaller).jpg")).size(), QSize(400, 600));
    QCOMPARE(QImage(QDir(folder).filePath("IMG_2 (smaller).jpg")).size(), QSize(400, 500));
    toast->actionButton()->click();
    QTRY_VERIFY(!QFile::exists(QDir(folder).filePath("IMG_1 (smaller).jpg")));
    QTRY_VERIFY(!window->findChild<BomResizer *>()->isUndoing());

    // Replaced: the saver no longer keeps track of the old file (its turns' Undo is over)
    QVERIFY(saver->group(photos.at(0)) != 0);
    window->openResizeWindow();
    QTRY_VERIFY((sheet = window->findChild<BomResizeWindow *>()) != nullptr);
    QTRY_VERIFY(sheet->isReady());
    sheet->setPreset(Preset::Half);
    sheet->setReplaceOriginal(true);
    sheet->mainButton()->click();
    QTRY_COMPARE(toast->text(), QStringLiteral("Resized"));
    QCOMPARE(saver->group(photos.at(0)), quint64(0));
    QVERIFY(!saver->isBusy(photos.at(0)));
    QTRY_COMPARE(window->getCurrentFileDetails().baseImageSize, QSize(400, 600));
    closeWindow(window);
}

namespace {

// The photo window's actions that change its photos or open another sheet, and some that don't
const QStringList editActions = { "rotateright", "rotateleft", "delete", "deletepermanent",
                                  "undo",        "rename",     "resize" };
const QStringList freeActions = { "copy", "share", "showfileinfo", "nextfile", "previousfile" };

// Whether every one of the window's copies of the action is enabled (or every one disabled)
bool actionEnabled(MainWindow *window, const QString &key, bool enabled)
{
    const auto clones = qvApp->getActionManager().getAllClonesOfAction(key, window);
    for (const QAction *clone : clones) {
        if (clone->isEnabled() != enabled)
            return false;
    }
    return true;
}

bool messageBoxShows()
{
    const auto widgets = QApplication::allWidgets();
    for (QWidget *widget : widgets) {
        if (qobject_cast<QMessageBox *>(widget) && widget->isVisible())
            return true;
    }
    return false;
}

} // namespace

void ResizeTests::photoWindowWaitsWhileASheetIsOpen()
{
    // While Resize… or Rename… is open on a photo window (spec §6.15) nothing else turns, moves
    // or renames its photos and no second sheet opens: those actions are off, and they refuse when
    // asked all the same, as the macOS menu bar's items may be (they go to the last photo window
    // used, whatever sheet is on it). Showing, copying and sharing go on.
    BomRotationSaver::setWriterForTests(&turnPixels);
    const auto noWriter = qScopeGuard([]() { BomRotationSaver::setWriterForTests({}); });
    const QStringList photos =
            makeFolder("sheetopen", { QSize(1200, 800), QSize(1000, 800), QSize(900, 600) });
    QVERIFY(photos.size() == 3);
    auto *window = new MainWindow;
    window->resize(780, 560);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->findChild<BomToast *>()->setFadeDuration(0);
    auto *saver = window->findChild<BomRotationSaver *>();
    QVERIFY(saver && saver->canSave());
    saver->setCoalesceMsec(60000);
    auto *bar = window->findChild<BomControlBar *>();

    // A deletion that Restore from Trash could put back
    window->openFile(photos.at(2));
    QTRY_VERIFY(window->getIsPixmapLoaded());
    window->deleteFile(false);
    QTRY_VERIFY(!QFile::exists(photos.at(2)));
    QCOMPARE(window->getDeletedFiles().size(), 1);
    window->openFile(photos.at(0));
    QTRY_COMPARE(window->getCurrentFileDetails().fileInfo.absoluteFilePath(), photos.at(0));
    QTRY_VERIFY(window->getIsPixmapLoaded());
    for (const QString &key : editActions + freeActions)
        QVERIFY2(actionEnabled(window, key, true), qPrintable(key));
    QVERIFY(bar->button(BomControlBar::Button::Rotate)->isEnabled());
    QVERIFY(bar->button(BomControlBar::Button::Delete)->isEnabled());

    auto &actionManager = qvApp->getActionManager();
    const auto checkWaits = [&]() {
        for (const QString &key : editActions)
            QVERIFY2(actionEnabled(window, key, false), qPrintable(key));
        for (const QString &key : freeActions)
            QVERIFY2(actionEnabled(window, key, true), qPrintable(key));
        QVERIFY(!bar->button(BomControlBar::Button::Rotate)->isEnabled());
        QVERIFY(!bar->button(BomControlBar::Button::Delete)->isEnabled());
        QVERIFY(bar->button(BomControlBar::Button::Share)->isEnabled());

        // Asked as the menu bar asks: nothing turns, goes to the Trash or comes back from it, and
        // no other sheet or question opens
        for (const QString &key : editActions)
            ActionManager::actionTriggered(actionManager.getAction(key), window);
        window->rotateRight();
        window->rotateLeft();
        window->deleteFile(false);
        window->undoDelete();
        QCoreApplication::processEvents();
        QVERIFY(!saver->isBusy(photos.at(0)));
        QCOMPARE(QImage(photos.at(0)).size(), QSize(1200, 800));
        QCOMPARE(trash.asked.size(), 1);
        QVERIFY(QFile::exists(photos.at(0)));
        QVERIFY(!QFile::exists(photos.at(2)));
        QCOMPARE(window->getDeletedFiles().size(), 1);
        QVERIFY(!messageBoxShows());
        QCOMPARE(window->findChildren<BomEdit::Window *>().size(), 1);
        QCOMPARE(window->getCurrentFileDetails().fileInfo.absoluteFilePath(), photos.at(0));
    };

    // Resize…
    window->openResizeWindow();
    BomResizeWindow *resize = window->findChild<BomResizeWindow *>();
    QVERIFY(resize);
    QVERIFY(resize->isVisible());
    QVERIFY(window->isEditBusy());
    checkWaits();
    if (QTest::currentTestFailed())
        return;
    resize->reject();
    QTRY_VERIFY(!window->findChild<BomResizeWindow *>());
    QVERIFY(!window->isEditBusy());
    for (const QString &key : editActions + freeActions)
        QVERIFY2(actionEnabled(window, key, true), qPrintable(key));
    QVERIFY(bar->button(BomControlBar::Button::Rotate)->isEnabled());

    // Rename…, and Resize… asked from the menu bar meanwhile
    window->rename();
    auto *rename = window->findChild<BomRenameWindow *>();
    QVERIFY(rename);
    QVERIFY(rename->isVisible());
    checkWaits();
    if (QTest::currentTestFailed())
        return;
    QVERIFY(!window->findChild<BomResizeWindow *>());
    rename->reject();
    QTRY_VERIFY(!window->findChild<BomRenameWindow *>());
    for (const QString &key : editActions + freeActions)
        QVERIFY2(actionEnabled(window, key, true), qPrintable(key));

    // And all of them work again
    window->rotateRight();
    QVERIFY(saver->isBusy(photos.at(0)));
    window->undoDelete();
    QTRY_VERIFY(QFile::exists(photos.at(2)));
    closeWindow(window);
}

void ResizeTests::photoWindowWaitsWhileUndoing()
{
    // Resize…'s Undo runs off the GUI thread: meanwhile the photo window's actions that change its
    // photos are off and refuse, and turns still waiting for its photos are written before it
    // starts, so Undo finds each file as they leave it
    BomRotationSaver::setWriterForTests(&turnPixels);
    const auto noWriter = qScopeGuard([]() { BomRotationSaver::setWriterForTests({}); });
    const QStringList photos = makeFolder("undoing", { QSize(1200, 800), QSize(1000, 800) });
    QVERIFY(photos.size() == 2);
    auto *window = new MainWindow;
    window->resize(780, 560);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->findChild<BomToast *>()->setFadeDuration(0);
    auto *saver = window->findChild<BomRotationSaver *>();
    QVERIFY(saver && saver->canSave());
    saver->setCoalesceMsec(60000);
    auto *resizer = window->findChild<BomResizer *>();
    window->openFile(photos.at(0));
    QTRY_VERIFY(window->getIsPixmapLoaded());

    // Replaced: the smaller photo shows, and is turned; its turn waits
    window->openResizeWindow();
    BomResizeWindow *sheet = nullptr;
    QTRY_VERIFY((sheet = window->findChild<BomResizeWindow *>()) != nullptr);
    QTRY_VERIFY(sheet->isReady());
    sheet->setPreset(Preset::Half);
    sheet->setReplaceOriginal(true);
    sheet->mainButton()->click();
    auto *toast = window->findChild<BomToast *>();
    QTRY_COMPARE(toast->text(), QStringLiteral("Resized"));
    QTRY_VERIFY(!window->findChild<BomResizeWindow *>());
    QTRY_COMPARE(window->getCurrentFileDetails().baseImageSize, QSize(600, 400));
    for (const QString &key : editActions)
        QVERIFY2(key == QLatin1String("undo") || actionEnabled(window, key, true), qPrintable(key));
    window->rotateRight();
    QVERIFY(saver->isBusy(photos.at(0)));

    // Undo: the turn is written into the smaller photo first (so Undo finds it as the person left
    // it, turned, and leaves it to them), then nothing changes the photos until it ends
    toast->actionButton()->click();
    QVERIFY(!saver->isBusy(photos.at(0)));
    QCOMPARE(QImage(photos.at(0)).size(), QSize(400, 600));
    QVERIFY(resizer->isUndoing());
    QVERIFY(window->isEditBusy());
    for (const QString &key : editActions)
        QVERIFY2(actionEnabled(window, key, false), qPrintable(key));
    for (const QString &key : freeActions)
        QVERIFY2(actionEnabled(window, key, true), qPrintable(key));
    window->rotateRight();
    QVERIFY(!saver->isBusy(photos.at(0)));
    window->deleteFile(false);
    window->openResizeWindow();
    window->rename();
    QVERIFY(trash.asked.size() == 1);
    QVERIFY(window->findChildren<BomEdit::Window *>().isEmpty());

    // Over: the photo turned since stays (Undo says so), and the actions are back
    QTRY_VERIFY(!resizer->isUndoing());
    QCOMPARE(QImage(photos.at(0)).size(), QSize(400, 600));
    QCOMPARE(trash.asked.size(), 1);
    QVERIFY(!window->isEditBusy());
    for (const char *key : { "rotateright", "rotateleft", "delete", "rename", "resize" })
        QVERIFY2(actionEnabled(window, QLatin1String(key), true), key);
    closeWindow(window);
}

void ResizeTests::photoWindowListsCopiesAtOnce()
{
    // Copies saved beside the photos are in the folder's list and the bar's count as soon as the
    // job is done, and out of them as soon as its Undo is
    const QStringList photos = makeFolder("listcopies", { QSize(1200, 800), QSize(1000, 800) });
    QVERIFY(photos.size() == 2);
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    auto *window = new MainWindow;
    window->resize(780, 560);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->findChild<BomToast *>()->setFadeDuration(0);
    auto *bar = window->findChild<BomControlBar *>();
    window->openFile(photos.at(0));
    QTRY_VERIFY(window->getIsPixmapLoaded());
    QCOMPARE(window->getCurrentFileDetails().folderFileInfoList.size(), 2);
    QCOMPARE(bar->positionText(), QStringLiteral("1 / 2"));

    window->openResizeWindow();
    BomResizeWindow *sheet = nullptr;
    QTRY_VERIFY((sheet = window->findChild<BomResizeWindow *>()) != nullptr);
    QTRY_VERIFY(sheet->isReady());
    sheet->setFolderMode(true);
    QTRY_VERIFY(sheet->isFolderRead());
    sheet->setPreset(Preset::Half);
    auto *toast = window->findChild<BomToast *>();
    sheet->mainButton()->click();
    QTRY_COMPARE(toast->text(), QStringLiteral("Saved 2 Copies"));
    QVERIFY(QFile::exists(QDir(folder).filePath("IMG_1 (smaller).jpg")));
    // At once, not at the next photo
    QCOMPARE(window->getCurrentFileDetails().folderFileInfoList.size(), 4);
    QCOMPARE(window->getCurrentFileDetails().fileInfo.absoluteFilePath(), photos.at(0));
    const int index = window->getCurrentFileDetails().loadedIndexInFolder;
    QCOMPARE(window->getCurrentFileDetails().folderFileInfoList.at(index).absoluteFilePath,
             photos.at(0));
    QCOMPARE(bar->positionText(), QStringLiteral("%1 / 4").arg(index + 1));

    toast->actionButton()->click();
    QTRY_VERIFY(!window->findChild<BomResizer *>()->isUndoing());
    QVERIFY(!QFile::exists(QDir(folder).filePath("IMG_1 (smaller).jpg")));
    QCOMPARE(window->getCurrentFileDetails().folderFileInfoList.size(), 2);
    QCOMPARE(bar->positionText(), QStringLiteral("1 / 2"));
    closeWindow(window);
}

void ResizeTests::turnFromAnotherWindowIsReadBeforeTheJob()
{
    // Another window can turn the photo while Resize… is open on this one, its turn still waiting
    // or already saved. Either way the file is no longer the one the window read: the main button
    // reads it again (its turned size, and which file it is now) rather than start a job that
    // finds the photo changed on every press, and the next press makes it smaller as it is now
    BomRotationSaver::setWriterForTests(&turnPixels);
    const auto noWriter = qScopeGuard([]() { BomRotationSaver::setWriterForTests({}); });
    const QStringList photos = makeFolder("otherwindow", { QSize(1200, 800), QSize(1000, 800) });
    QVERIFY(photos.size() == 2);
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const auto openWindow = [&photos]() {
        auto *window = new MainWindow;
        window->resize(780, 560);
        window->show();
        if (!QTest::qWaitForWindowExposed(window))
            return static_cast<MainWindow *>(nullptr);
        window->findChild<BomToast *>()->setFadeDuration(0);
        window->findChild<BomRotationSaver *>()->setCoalesceMsec(60000);
        window->openFile(photos.at(0));
        return window;
    };
    MainWindow *window = openWindow();
    QVERIFY(window);
    QTRY_VERIFY(window->getIsPixmapLoaded());
    MainWindow *other = openWindow();
    QVERIFY(other);
    QTRY_VERIFY(other->getIsPixmapLoaded());
    auto *otherSaver = other->findChild<BomRotationSaver *>();
    auto *resizer = window->findChild<BomResizer *>();
    auto *toast = window->findChild<BomToast *>();

    const auto run = [&](bool savedFirst, const QString &before, const QString &after,
                         const QSize &copySize) {
        // (the last run's copy gone, so this one takes its name)
        const QString copy = QDir(folder).filePath("IMG_1 (smaller).jpg");
        QFile::remove(copy);
        window->openResizeWindow();
        BomResizeWindow *sheet = window->findChild<BomResizeWindow *>();
        QVERIFY(sheet);
        QTRY_VERIFY(sheet->isReady());
        sheet->setPreset(Preset::Half);
        QCOMPARE(sheet->presetValue(Preset::Half), before);

        other->rotateRight();
        QVERIFY(otherSaver->isBusy(photos.at(0)));
        // Saved by the other window on its own, before the press; or still waiting
        if (savedFirst) {
            otherSaver->settle(photos.at(0));
            QVERIFY(!otherSaver->isBusy(photos.at(0)));
        }

        // The press writes what waits and finds the photo changed: read again, nothing made
        // smaller yet, and the window shows its new size
        sheet->mainButton()->click();
        QVERIFY(!otherSaver->isBusy(photos.at(0)));
        QVERIFY(!sheet->mainButton()->isEnabled());
        QTRY_COMPARE(sheet->presetValue(Preset::Half), after);
        QTRY_VERIFY(sheet->isReady() && sheet->mainButton()->isEnabled());
        QVERIFY(!resizer->isRunning());
        QVERIFY(!toast->isShowing());
        QVERIFY(!messageBoxShows());

        // The next press makes it smaller, as it is now
        sheet->mainButton()->click();
        QTRY_COMPARE(toast->text(), QStringLiteral("Saved a Copy"));
        QTRY_VERIFY(!window->findChild<BomResizeWindow *>());
        QVERIFY(!messageBoxShows());
        QCOMPARE(QImage(copy).size(), copySize);
        toast->dismiss();
    };
    run(false, QStringLiteral("600 × 400"), QStringLiteral("400 × 600"), QSize(400, 600));
    if (QTest::currentTestFailed())
        return;
    run(true, QStringLiteral("400 × 600"), QStringLiteral("600 × 400"), QSize(600, 400));
    if (QTest::currentTestFailed())
        return;
    closeWindow(other);
    closeWindow(window);
}

void ResizeTests::koreanWords()
{
    QTranslator translator;
    if (!loadKorean(translator))
        QSKIP("No Korean catalog in this build");
    QCoreApplication::installTranslator(&translator);
    BomResizer::Result copies;
    copies.copies = 1;
    const QString savedOne = BomResizer::doneText(copies);
    copies.copies = 4;
    const QString savedFour = BomResizer::doneText(copies);
    BomResizer::Result replaced;
    replaced.replaceJob = true;
    replaced.replaced = 1;
    const QString resizedOne = BomResizer::doneText(replaced);
    replaced.replaced = 3;
    const QString resizedThree = BomResizer::doneText(replaced);
    replaced.copies = 2;
    const QString mixed = BomResizer::doneText(replaced);
    replaced.replaced = 0;
    replaced.copies = 1;
    replaced.trashCopies = 1;
    const QString noTrash = BomResizer::doneText(replaced);
    replaced.copies = 2;
    replaced.trashCopies = 2;
    const QString noTrashTwo = BomResizer::doneText(replaced);
    replaced.trashCopies = 0;
    const QString notReplacedTwo = BomResizer::doneText(replaced);
    replaced.copies = 1;
    const QString notReplaced = BomResizer::doneText(replaced);
    const QString unknown =
            translator.translate("BomResizer", "%1: its original's location is unknown");
    const QString unchecked =
            translator.translate("BomResizer", "%1: a file Bom couldn't check is at %2");
    const QString word = PhotoResize::copyWord();

    const QStringList photos = makeFolder("korean", { QSize(2976, 1600), QSize(800, 600) });
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    BomResizeWindow *window = openWindow(resizer, photos.at(0), photos);
    const QString mainText = window->mainButton()->text();
    const QString copyValue = window->copyValue();
    const QString small = window->presetValue(Preset::Long2048);
    window->setReplaceOriginal(true);
    const QString replaceNote = window->findChild<QLabel *>("replaceNote")->text();
    window->setReplaceOriginal(false);
    window->setFolderMode(true);
    QTRY_VERIFY(window->isFolderRead());
    const QString folderMain = window->mainButton()->text();
    const QString note = window->findChild<QLabel *>("sizeNote")->text();
    window->reject();
    const QString action = translator.translate("ActionManager", "Re&size...");
    const QString shortcutName = translator.translate("ShortcutManager", "Resize");
    // Qt's own words in the result message: its details button, open as Resize… shows it, then
    // closed; and those of the number field's and the details' right-click menus
    QString detailsOpen;
    QString detailsClosed;
    {
        QWidget parent;
        QStringList lines;
        for (int i = 1; i <= 6; ++i)
            lines << QStringLiteral("IMG_%1.jpg: why").arg(i);
        QMessageBox *box = BomResizer::showDetails(QStringLiteral("Couldn't"), lines, &parent);
        QAbstractButton *details = nullptr;
        const auto buttons = box->buttons();
        for (QAbstractButton *button : buttons) {
            if (box->buttonRole(button) == QMessageBox::ActionRole)
                details = button;
        }
        QVERIFY(details);
        detailsOpen = details->text();
        details->click();
        detailsClosed = details->text();
        box->close();
    }
    const QString stepUp = QCoreApplication::translate("QAbstractSpinBox", "&Step up");
    const QString copyText = QCoreApplication::translate("QWidgetTextControl", "&Copy");
    const QString selectAll = QCoreApplication::translate("QLineEdit", "Select All");
    QCoreApplication::removeTranslator(&translator);

    // The PoC's words (appendix A)
    QCOMPARE(savedOne, QString::fromUtf8("사본을 저장했어요"));
    QCOMPARE(savedFour, QString::fromUtf8("사본 4장을 저장했어요"));
    QCOMPARE(resizedOne, QString::fromUtf8("크기를 줄였어요"));
    QCOMPARE(resizedThree, QString::fromUtf8("사진 3장의 크기를 줄였어요"));
    QCOMPARE(mixed, QString::fromUtf8("3장은 줄이고 2장은 사본으로 저장했어요"));
    QCOMPARE(noTrash, QString::fromUtf8("휴지통을 쓸 수 없어 사본으로 저장했어요"));
    QCOMPARE(noTrashTwo, QString::fromUtf8("휴지통을 쓸 수 없어 사본 2장으로 저장했어요"));
    QCOMPARE(notReplaced, QString::fromUtf8("원본을 바꾸지 못해 사본으로 저장했어요"));
    QCOMPARE(notReplacedTwo, QString::fromUtf8("원본을 바꾸지 못해 사본 2장으로 저장했어요"));
    QCOMPARE(unknown, QString::fromUtf8("%1: 원본 위치를 알 수 없어요"));
    QCOMPARE(unchecked, QString::fromUtf8("%1: Bom이 확인할 수 없는 파일이 %2에 있어요"));
    QCOMPARE(word, QString::fromUtf8("작게"));
    QCOMPARE(mainText, QString::fromUtf8("사본 저장"));
    QCOMPARE(copyValue, QString::fromUtf8("IMG_1 (작게).jpg"));
    QCOMPARE(small, QString::fromUtf8("2048 × 1101"));
    QCOMPARE(replaceNote,
             QString::fromUtf8("휴지통에 넣을 수 없는 원본은 그대로 두고 사본을 "
                               "저장해요."));
    QCOMPARE(folderMain, QString::fromUtf8("사본 저장"));
    QCOMPARE(note, QString::fromUtf8("1장은 이미 작아서 그대로 둬요"));
    QCOMPARE(qvApp->getActionManager().getAction("resize")->text(), QStringLiteral("Re&size..."));
    QCOMPARE(action, QString::fromUtf8("크기 조절(&S)…"));
    QCOMPARE(shortcutName, QString::fromUtf8("크기 조절"));
    QCOMPARE(detailsOpen, QString::fromUtf8("자세히 숨기기…"));
    QCOMPARE(detailsClosed, QString::fromUtf8("자세히 보기…"));
    QCOMPARE(stepUp, QString::fromUtf8("한 단계 올리기(&S)"));
    QCOMPARE(copyText, QString::fromUtf8("복사하기(&C)"));
    QCOMPARE(selectAll, QString::fromUtf8("모두 선택"));
}

void ResizeTests::renderPreviews()
{
    // Off by default: BOM_RESIZE_RENDER_DIR=<folder> writes the window in each state, in English
    // and Korean, light and dark. BOM_RESIZE_PHOTOS=<folder of copies> uses those photos (read
    // only, from a copy the test makes); else made-up ones. Run with QT_FONT_DPI=72, as the
    // design's points are pixels on macOS.
    const QString outputDir = qEnvironmentVariable("BOM_RESIZE_RENDER_DIR");
    if (outputDir.isEmpty())
        QSKIP("Set BOM_RESIZE_RENDER_DIR to write preview images");
    QVERIFY(QDir().mkpath(outputDir));

    QString folder = qEnvironmentVariable("BOM_RESIZE_PHOTOS");
    QStringList paths;
    if (!folder.isEmpty()) {
        // A copy of them, so that even reading never touches the originals
        const QString copy = dataDir.filePath(QFileInfo(folder).fileName());
        QDir().mkpath(copy);
        const QStringList names = QDir(folder).entryList(
                { "*.jpg", "*.JPG", "*.jpeg", "*.png", "*.heic" }, QDir::Files, QDir::Name);
        for (const QString &name : names) {
            QVERIFY(QFile::copy(QDir(folder).filePath(name), QDir(copy).filePath(name)));
            paths << QDir(copy).filePath(name);
        }
        folder = copy;
    } else {
        paths = makeFolder(QString::fromUtf8("제주 여행"),
                           { QSize(2976, 1600), QSize(4032, 3024), QSize(1600, 1200),
                             QSize(3024, 4032), QSize(1080, 720), QSize(2048, 1365) });
        folder = QFileInfo(paths.value(0)).absolutePath();
    }
    QVERIFY(!paths.isEmpty());
    QString photo = paths.first();
    QString small;
    QString png;
    const QStringList allPaths = paths;
    for (const QString &path : allPaths) {
        if (path.endsWith(QStringLiteral("IMG_4203.jpg")))
            photo = path;
        if (path.endsWith(QStringLiteral(".png")))
            png = path;
        const QSize size = PhotoResize::readPhoto(path).size;
        if (small.isEmpty() && qMax(size.width(), size.height()) < 2048
            && qMax(size.width(), size.height()) > 1080)
            small = path;
    }
    if (png.isEmpty()) {
        png = QDir(folder).filePath("Screenshot.png");
        QVERIFY(scene(QSize(2880, 1800)).save(png));
    }
    const QString bmp = makeFolder("renderbmp", { QSize(2400, 1600) }, "bmp").value(0);

    BomResizer resizer;
    const auto save = [&](QWidget *window, const QString &name) {
        QCoreApplication::processEvents();
        QImage image(window->size() * 2, QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(2);
        image.fill(Qt::transparent);
        window->render(&image);
        QVERIFY(image.save(QDir(outputDir).filePath(name + QStringLiteral(".png"))));
    };
    const auto open = [&](const QString &path, const QStringList &folderPaths) {
        BomResizeWindow *window = openWindow(resizer, path, folderPaths);
        window->setMetadataKept(true);
        return window;
    };
    for (const QString &language : { QStringLiteral("ko"), QStringLiteral("en") }) {
        QTranslator translator;
        if (language == QLatin1String("ko")) {
            if (!loadKorean(translator))
                continue;
            QCoreApplication::installTranslator(&translator);
        }
        for (const int appearance : { 1, 2 }) {
            setOption("appearance", appearance);
            const QString stem = QStringLiteral("resize-%1-%2-")
                                         .arg(language, appearance == 1 ? "light" : "dark");
            BomResizeWindow *window = open(photo, paths);
            QTRY_VERIFY(!window->bytesAfterText().contains(QStringLiteral("…")));
            save(window, stem + "photo");
            window->setFolderMode(true);
            QTRY_VERIFY(window->isFolderRead());
            save(window, stem + "folder");
            window->reject();
            if (appearance == 1) {
                window = open(photo, paths);
                window->setCustom(1600, PhotoResize::Unit::Pixels);
                window->setReplaceOriginal(true);
                QTRY_VERIFY(!window->bytesAfterText().contains(QStringLiteral("…")));
                save(window, stem + "custom-replace");
                window->setMetadataKept(false);
                save(window, stem + "metadata-note");
                window->reject();
                if (!small.isEmpty()) {
                    window = open(small, paths);
                    QTRY_VERIFY(!window->bytesAfterText().contains(QStringLiteral("…")));
                    save(window, stem + "small");
                    window->reject();
                }
                window = open(png, paths);
                window->setToJpeg(true);
                QTRY_VERIFY(!window->bytesAfterText().contains(QStringLiteral("…")));
                save(window, stem + "png-jpeg");
                window->reject();
                window = open(bmp, {});
                QTRY_VERIFY(!window->bytesAfterText().contains(QStringLiteral("…")));
                save(window, stem + "bmp");
                window->reject();
            }
        }
        if (language == QLatin1String("ko"))
            QCoreApplication::removeTranslator(&translator);
    }
    setOption("appearance", QVariant());
}

void ResizeTests::quitStopsEveryResizersWork()
{
    // A window closed (its resizer gone) while its job's photo waits on the Trash, then the app
    // quits: that photo still finishes its steps while quitting waits, and nothing else starts
    const QStringList photos = makeFolder("quitall", { QSize(1200, 800), QSize(1100, 800) });
    QVERIFY(photos.size() == 2);
    const QString folder = QFileInfo(photos.at(0)).absolutePath();
    const QByteArray original = digest(photos.at(0));
    const QByteArray second = digest(photos.at(1));
    QSemaphore gate;
    trash.gate = &gate;
    Settings settings;
    settings.preset = Preset::Half;
    settings.replaceOriginal = true;
    auto *closed = new BomResizer;
    closed->setEncoder(&PhotoResize::encodeWithQt);
    useTrash(*closed);
    closed->start(jobFor(*closed, photos, settings));
    QTRY_COMPARE(trash.waiting.load(), 1);
    delete closed;

    std::thread later([&gate]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        gate.release(2);
    });
    QElapsedTimer clock;
    clock.start();
    BomResizer::stopAllForQuit();
    const qint64 waited = clock.elapsed();
    later.join();
    QVERIFY(waited >= 100);
    QVERIFY(waited < 4000);
    QCOMPARE(trash.askedNames(), QStringList("IMG_1.jpg"));
    QCOMPARE(digest(trash.lastMoved()), original);
    QCOMPARE(QImage(photos.at(0)).size(), QSize(600, 400));
    QCOMPARE(digest(photos.at(1)), second);
    QCOMPARE(filesIn(folder), QStringList({ "IMG_1.jpg", "IMG_2.jpg" }));

    // A job started after that writes nothing
    trash.gate = nullptr;
    BomResizer resizer;
    resizer.setEncoder(&PhotoResize::encodeWithQt);
    const BomResizer::Result result = runJob(resizer, jobFor(resizer, { photos.at(1) }, settings));
    QVERIFY(result.stopped);
    QCOMPARE(result.done(), 0);
    QCOMPARE(filesIn(folder), QStringList({ "IMG_1.jpg", "IMG_2.jpg" }));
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
    ResizeTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "tst_resizetests.moc"
