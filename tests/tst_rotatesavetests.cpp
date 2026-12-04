#include <QtTest>

#include "bomcontrolbar.h"
#include "bomeditcontrols.h"
#include "bomrenamewindow.h"
#include "bomrotationsaver.h"
#include "bomtoast.h"
#include "mainwindow.h"
#include "photorotation.h"
#include "qvapplication.h"
#include "qvgraphicsview.h"

#include <QAbstractButton>
#include <QDir>
#include <QImageReader>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMutex>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSettings>
#include <QTemporaryDir>
#include <QTranslator>

#include <memory>
#include <thread>

#ifdef BOM_TEST_IMAGEIO
#  include "qvcocoafunctions.h"

#  include <fcntl.h>
#  include <sys/stat.h>
#  include <unistd.h>

#  include <CoreFoundation/CoreFoundation.h>
#  include <CoreGraphics/CoreGraphics.h>
#  include <ImageIO/ImageIO.h>
#endif

using Button = BomControlBar::Button;
using SaveResult = PhotoRotation::SaveResult;
using Status = SaveResult::Status;

namespace {

// What a photo shows in its top left corner: the test's photos are four coloured quarters, red
// and green above blue and white, so each quarter turn brings another colour there
QString cornerOf(const QImage &image)
{
    if (image.isNull())
        return QStringLiteral("none");
    const QRgb pixel = image.pixel(2, 2);
    const bool red = qRed(pixel) > 180, green = qGreen(pixel) > 180, blue = qBlue(pixel) > 180;
    if (red && green && blue)
        return QStringLiteral("white");
    if (red && !green && !blue)
        return QStringLiteral("red");
    if (green && !red && !blue)
        return QStringLiteral("green");
    if (blue && !red && !green)
        return QStringLiteral("blue");
    return QStringLiteral("?");
}

// The photo in the file, as Bom's reader shows it
QString fileCorner(const QString &path)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    return cornerOf(reader.read());
}

QImage quarters(const QSize &size = QSize(64, 48))
{
    QImage image(size, QImage::Format_RGB32);
    QPainter painter(&image);
    const int w = size.width() / 2, h = size.height() / 2;
    painter.fillRect(0, 0, w, h, Qt::red);
    painter.fillRect(w, 0, w, h, Qt::green);
    painter.fillRect(0, h, w, h, Qt::blue);
    painter.fillRect(w, h, w, h, Qt::white);
    return image;
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// A stand-in for writing a photo's orientation: it turns the file's pixels instead (so Bom shows
// the file turned as it would after a real write), and remembers the orientation it gave each file
// (1 to begin with). It answers as told, and can be held until released, to stand for a write that
// takes a while. Every request is recorded. It runs on the saver's thread.
struct FakeWriter
{
    struct Call
    {
        QString path;
        QVImageCore::FileVersion expected;
        // The change time the write must find too, or -1 when it doesn't ask
        qint64 expectedChangeTime = -1;
        int quarterTurns = 0;
        int orientation = 0;
        bool onGuiThread = false;
    };

    QMutex mutex;
    QList<Call> calls;
    QHash<QString, int> orientations;
    Status answer = Status::Saved;
    // Answers for the next writes, one each, before answer
    QList<Status> nextAnswers;
    // Writes wait at it while it is set (HeldWrites). Shared: a write waiting keeps it, whatever
    // the test does meanwhile.
    std::shared_ptr<QSemaphore> gate;
    QAtomicInt held;

    SaveResult write(const QString &path, const PhotoRotation::FileIdentity &expected, int turns,
                     int orientation)
    {
        std::shared_ptr<QSemaphore> holdingGate;
        {
            QMutexLocker locker(&mutex);
            calls.append({ path, expected.version, expected.changeTime, turns, orientation,
                           QThread::currentThread() == qApp->thread() });
            holdingGate = gate;
        }
        if (holdingGate) {
            held.ref();
            holdingGate->acquire();
            held.deref();
        }

        QMutexLocker locker(&mutex);
        SaveResult result;
        const int before = orientations.value(path, 1);
        result.previousOrientation = before;
        const Status told = nextAnswers.isEmpty() ? answer : nextAnswers.takeFirst();
        if (told != Status::Saved) {
            result.status = told;
            return result;
        }
        if (!expected.matches(PhotoRotation::identityOf(path))) {
            result.status = Status::Changed;
            return result;
        }
        const int after = PhotoRotation::isOrientation(orientation)
                ? orientation
                : PhotoRotation::turned(before, turns);
        const int quarterTurns = PhotoRotation::turnsBetween(before, after);
        if (quarterTurns > 0) {
            QImage image(path);
            image = image.transformed(QTransform().rotate(quarterTurns * 90));
            if (image.isNull() || !image.save(path, "PNG")) {
                result.status = Status::Failed;
                return result;
            }
        }
        orientations.insert(path, after);
        result.status = Status::Saved;
        result.orientation = after;
        const PhotoRotation::FileIdentity now = PhotoRotation::identityOf(path);
        result.version = now.version;
        result.changeTime = now.changeTime;
        return result;
    }

    int callCount()
    {
        QMutexLocker locker(&mutex);
        return calls.size();
    }

    Call call(int index)
    {
        QMutexLocker locker(&mutex);
        return calls.value(index);
    }

    void reset()
    {
        QMutexLocker locker(&mutex);
        calls.clear();
        orientations.clear();
        answer = Status::Saved;
        nextAnswers.clear();
        gate.reset();
    }
};

// The stand-in's writes held, each until let go, for as long as this lives; on every way out of a
// test (a failed check too) they all go, so nothing waits for them for ever. It touches nothing
// but the stand-in, which outlives every window.
struct HeldWrites
{
    explicit HeldWrites(FakeWriter &writer) : fake(writer)
    {
        QMutexLocker locker(&fake.mutex);
        fake.gate = gate;
    }
    ~HeldWrites()
    {
        stopHolding();
        gate->release(64);
    }
    HeldWrites(const HeldWrites &) = delete;
    HeldWrites &operator=(const HeldWrites &) = delete;

    // The write held (or the next to come) goes on
    void releaseOne() { gate->release(); }
    // Writes from now on aren't held; one held already still waits for releaseOne
    void stopHolding()
    {
        QMutexLocker locker(&fake.mutex);
        fake.gate.reset();
    }

    FakeWriter &fake;
    const std::shared_ptr<QSemaphore> gate = std::make_shared<QSemaphore>();
};

// The Trash as DeleteTests makes it: a folder of the test's own that files move into
struct FakeTrash
{
    QString folder;
    QStringList moved;
    int count = 0;

    QVCocoaFunctions::TrashResult operator()(const QString &path)
    {
        QVCocoaFunctions::TrashResult result;
        const QString target = QDir(folder).filePath(
                QStringLiteral("%1-%2").arg(++count).arg(QFileInfo(path).fileName()));
        result.success = QFile::rename(path, target);
        if (result.success) {
            result.pathInTrash = target;
            moved.append(target);
        }
        return result;
    }
};

#ifdef BOM_TEST_IMAGEIO
// A JPEG of the four quarters written by ImageIO, upright (orientation 1)
bool writeImageIOJpeg(const QString &path)
{
    const QImage image = quarters().convertToFormat(QImage::Format_RGBX8888);
    CGColorSpaceRef colorSpace = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGDataProviderRef provider = CGDataProviderCreateWithData(nullptr, image.constBits(),
                                                              size_t(image.sizeInBytes()), nullptr);
    CGImageRef cgImage =
            CGImageCreate(size_t(image.width()), size_t(image.height()), 8, 32,
                          size_t(image.bytesPerLine()), colorSpace, kCGImageAlphaNoneSkipLast,
                          provider, nullptr, false, kCGRenderingIntentDefault);
    CGDataProviderRelease(provider);
    CGColorSpaceRelease(colorSpace);
    CFURLRef url = QUrl::fromLocalFile(path).toCFURL();
    CGImageDestinationRef destination =
            CGImageDestinationCreateWithURL(url, CFSTR("public.jpeg"), 1, nullptr);
    CFRelease(url);
    if (!destination) {
        CGImageRelease(cgImage);
        return false;
    }
    int orientation = 1;
    CFNumberRef number = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &orientation);
    const void *keys[] = { kCGImagePropertyOrientation };
    const void *values[] = { number };
    CFDictionaryRef properties =
            CFDictionaryCreate(kCFAllocatorDefault, keys, values, 1, &kCFTypeDictionaryKeyCallBacks,
                               &kCFTypeDictionaryValueCallBacks);
    CFRelease(number);
    CGImageDestinationAddImage(destination, cgImage, properties);
    const bool written = CGImageDestinationFinalize(destination);
    CFRelease(properties);
    CFRelease(destination);
    CGImageRelease(cgImage);
    return written;
}

// The orientation ImageIO reads in the file
int imageIOOrientation(const QString &path)
{
    CFURLRef url = QUrl::fromLocalFile(path).toCFURL();
    CGImageSourceRef source = CGImageSourceCreateWithURL(url, nullptr);
    CFRelease(url);
    if (!source)
        return 0;
    int orientation = 1;
    if (CFDictionaryRef properties = CGImageSourceCopyPropertiesAtIndex(source, 0, nullptr)) {
        if (auto value = static_cast<CFNumberRef>(
                    CFDictionaryGetValue(properties, kCGImagePropertyOrientation)))
            CFNumberGetValue(value, kCFNumberIntType, &orientation);
        CFRelease(properties);
    }
    CFRelease(source);
    return orientation;
}

// Its modification time set a while back, as a photo's
void ageFile(const QString &path)
{
    const struct timespec times[2] = { { 1600000000, 0 }, { 1500000000, 987654321 } };
    ::utimensat(AT_FDCWD, QFile::encodeName(path).constData(), times, 0);
}

qint64 modifiedNanoseconds(const QString &path)
{
    struct stat st;
    if (::stat(QFile::encodeName(path).constData(), &st) != 0)
        return -1;
    return qint64(st.st_mtimespec.tv_sec) * 1000000000 + st.st_mtimespec.tv_nsec;
}
#endif

} // namespace

// Rotating (spec §6.2, §6.13): a turn belongs to the photo it was given to; on macOS it is saved
// into the file without touching its pixels, then "Rotated · Undo"; a file that can't keep it
// turns on screen only and says so; elsewhere photos turn on screen only, silently. Against a
// stand-in writer in a folder of the test's own (and ImageIO itself where it is built), never the
// real Trash, never a real photo.
class RotateSaveTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();
    void cleanupTestCase();

    void orientationsAddUp();
    void turnIsThePhotos();
    void withoutAWriterNothingIsSaidOrWritten();
    void savedTurnOffersUndo();
    void quickTurnsAreOneWrite();
    void turnsWhileTheNoteIsUpGoTogether();
    void aTurnAfterTheNoteStartsAgain();
    void leavingAPhotoWritesItsTurnsAtOnce();
    void comingBackWaitsForTheWrite();
    void fileThatCantKeepATurnSaysSo();
    void everyWayToRotateSaves();
    void undoAfterRotateThenDelete();
    void koreanWords();
    void undoLeavesAChangedPhoto();
    void turnsThatCancelOutKeepTheUndo();
    void aPhotoChangedAndReadAgainStartsItsOwnUndo();
    void turnsJoiningAWaitingUndoKeepItsCheck();
    void aRefusedUndoWithTurnsEndsItsGroup();
    void aRefusedTurnEndsItsGroup();
    void aTurnWhileThePhotoIsReadAgainShowsAsSaved();
    void turnsKeptOnScreenStayWhereTheNoteSaysSo();
    void renamingWritesTurnsFirst();
    void aRefusedRenameKeepsTheTurnsUndo();
    void turnsInAnotherWindowAreWrittenFirst();
    void filesBomDidntMakeStay();
    void renderPreviews();

private:
    static void setOption(const QString &key, const QVariant &value);
    static void closeWindow(MainWindow *window);
    // A shown window with the bar's waits out of the way and no fades
    static MainWindow *showWindow(const QSize &size = QSize(780, 560));
    // The window's saver writing through the stand-in, its turns this long after the last
    BomRotationSaver *useFake(MainWindow *window, int coalesceMsec = 50);
    static bool waitForPhoto(MainWindow *window, const QString &path);
    static bool openPhoto(MainWindow *window, const QString &path);
    static QString shownPath(MainWindow *window);
    // The photo on screen, by its top left corner, and its size
    static QString shownCorner(MainWindow *window);
    static QSize shownSize(MainWindow *window);
    static bool noteIs(MainWindow *window, const QString &text);
    static bool loadKorean(QTranslator &translator);

    // count photos of four quarters in a folder of their own, photo-1.png on
    QStringList makeFolder(const QString &name, int count);

    QTemporaryDir dataDir;
    FakeWriter fake;
    FakeTrash trash;
};

void RotateSaveTests::setOption(const QString &key, const QVariant &value)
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

void RotateSaveTests::closeWindow(MainWindow *window)
{
    auto &actionManager = qvApp->getActionManager();
    const auto menus = window->findChildren<QMenu *>();
    for (const QMenu *menu : menus)
        actionManager.untrackClonedActions(menu);
    actionManager.untrackClonedActions(window->menuBar());
    qvApp->deleteFromLastActiveWindows(window);
    delete window;
}

MainWindow *RotateSaveTests::showWindow(const QSize &size)
{
    auto *window = new MainWindow;
    window->resize(size);
    window->show();
    if (!QTest::qWaitForWindowExposed(window))
        return nullptr;
    window->findChild<BomControlBar *>()->setTimings(10000, 10000, 0);
    window->findChild<BomToast *>()->setFadeDuration(0);
    return window;
}

BomRotationSaver *RotateSaveTests::useFake(MainWindow *window, int coalesceMsec)
{
    auto *saver = window->findChild<BomRotationSaver *>();
    if (!saver)
        return nullptr;
    saver->setWriter(
            [this](const QString &path, const PhotoRotation::FileIdentity &expected, int turns,
                   int orientation) { return fake.write(path, expected, turns, orientation); });
    saver->setCoalesceMsec(coalesceMsec);
    return saver;
}

QString RotateSaveTests::shownPath(MainWindow *window)
{
    return window->getCurrentFileDetails().fileInfo.absoluteFilePath();
}

bool RotateSaveTests::waitForPhoto(MainWindow *window, const QString &path)
{
    return QTest::qWaitFor(
            [&]() {
                return window->getIsPixmapLoaded()
                        && !window->findChild<QVGraphicsView *>()->isLoading()
                        && shownPath(window) == QFileInfo(path).absoluteFilePath();
            },
            5000);
}

bool RotateSaveTests::openPhoto(MainWindow *window, const QString &path)
{
    window->openFile(path);
    return waitForPhoto(window, path);
}

QString RotateSaveTests::shownCorner(MainWindow *window)
{
    return cornerOf(window->findChild<QVGraphicsView *>()->getLoadedPixmap().toImage());
}

QSize RotateSaveTests::shownSize(MainWindow *window)
{
    return window->findChild<QVGraphicsView *>()->getLoadedPixmap().size();
}

bool RotateSaveTests::noteIs(MainWindow *window, const QString &text)
{
    auto *toast = window->findChild<BomToast *>();
    return toast->isShowing() && toast->text() == text;
}

bool RotateSaveTests::loadKorean(QTranslator &translator)
{
    QString catalog = qEnvironmentVariable("BOM_RENDER_QM");
#ifdef KO_CATALOG_QM
    if (catalog.isEmpty())
        catalog = QStringLiteral(KO_CATALOG_QM);
#endif
    return !catalog.isEmpty() && translator.load(catalog);
}

QStringList RotateSaveTests::makeFolder(const QString &name, int count)
{
    const QString folder = dataDir.filePath(name);
    QDir().mkpath(folder);
    QStringList paths;
    for (int i = 0; i < count; ++i) {
        const QString path = QDir(folder).filePath(QStringLiteral("photo-%1.png").arg(i + 1));
        if (!quarters().save(path))
            return {};
        paths.append(QFileInfo(path).absoluteFilePath());
    }
    return paths;
}

void RotateSaveTests::initTestCase()
{
    // main() points QSettings at a temporary INI file before the application reads any settings
    QCOMPARE(QSettings::defaultFormat(), QSettings::IniFormat);
    QSettings settings;
    QVERIFY(!settings.fileName().contains("Library/Preferences"));
    QVERIFY(dataDir.isValid());

    trash.folder = dataDir.filePath("Trash");
    QVERIFY(QDir().mkpath(trash.folder));
    MainWindow::setTrashForTests([this](const QString &path) { return trash(path); });
}

void RotateSaveTests::init()
{
    {
        QSettings settings;
        settings.remove("options");
    }
    // There is no display to ask for a color space
    setOption("colorspaceconversion", 2);
    fake.reset();
    trash.moved.clear();
    // Windows of a test build write with nothing unless the test gives them a writer
    BomRotationSaver::setWriterForTests({});
}

void RotateSaveTests::cleanup()
{
    QList<QPointer<QWidget>> left;
    const auto widgets = QApplication::topLevelWidgets();
    for (QWidget *widget : widgets)
        left.append(widget);
    for (const QPointer<QWidget> &widget : left) {
        if (auto *window = qobject_cast<MainWindow *>(widget.data()))
            closeWindow(window);
    }
}

void RotateSaveTests::cleanupTestCase()
{
    MainWindow::setTrashForTests(nullptr);
    BomRotationSaver::setWriterForTests({});
}

void RotateSaveTests::orientationsAddUp()
{
    using namespace PhotoRotation;
    // Upright 1, a quarter right 6, a half 3, three quarters 8; mirrored 2, 7, 4, 5
    QCOMPARE(turned(1, 1), 6);
    QCOMPARE(turned(6, 1), 3);
    QCOMPARE(turned(3, 1), 8);
    QCOMPARE(turned(8, 1), 1);
    QCOMPARE(turned(1, -1), 8);
    QCOMPARE(turned(6, 2), 8);
    QCOMPARE(turned(6, -5), 1);
    // A mirrored photo stays mirrored
    QCOMPARE(turned(2, 1), 7);
    QCOMPARE(turned(7, 1), 4);
    QCOMPARE(turned(4, 1), 5);
    QCOMPARE(turned(5, 1), 2);
    // None at all reads as upright
    QCOMPARE(turned(0, 1), 6);

    QCOMPARE(turnsBetween(1, 6), 1);
    QCOMPARE(turnsBetween(6, 1), 3);
    QCOMPARE(turnsBetween(2, 5), 3);
    QCOMPARE(turnsBetween(1, 2), -1);
    QCOMPARE(turnsBetween(3, 3), 0);

    // As Qt's reader shows them
    QCOMPARE(transformation(1), QImageIOHandler::TransformationNone);
    QCOMPARE(transformation(6), QImageIOHandler::TransformationRotate90);
    QCOMPARE(transformation(8), QImageIOHandler::TransformationRotate270);
    QCOMPARE(transformation(7), QImageIOHandler::TransformationMirrorAndRotate90);
    QCOMPARE(transformation(5), QImageIOHandler::TransformationFlipAndRotate90);

    // Each turn of each orientation matches turning the picture it shows
    const QImage upright = quarters();
    for (int orientation = 1; orientation <= 8; ++orientation) {
        for (int turns = -1; turns <= 2; ++turns) {
            // As the orientation shows it: mirrored first, then turned
            const auto show = [&upright](int shownAs) {
                const QImage mirrored = isMirrored(shownAs)
                        ? upright.transformed(QTransform::fromScale(-1, 1))
                        : upright;
                return mirrored.transformed(QTransform().rotate(quarterTurns(shownAs) * 90));
            };
            const QImage expected = show(orientation).transformed(QTransform().rotate(turns * 90));
            QVERIFY2(show(turned(orientation, turns)) == expected,
                     qPrintable(QStringLiteral("%1 %2").arg(orientation).arg(turns)));
        }
    }
}

void RotateSaveTests::turnIsThePhotos()
{
    // No writer: a turn shows on screen only, for the photo it was given to (spec §6.2)
    const QStringList photos = makeFolder("perphoto", 3);
    MainWindow *window = showWindow();
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.at(0)));
    QCOMPARE(shownCorner(window), QStringLiteral("red"));
    // Its neighbours are read ahead meanwhile
    QTest::qWait(300);

    window->rotateRight();
    QCOMPARE(shownCorner(window), QStringLiteral("blue"));
    QCOMPARE(shownSize(window), QSize(48, 64));

    // The next photo (read ahead) shows as it is, and so does this one when it comes back
    window->nextFile();
    QVERIFY(waitForPhoto(window, photos.at(1)));
    QCOMPARE(shownCorner(window), QStringLiteral("red"));
    QCOMPARE(shownSize(window), QSize(64, 48));
    window->previousFile();
    QVERIFY(waitForPhoto(window, photos.at(0)));
    QCOMPARE(shownCorner(window), QStringLiteral("red"));

    // Read again (Reload File), too
    window->rotateLeft();
    QCOMPARE(shownCorner(window), QStringLiteral("green"));
    window->reloadFile();
    QTRY_COMPARE(shownCorner(window), QStringLiteral("red"));

    closeWindow(window);
}

void RotateSaveTests::withoutAWriterNothingIsSaidOrWritten()
{
    // As on Windows and Linux: the photo turns on screen, nothing goes to its file, no note
    const QStringList photos = makeFolder("nowriter", 2);
    const QByteArray original = readFile(photos.at(0));
    MainWindow *window = showWindow();
    QVERIFY(window);
    auto *saver = window->findChild<BomRotationSaver *>();
    QVERIFY(saver);
    QVERIFY(!saver->canSave());
    saver->setCoalesceMsec(10);
    QVERIFY(openPhoto(window, photos.at(0)));

    window->rotateRight();
    window->rotateRight();
    QCOMPARE(shownCorner(window), QStringLiteral("white"));
    QTest::qWait(300);
    QVERIFY(!window->findChild<BomToast *>()->isShowing());
    QVERIFY(!saver->isBusy(photos.at(0)));
    QCOMPARE(readFile(photos.at(0)), original);

    closeWindow(window);
}

void RotateSaveTests::savedTurnOffersUndo()
{
    const QStringList photos = makeFolder("saved", 3);
    MainWindow *window = showWindow();
    QVERIFY(window);
    QVERIFY(useFake(window));
    auto *toast = window->findChild<BomToast *>();
    QVERIFY(openPhoto(window, photos.at(1)));
    const QVImageCore::FileVersion shown = QVImageCore::getFileVersion(photos.at(1));

    window->rotateRight();
    QCOMPARE(shownCorner(window), QStringLiteral("blue"));

    // Saved off the GUI thread, for the version shown; then the note, as after deleting
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    QCOMPARE(toast->actionText(), MainWindow::undoText());
    QCOMPARE(fake.callCount(), 1);
    const FakeWriter::Call call = fake.call(0);
    QCOMPARE(call.path, photos.at(1));
    QCOMPARE(call.expected, shown);
    QCOMPARE(call.quarterTurns, 1);
    QCOMPARE(call.orientation, 0);
    QVERIFY(!call.onGuiThread);
    // The file turned, and the photo stays as it was on screen: not turned twice
    QCOMPARE(fileCorner(photos.at(1)), QStringLiteral("blue"));
    QCOMPARE(shownCorner(window), QStringLiteral("blue"));
    QCOMPARE(shownSize(window), QSize(48, 64));

    // Undo: the photo turns back at once, then its file gets its orientation back
    toast->actionButton()->click();
    QCOMPARE(shownCorner(window), QStringLiteral("red"));
    QTRY_COMPARE(fake.callCount(), 2);
    QCOMPARE(fake.call(1).quarterTurns, 0);
    QCOMPARE(fake.call(1).orientation, 1);
    QTRY_COMPARE(fileCorner(photos.at(1)), QStringLiteral("red"));
    QCOMPARE(shownCorner(window), QStringLiteral("red"));
    QTest::qWait(100);
    QVERIFY(!toast->isShowing());

    // Saved again, then away and back: the file shows turned, once
    window->rotateLeft();
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    window->nextFile();
    QVERIFY(waitForPhoto(window, photos.at(2)));
    window->previousFile();
    QVERIFY(waitForPhoto(window, photos.at(1)));
    QCOMPARE(fileCorner(photos.at(1)), QStringLiteral("green"));
    QCOMPARE(shownCorner(window), QStringLiteral("green"));
    QCOMPARE(fake.callCount(), 3);

    closeWindow(window);
}

void RotateSaveTests::quickTurnsAreOneWrite()
{
    const QStringList photos = makeFolder("quick", 2);
    MainWindow *window = showWindow();
    QVERIFY(window);
    QVERIFY(useFake(window, 300));
    auto *toast = window->findChild<BomToast *>();
    QVERIFY(openPhoto(window, photos.at(0)));

    // Three quick turns: one write of all three, one note, one Undo back to the start
    window->rotateRight();
    window->rotateRight();
    window->rotateRight();
    QCOMPARE(shownCorner(window), QStringLiteral("green"));
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    QCOMPARE(fake.callCount(), 1);
    QCOMPARE(fake.call(0).quarterTurns, 3);
    QCOMPARE(fileCorner(photos.at(0)), QStringLiteral("green"));
    toast->actionButton()->click();
    QCOMPARE(shownCorner(window), QStringLiteral("red"));
    QTRY_COMPARE(fake.callCount(), 2);
    QCOMPARE(fake.call(1).orientation, 1);
    QTRY_COMPARE(fileCorner(photos.at(0)), QStringLiteral("red"));

    // Four quick turns end where they began: nothing to write, nothing to say
    const QByteArray before = readFile(photos.at(0));
    for (int i = 0; i < 4; ++i)
        window->rotateRight();
    QCOMPARE(shownCorner(window), QStringLiteral("red"));
    QTest::qWait(700);
    QCOMPARE(fake.callCount(), 2);
    QVERIFY(!toast->isShowing());
    QCOMPARE(readFile(photos.at(0)), before);

    closeWindow(window);
}

void RotateSaveTests::turnsWhileTheNoteIsUpGoTogether()
{
    const QStringList photos = makeFolder("together", 2);
    MainWindow *window = showWindow();
    QVERIFY(window);
    QVERIFY(useFake(window));
    auto *toast = window->findChild<BomToast *>();
    QVERIFY(openPhoto(window, photos.at(0)));

    window->rotateRight();
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    QCOMPARE(fake.callCount(), 1);
    // Turned again while the note is up: written too, and one Undo takes both back
    window->rotateRight();
    QTRY_COMPARE(fake.callCount(), 2);
    QCOMPARE(fake.call(1).quarterTurns, 1);
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    QCOMPARE(shownCorner(window), QStringLiteral("white"));
    QCOMPARE(fileCorner(photos.at(0)), QStringLiteral("white"));

    toast->actionButton()->click();
    QCOMPARE(shownCorner(window), QStringLiteral("red"));
    QTRY_COMPARE(fake.callCount(), 3);
    QCOMPARE(fake.call(2).orientation, 1);
    QTRY_COMPARE(fileCorner(photos.at(0)), QStringLiteral("red"));

    closeWindow(window);
}

void RotateSaveTests::aTurnAfterTheNoteStartsAgain()
{
    const QStringList photos = makeFolder("again", 2);
    MainWindow *window = showWindow();
    QVERIFY(window);
    QVERIFY(useFake(window));
    auto *toast = window->findChild<BomToast *>();
    QVERIFY(openPhoto(window, photos.at(0)));

    window->rotateRight();
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    toast->dismiss();
    QTRY_VERIFY(!toast->isShowing());
    // Its note gone, the first turn stays; Undo of the next takes back only that one
    window->rotateRight();
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    QCOMPARE(fake.callCount(), 2);
    toast->actionButton()->click();
    QCOMPARE(shownCorner(window), QStringLiteral("blue"));
    QTRY_COMPARE(fake.callCount(), 3);
    QCOMPARE(fake.call(2).orientation, 6);
    QTRY_COMPARE(fileCorner(photos.at(0)), QStringLiteral("blue"));

    closeWindow(window);
}

void RotateSaveTests::leavingAPhotoWritesItsTurnsAtOnce()
{
    const QStringList photos = makeFolder("leaving", 3);
    MainWindow *window = showWindow();
    QVERIFY(window);
    // A long pause: only leaving can make this write now
    QVERIFY(useFake(window, 60000));
    auto *toast = window->findChild<BomToast *>();
    QVERIFY(openPhoto(window, photos.at(0)));

    window->rotateRight();
    window->nextFile();
    QVERIFY(waitForPhoto(window, photos.at(1)));
    QTRY_COMPARE_WITH_TIMEOUT(fake.callCount(), 1, 3000);
    QCOMPARE(fake.call(0).path, photos.at(0));
    QCOMPARE(fake.call(0).quarterTurns, 1);
    // Its note comes over the next photo; its Undo puts that file back, the next photo stays
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    QCOMPARE(fileCorner(photos.at(0)), QStringLiteral("blue"));
    toast->actionButton()->click();
    QCOMPARE(shownCorner(window), QStringLiteral("red"));
    QTRY_COMPARE(fake.callCount(), 2);
    QCOMPARE(fake.call(1).path, photos.at(0));
    QCOMPARE(fake.call(1).orientation, 1);
    QTRY_COMPARE(fileCorner(photos.at(0)), QStringLiteral("red"));
    QCOMPARE(fileCorner(photos.at(1)), QStringLiteral("red"));
    window->previousFile();
    QVERIFY(waitForPhoto(window, photos.at(0)));
    QCOMPARE(shownCorner(window), QStringLiteral("red"));

    // Turned and left again; back, the file as saved, turned once
    window->rotateRight();
    window->nextFile();
    QVERIFY(waitForPhoto(window, photos.at(1)));
    QTRY_COMPARE_WITH_TIMEOUT(fake.callCount(), 3, 3000);
    QTRY_COMPARE(fileCorner(photos.at(0)), QStringLiteral("blue"));
    window->previousFile();
    QVERIFY(waitForPhoto(window, photos.at(0)));
    QCOMPARE(shownCorner(window), QStringLiteral("blue"));
    QCOMPARE(shownSize(window), QSize(48, 64));

    closeWindow(window);
}

void RotateSaveTests::comingBackWaitsForTheWrite()
{
    const QStringList photos = makeFolder("comeback", 3);
    MainWindow *window = showWindow();
    QVERIFY(window);
    QVERIFY(useFake(window, 10));
    QVERIFY(openPhoto(window, photos.at(0)));

    // A write that takes a while (a cloud folder, say)
    HeldWrites holding(fake);
    window->rotateRight();
    QTRY_COMPARE(fake.held.loadAcquire(), 1);

    // Another photo doesn't wait for it
    window->nextFile();
    QVERIFY(waitForPhoto(window, photos.at(1)));
    QCOMPARE(fake.held.loadAcquire(), 1);

    // Coming back to the photo being written waits for the write, then reads it as written
    std::thread release([gate = holding.gate]() {
        QThread::msleep(300);
        gate->release();
    });
    window->previousFile();
    const bool shown = waitForPhoto(window, photos.at(0));
    release.join();
    holding.stopHolding();
    QVERIFY(shown);
    QCOMPARE(fake.callCount(), 1);
    QCOMPARE(shownCorner(window), QStringLiteral("blue"));
    QCOMPARE(shownSize(window), QSize(48, 64));

    closeWindow(window);
}

void RotateSaveTests::fileThatCantKeepATurnSaysSo()
{
    const QStringList photos = makeFolder("cantkeep", 2);
    const QByteArray original = readFile(photos.at(0));
    MainWindow *window = showWindow();
    QVERIFY(window);
    QVERIFY(useFake(window));
    auto *toast = window->findChild<BomToast *>();
    QVERIFY(openPhoto(window, photos.at(0)));

    // Read-only, a kind of file that can't keep it, a failed write, and a file another program
    // changed meanwhile; then a turn more, the photo still turned on screen
    const QList<Status> answers = { Status::ReadOnly, Status::Unsupported, Status::Failed,
                                    Status::Changed, Status::ReadOnly };
    const QStringList corners = { "blue", "white", "green", "red", "blue" };
    for (int i = 0; i < answers.size(); ++i) {
        {
            QMutexLocker locker(&fake.mutex);
            fake.answer = answers.at(i);
        }
        toast->dismiss();
        QTRY_VERIFY(!toast->isShowing());
        const int calls = fake.callCount();
        window->rotateRight();
        // On screen only, and it says so; nothing to undo
        QTRY_VERIFY(noteIs(window, MainWindow::notSavedRotatedText()));
        QVERIFY(toast->actionText().isEmpty());
        QCOMPARE(fake.callCount(), calls + 1);
        QCOMPARE(shownCorner(window), corners.at(i));
        QCOMPARE(readFile(photos.at(0)), original);
    }
    QCOMPARE(fileCorner(photos.at(0)), QStringLiteral("red"));

    // The turns were the screen's: gone when the photo shows again
    window->nextFile();
    QVERIFY(waitForPhoto(window, photos.at(1)));
    window->previousFile();
    QVERIFY(waitForPhoto(window, photos.at(0)));
    QCOMPARE(shownCorner(window), QStringLiteral("red"));

    closeWindow(window);
}

void RotateSaveTests::everyWayToRotateSaves()
{
    // The bar, the menu bar's View menu, the shortcut keys and the photo's right-click menu
    const QStringList photos = makeFolder("ways", 1);
    MainWindow *window = showWindow();
    QVERIFY(window);
    QVERIFY(useFake(window, 0));
    QVERIFY(openPhoto(window, photos.at(0)));
    auto &actionManager = qvApp->getActionManager();

    const auto clone = [&](const QString &key, const QString &way) -> QAction * {
        const auto clones = actionManager.getAllClonesOfAction(key, window);
        for (QAction *candidate : clones) {
            auto *menu = qobject_cast<QMenu *>(candidate->parent());
            const bool inMenuBar =
                    menu && window->menuBar()->findChildren<QMenu *>().contains(menu);
            const bool inContext = menu && menu->objectName() == QLatin1String("contextMenu");
            const bool onWindow = window->actions().contains(candidate);
            if ((way == QLatin1String("menu") && inMenuBar)
                || (way == QLatin1String("context") && inContext)
                || (way == QLatin1String("shortcut") && onWindow))
                return candidate;
        }
        return nullptr;
    };

    struct Way
    {
        QString key, way;
        int turns;
    };
    const QList<Way> ways = { { "bar", "bar", 1 },
                              { "rotateright", "menu", 1 },
                              { "rotateleft", "menu", -1 },
                              { "rotateright", "context", 1 },
                              { "rotateleft", "context", -1 },
                              { "rotateright", "shortcut", 1 },
                              { "rotateleft", "shortcut", -1 } };
    int calls = 0;
    for (const Way &way : ways) {
        const QString name = way.key + QLatin1Char('/') + way.way;
        if (way.way == QLatin1String("bar")) {
            window->findChild<BomControlBar *>()->button(Button::Rotate)->click();
        } else {
            QAction *action = clone(way.key, way.way);
            QVERIFY2(action, qPrintable(name));
            QVERIFY2(action->isEnabled(), qPrintable(name));
            if (way.way == QLatin1String("shortcut")) {
                // Where another action holds the key (the shortcut tests own that), not this way
                if (action->shortcuts().isEmpty())
                    continue;
                window->activateWindow();
                QVERIFY(QTest::qWaitForWindowActive(window));
                QTest::keySequence(window, action->shortcuts().first());
            } else {
                action->trigger();
            }
        }
        ++calls;
        QTRY_COMPARE(fake.callCount(), calls);
        QCOMPARE(fake.call(calls - 1).quarterTurns, (way.turns + 4) % 4);
    }

    closeWindow(window);
}

void RotateSaveTests::undoAfterRotateThenDelete()
{
    const auto toastOf = [](MainWindow *window) { return window->findChild<BomToast *>(); };

    // Saved: the photo goes to the Trash turned, comes back from it turned, and the delete note's
    // Undo leaves the turn alone (it isn't a rotation's Undo)
    {
        const QStringList photos = makeFolder("deletesaved", 3);
        MainWindow *window = showWindow();
        QVERIFY(window);
        BomRotationSaver *saver = useFake(window);
        QVERIFY(openPhoto(window, photos.at(1)));
        window->rotateRight();
        QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
        const quint64 group = saver->group(photos.at(1));

        window->askDeleteFile(false);
        QCOMPARE(trash.moved.size(), 1);
        QCOMPARE(fileCorner(trash.moved.last()), QStringLiteral("blue"));
        QVERIFY(waitForPhoto(window, photos.at(2)));
        QVERIFY(noteIs(window, MainWindow::movedToTrashText()));

        toastOf(window)->actionButton()->click();
        QVERIFY(waitForPhoto(window, photos.at(1)));
        QCOMPARE(fileCorner(photos.at(1)), QStringLiteral("blue"));
        QCOMPARE(shownCorner(window), QStringLiteral("blue"));
        QCOMPARE(shownSize(window), QSize(48, 64));
        // The rotation's Undo went with its note
        QCOMPARE(saver->undo(photos.at(1), group), -1);
        QTest::qWait(200);
        QCOMPARE(fake.callCount(), 1);
        closeWindow(window);
    }

    // Deleted at once, before the turn's pause is over: the turn goes into the file first
    {
        fake.reset();
        trash.moved.clear();
        const QStringList photos = makeFolder("deleteatonce", 3);
        MainWindow *window = showWindow();
        QVERIFY(window);
        useFake(window, 60000);
        QVERIFY(openPhoto(window, photos.at(1)));
        window->rotateLeft();
        window->askDeleteFile(false);
        QCOMPARE(fake.callCount(), 1);
        QCOMPARE(trash.moved.size(), 1);
        QCOMPARE(fileCorner(trash.moved.last()), QStringLiteral("green"));
        QVERIFY(noteIs(window, MainWindow::movedToTrashText()));
        QVERIFY(waitForPhoto(window, photos.at(2)));
        toastOf(window)->actionButton()->click();
        QVERIFY(waitForPhoto(window, photos.at(1)));
        QCOMPARE(shownCorner(window), QStringLiteral("green"));
        QTest::qWait(200);
        QCOMPARE(fake.callCount(), 1);
        closeWindow(window);
    }

    // On screen only (Windows, Linux, a file that can't keep it): there is no saved turn, so the
    // photo comes back as it was
    {
        const QStringList photos = makeFolder("deleteviewonly", 3);
        const QByteArray original = readFile(photos.at(1));
        MainWindow *window = showWindow();
        QVERIFY(window);
        QVERIFY(openPhoto(window, photos.at(1)));
        window->rotateRight();
        QCOMPARE(shownCorner(window), QStringLiteral("blue"));
        window->askDeleteFile(false);
        QVERIFY(waitForPhoto(window, photos.at(2)));
        toastOf(window)->actionButton()->click();
        QVERIFY(waitForPhoto(window, photos.at(1)));
        QCOMPARE(shownCorner(window), QStringLiteral("red"));
        QCOMPARE(readFile(photos.at(1)), original);
        closeWindow(window);
    }

#ifdef BOM_TEST_IMAGEIO
    // And with ImageIO itself, on a JPEG: the orientation saved, the file modified by the turn (so
    // sync clients see it) and not again by the Trash and the way back
    {
        const QString folder = dataDir.filePath("deleteimageio");
        QVERIFY(QDir().mkpath(folder));
        QStringList photos;
        for (int i = 0; i < 3; ++i) {
            const QString path = QDir(folder).filePath(QStringLiteral("IMG_%1.jpg").arg(i + 1));
            QVERIFY(writeImageIOJpeg(path));
            ageFile(path);
            photos.append(QFileInfo(path).absoluteFilePath());
        }
        const qint64 modified = modifiedNanoseconds(photos.at(1));
        MainWindow *window = showWindow();
        QVERIFY(window);
        auto *saver = window->findChild<BomRotationSaver *>();
        saver->setWriter(&QVCocoaFunctions::saveOrientation);
        saver->setCoalesceMsec(50);
        QVERIFY(openPhoto(window, photos.at(1)));
        QCOMPARE(shownCorner(window), QStringLiteral("red"));

        window->rotateRight();
        QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
        QCOMPARE(imageIOOrientation(photos.at(1)), 6);
        const qint64 turnedAt = modifiedNanoseconds(photos.at(1));
        QVERIFY(turnedAt > modified);
        QCOMPARE(shownCorner(window), QStringLiteral("blue"));

        window->askDeleteFile(false);
        QCOMPARE(imageIOOrientation(trash.moved.last()), 6);
        QVERIFY(waitForPhoto(window, photos.at(2)));
        // The Trash's record of the file was taken after the turn: Undo finds it
        toastOf(window)->actionButton()->click();
        QVERIFY(waitForPhoto(window, photos.at(1)));
        QCOMPARE(imageIOOrientation(photos.at(1)), 6);
        QCOMPARE(modifiedNanoseconds(photos.at(1)), turnedAt);
        QCOMPARE(shownCorner(window), QStringLiteral("blue"));
        QCOMPARE(shownSize(window), QSize(48, 64));
        QVERIFY(!noteIs(window, MainWindow::notInTrashText()));
        closeWindow(window);
    }

    // Another program writes the photo while its turn is being saved: Bom leaves the file as that
    // program wrote it, keeps the turn on screen only and says so
    {
        const QString folder = dataDir.filePath("externalchange");
        QVERIFY(QDir().mkpath(folder));
        QStringList photos;
        for (int i = 0; i < 2; ++i) {
            const QString path = QDir(folder).filePath(QStringLiteral("IMG_%1.jpg").arg(i + 1));
            QVERIFY(writeImageIOJpeg(path));
            photos.append(QFileInfo(path).absoluteFilePath());
        }
        // What the other program writes: another photo, at another place
        const QString otherPath = dataDir.filePath("externalchange-other.jpg");
        QVERIFY(writeImageIOJpeg(otherPath));
        const QByteArray other = readFile(otherPath) + QByteArray("other program");
        QVCocoaFunctions::setBeforeReplaceForTests([&](const QString &file, const QString &) {
            QFile written(file);
            return written.open(QIODevice::WriteOnly) && written.write(other) == other.size();
        });
        const auto noHook = qScopeGuard([]() { QVCocoaFunctions::setBeforeReplaceForTests({}); });

        MainWindow *window = showWindow();
        QVERIFY(window);
        auto *saver = window->findChild<BomRotationSaver *>();
        saver->setWriter(&QVCocoaFunctions::saveOrientation);
        saver->setCoalesceMsec(50);
        QVERIFY(openPhoto(window, photos.at(0)));
        window->rotateRight();
        QTRY_VERIFY(noteIs(window, MainWindow::notSavedRotatedText()));
        QCOMPARE(readFile(photos.at(0)), other);
        QCOMPARE(shownCorner(window), QStringLiteral("blue"));
        const QStringList left = QDir(folder).entryList(QDir::Files | QDir::Hidden);
        QCOMPARE(left, QStringList({ "IMG_1.jpg", "IMG_2.jpg" }));
        closeWindow(window);
    }

    // The same, but the other program rewrites the photo in place: other bytes of the same size,
    // its modification time put back (only its change time moves). Bom still leaves it as that
    // program wrote it, turned on screen only, and says so.
    {
        const QString folder = dataDir.filePath("inplacechange");
        QVERIFY(QDir().mkpath(folder));
        QStringList photos;
        for (int i = 0; i < 2; ++i) {
            const QString path = QDir(folder).filePath(QStringLiteral("IMG_%1.jpg").arg(i + 1));
            QVERIFY(writeImageIOJpeg(path));
            photos.append(QFileInfo(path).absoluteFilePath());
        }
        int previous = 0;
        int now = 0;
        QString error;
        bool unsupported = false;
        const QByteArray original = readFile(photos.at(0));
        const QByteArray theirs = QVCocoaFunctions::reorientImageData(original, 0, 3, &previous,
                                                                      &now, &error, &unsupported);
        QCOMPARE(theirs.size(), original.size());
        const QVImageCore::FileVersion version = QVImageCore::getFileVersion(photos.at(0));
        QVCocoaFunctions::setBeforeReplaceForTests([&theirs](const QString &file, const QString &) {
            const QByteArray nativeFile = QFile::encodeName(file);
            struct stat st;
            if (::stat(nativeFile.constData(), &st) != 0)
                return false;
            const int fd = ::open(nativeFile.constData(), O_WRONLY);
            if (fd < 0)
                return false;
            const bool written = ::pwrite(fd, theirs.constData(), size_t(theirs.size()), 0)
                    == ssize_t(theirs.size());
            ::close(fd);
            const struct timespec times[2] = { st.st_atimespec, st.st_mtimespec };
            return written && ::utimensat(AT_FDCWD, nativeFile.constData(), times, 0) == 0;
        });
        const auto noHook = qScopeGuard([]() { QVCocoaFunctions::setBeforeReplaceForTests({}); });

        MainWindow *window = showWindow();
        QVERIFY(window);
        auto *saver = window->findChild<BomRotationSaver *>();
        saver->setWriter(&QVCocoaFunctions::saveOrientation);
        saver->setCoalesceMsec(50);
        QVERIFY(openPhoto(window, photos.at(0)));
        window->rotateRight();
        QTRY_VERIFY(noteIs(window, MainWindow::notSavedRotatedText()));
        QVERIFY(toastOf(window)->actionText().isEmpty());
        // Its version alone can't tell; its bytes are theirs, turned as they turned it
        QCOMPARE(QVImageCore::getFileVersion(photos.at(0)), version);
        QCOMPARE(readFile(photos.at(0)), theirs);
        QCOMPARE(imageIOOrientation(photos.at(0)), 3);
        QCOMPARE(shownCorner(window), QStringLiteral("blue"));
        const QStringList left = QDir(folder).entryList(QDir::Files | QDir::Hidden);
        QCOMPARE(left, QStringList({ "IMG_1.jpg", "IMG_2.jpg" }));
        closeWindow(window);
    }
#endif
}

void RotateSaveTests::koreanWords()
{
    QTranslator translator;
    if (!loadKorean(translator))
        QSKIP("No Korean catalog in this build");
    QCoreApplication::installTranslator(&translator);
    const QString rotated = MainWindow::rotatedText();
    const QString notSaved = MainWindow::notSavedRotatedText();
    const QString notUndone = MainWindow::notUndoneText();
    const QString undo = MainWindow::undoText();
    QCoreApplication::removeTranslator(&translator);
    // Appendix A
    QCOMPARE(rotated, QString::fromUtf8("돌렸어요"));
    QCOMPARE(undo, QString::fromUtf8("실행 취소"));
    QCOMPARE(notSaved, QString::fromUtf8("이 파일은 돌린 채로 저장할 수 없어 보기에서만 돌렸어요"));
    QCOMPARE(notUndone, QString::fromUtf8("사진이 바뀌어서 되돌릴 수 없어요"));
}

void RotateSaveTests::undoLeavesAChangedPhoto()
{
    const QStringList photos = makeFolder("undochanged", 2);
    MainWindow *window = showWindow();
    QVERIFY(window);
    QVERIFY(useFake(window));
    auto *toast = window->findChild<BomToast *>();
    QVERIFY(openPhoto(window, photos.at(0)));

    // Saved; then another program writes the photo. Undo leaves it, and the screen too.
    window->rotateRight();
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    QImage written = quarters(QSize(80, 60));
    written.fill(Qt::black);
    QVERIFY(written.save(photos.at(0)));
    const QByteArray theirs = readFile(photos.at(0));
    toast->actionButton()->click();
    QVERIFY(noteIs(window, MainWindow::notUndoneText()));
    QVERIFY(toast->actionText().isEmpty());
    QCOMPARE(shownCorner(window), QStringLiteral("blue"));
    QTest::qWait(200);
    QCOMPARE(fake.callCount(), 1);
    QCOMPARE(readFile(photos.at(0)), theirs);

    // Changed only as the Undo is being written (after the check above): it says so too
    QVERIFY(openPhoto(window, photos.at(1)));
    window->rotateRight();
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    {
        QMutexLocker locker(&fake.mutex);
        fake.answer = Status::Changed;
    }
    toast->actionButton()->click();
    QTRY_VERIFY(noteIs(window, MainWindow::notUndoneText()));
    QCOMPARE(fake.callCount(), 3);
    QCOMPARE(fake.call(2).orientation, 1);

#ifdef BOM_TEST_IMAGEIO
    // With ImageIO itself: the saved JPEG rewritten in place by another program, the same bytes,
    // its modification time put back (only its change time moved): Undo leaves it. Untouched, the
    // next one's Undo puts it back.
    const QString folder = dataDir.filePath("undochangedimageio");
    QVERIFY(QDir().mkpath(folder));
    QStringList jpegs;
    for (int i = 0; i < 2; ++i) {
        jpegs << QDir(folder).filePath(QStringLiteral("IMG_%1.jpg").arg(i + 1));
        QVERIFY(writeImageIOJpeg(jpegs.last()));
    }
    auto *saver = window->findChild<BomRotationSaver *>();
    saver->setWriter(&QVCocoaFunctions::saveOrientation);
    QVERIFY(openPhoto(window, jpegs.at(0)));
    window->rotateRight();
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    const QByteArray saved = readFile(jpegs.at(0));
    const QVImageCore::FileVersion savedVersion = QVImageCore::getFileVersion(jpegs.at(0));
    {
        const QByteArray nativePath = QFile::encodeName(jpegs.at(0));
        struct stat st;
        QCOMPARE(::stat(nativePath.constData(), &st), 0);
        const int fd = ::open(nativePath.constData(), O_WRONLY);
        QVERIFY(fd >= 0);
        QCOMPARE(::pwrite(fd, saved.constData(), size_t(saved.size()), 0), ssize_t(saved.size()));
        ::close(fd);
        const struct timespec times[2] = { st.st_atimespec, st.st_mtimespec };
        QCOMPARE(::utimensat(AT_FDCWD, nativePath.constData(), times, 0), 0);
    }
    QCOMPARE(QVImageCore::getFileVersion(jpegs.at(0)), savedVersion);
    toast->actionButton()->click();
    QVERIFY(noteIs(window, MainWindow::notUndoneText()));
    QCOMPARE(shownCorner(window), QStringLiteral("blue"));
    QTest::qWait(200);
    QCOMPARE(imageIOOrientation(jpegs.at(0)), 6);
    QCOMPARE(readFile(jpegs.at(0)), saved);

    QVERIFY(openPhoto(window, jpegs.at(1)));
    window->rotateRight();
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    QCOMPARE(imageIOOrientation(jpegs.at(1)), 6);
    toast->actionButton()->click();
    QCOMPARE(shownCorner(window), QStringLiteral("red"));
    QTRY_COMPARE(imageIOOrientation(jpegs.at(1)), 1);
    QVERIFY(!noteIs(window, MainWindow::notUndoneText()));
#endif

    closeWindow(window);
}

void RotateSaveTests::turnsThatCancelOutKeepTheUndo()
{
    const QStringList photos = makeFolder("cancelout", 3);
    MainWindow *window = showWindow();
    QVERIFY(window);
    QVERIFY(useFake(window, 300));
    auto *toast = window->findChild<BomToast *>();
    // Notes stay up however long the steps take (its clock stands still)
    toast->setClock([]() { return qint64(0); });

    // Saved; then, while its note is up, a turn right and one left before they are written: they
    // end where they began, so nothing is written, and the note's Undo still puts the file back
    QVERIFY(openPhoto(window, photos.at(0)));
    window->rotateRight();
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    QCOMPARE(fake.callCount(), 1);
    window->rotateRight();
    window->rotateLeft();
    QCOMPARE(shownCorner(window), QStringLiteral("blue"));
    QTest::qWait(500);
    QCOMPARE(fake.callCount(), 1);
    QVERIFY(noteIs(window, MainWindow::rotatedText()));
    toast->actionButton()->click();
    QVERIFY(!noteIs(window, MainWindow::notUndoneText()));
    QCOMPARE(shownCorner(window), QStringLiteral("red"));
    QTRY_COMPARE(fake.callCount(), 2);
    QCOMPARE(fake.call(1).orientation, 1);
    QTRY_COMPARE(fileCorner(photos.at(0)), QStringLiteral("red"));
    QVERIFY(!noteIs(window, MainWindow::notUndoneText()));

    // The same turns, but another program wrote the photo since it was saved: Undo still leaves it
    toast->dismiss();
    QTRY_VERIFY(!toast->isShowing());
    QVERIFY(openPhoto(window, photos.at(1)));
    window->rotateRight();
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    QCOMPARE(fake.callCount(), 3);
    QImage written = quarters(QSize(80, 60));
    written.fill(Qt::black);
    QVERIFY(written.save(photos.at(1)));
    const QByteArray theirs = readFile(photos.at(1));
    window->rotateRight();
    window->rotateLeft();
    QTest::qWait(500);
    QCOMPARE(fake.callCount(), 3);
    toast->actionButton()->click();
    QVERIFY(noteIs(window, MainWindow::notUndoneText()));
    QCOMPARE(shownCorner(window), QStringLiteral("blue"));
    QTest::qWait(200);
    QCOMPARE(fake.callCount(), 3);
    QCOMPARE(readFile(photos.at(1)), theirs);

#ifdef BOM_TEST_IMAGEIO
    // And rewritten in place with the same bytes, its modification time put back (only its change
    // time moved): Undo leaves it too
    toast->dismiss();
    QTRY_VERIFY(!toast->isShowing());
    QVERIFY(openPhoto(window, photos.at(2)));
    window->rotateRight();
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    QCOMPARE(fake.callCount(), 4);
    const QByteArray saved = readFile(photos.at(2));
    const QVImageCore::FileVersion savedVersion = QVImageCore::getFileVersion(photos.at(2));
    {
        const QByteArray nativePath = QFile::encodeName(photos.at(2));
        struct stat st;
        QCOMPARE(::stat(nativePath.constData(), &st), 0);
        const int fd = ::open(nativePath.constData(), O_WRONLY);
        QVERIFY(fd >= 0);
        QCOMPARE(::pwrite(fd, saved.constData(), size_t(saved.size()), 0), ssize_t(saved.size()));
        ::close(fd);
        const struct timespec times[2] = { st.st_atimespec, st.st_mtimespec };
        QCOMPARE(::utimensat(AT_FDCWD, nativePath.constData(), times, 0), 0);
    }
    QCOMPARE(QVImageCore::getFileVersion(photos.at(2)), savedVersion);
    window->rotateRight();
    window->rotateLeft();
    QTest::qWait(500);
    QCOMPARE(fake.callCount(), 4);
    toast->actionButton()->click();
    QVERIFY(noteIs(window, MainWindow::notUndoneText()));
    QCOMPARE(shownCorner(window), QStringLiteral("blue"));
    QTest::qWait(200);
    QCOMPARE(fake.callCount(), 4);
    QCOMPARE(readFile(photos.at(2)), saved);
#endif

    closeWindow(window);
}

void RotateSaveTests::aPhotoChangedAndReadAgainStartsItsOwnUndo()
{
    const QStringList photos = makeFolder("readagain", 2);
    MainWindow *window = showWindow();
    QVERIFY(window);
    BomRotationSaver *saver = useFake(window, 300);
    QVERIFY(saver);
    auto *toast = window->findChild<BomToast *>();
    // Notes stay up however long the steps take (its clock stands still)
    toast->setClock([]() { return qint64(0); });
    const QString path = photos.at(0);
    QVERIFY(openPhoto(window, path));

    // Saved a quarter right (orientation 6); its note up
    window->rotateRight();
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    QTRY_VERIFY(!saver->isBusy(path));
    QCOMPARE(fileCorner(path), QStringLiteral("blue"));

    // Another program turns the photo upside down (orientation 3), and it is read again while the
    // note is still up
    QVERIFY(quarters().transformed(QTransform().rotate(180)).save(path, "PNG"));
    {
        QMutexLocker locker(&fake.mutex);
        fake.orientations.insert(path, 3);
    }
    window->reloadFile();
    QTRY_COMPARE(shownCorner(window), QStringLiteral("white"));
    QVERIFY(waitForPhoto(window, path));
    QVERIFY(noteIs(window, MainWindow::rotatedText()));

    // Turned again: these turns are of the file as it is now, a group of their own. The old note,
    // up until they are saved, can't take anything back any more.
    window->rotateRight();
    QCOMPARE(shownCorner(window), QStringLiteral("green"));
    QVERIFY(noteIs(window, MainWindow::rotatedText()));
    toast->actionButton()->click();
    QCOMPARE(shownCorner(window), QStringLiteral("green"));
    QVERIFY(!noteIs(window, MainWindow::notUndoneText()));
    QTRY_VERIFY(!saver->isBusy(path));
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    QCOMPARE(fake.callCount(), 2);
    QCOMPARE(fake.call(1).quarterTurns, 1);
    QCOMPARE(fake.call(1).orientation, 0);
    QCOMPARE(fileCorner(path), QStringLiteral("green"));
    QCOMPARE(shownCorner(window), QStringLiteral("green"));

    // Their Undo takes back only the last turn: the file is upside down again, as the other
    // program left it, and so is the screen
    toast->actionButton()->click();
    QCOMPARE(shownCorner(window), QStringLiteral("white"));
    QTRY_COMPARE(fake.callCount(), 3);
    QCOMPARE(fake.call(2).orientation, 3);
    QTRY_VERIFY(!saver->isBusy(path));
    QCOMPARE(fileCorner(path), QStringLiteral("white"));
    QCOMPARE(shownCorner(window), QStringLiteral("white"));
    QVERIFY(!noteIs(window, MainWindow::notUndoneText()));

    closeWindow(window);
}

void RotateSaveTests::turnsJoiningAWaitingUndoKeepItsCheck()
{
    const QStringList photos = makeFolder("undojoined", 2);
    MainWindow *window = showWindow();
    QVERIFY(window);
    BomRotationSaver *saver = useFake(window, 10);
    QVERIFY(saver);
    auto *toast = window->findChild<BomToast *>();
    // Notes stay up however long the steps take (its clock stands still)
    toast->setClock([]() { return qint64(0); });
    const QString path = photos.at(0);
    QVERIFY(openPhoto(window, path));

    window->rotateRight();
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    QTRY_VERIFY(!saver->isBusy(path));

    // Turned again while the note is up, its write held; meanwhile Undo, then another turn: that
    // turn is written together with the Undo, after the write held
    HeldWrites holding(fake);
    window->rotateRight();
    QTRY_COMPARE(fake.held.loadAcquire(), 1);
    toast->actionButton()->click();
    QCOMPARE(shownCorner(window), QStringLiteral("red"));
    window->rotateRight();
    QCOMPARE(shownCorner(window), QStringLiteral("blue"));

    holding.releaseOne();
    QTRY_COMPARE(fake.callCount(), 3);
    QTRY_COMPARE(fake.held.loadAcquire(), 1);
    // The Undo in it writes only to the very file the write before left, and so the joined write
    // asks for that file's change time too
    const FakeWriter::Call joined = fake.call(2);
    QCOMPARE(joined.quarterTurns, 0);
    QCOMPARE(joined.orientation, 6);
    QVERIFY(joined.expectedChangeTime >= 0);
    QCOMPARE(joined.expectedChangeTime, PhotoRotation::identityOf(path).changeTime);

#ifdef BOM_TEST_IMAGEIO
    // Another program rewrites it in place meanwhile, with the same bytes and its modification
    // time put back (only its change time moves): the joined write leaves it, and says so
    const QByteArray theirs = readFile(path);
    {
        const QByteArray nativePath = QFile::encodeName(path);
        struct stat st;
        QCOMPARE(::stat(nativePath.constData(), &st), 0);
        const int fd = ::open(nativePath.constData(), O_WRONLY);
        QVERIFY(fd >= 0);
        QCOMPARE(::pwrite(fd, theirs.constData(), size_t(theirs.size()), 0),
                 ssize_t(theirs.size()));
        ::close(fd);
        const struct timespec times[2] = { st.st_atimespec, st.st_mtimespec };
        QCOMPARE(::utimensat(AT_FDCWD, nativePath.constData(), times, 0), 0);
    }
    holding.releaseOne();
    QTRY_VERIFY(!saver->isBusy(path));
    QTRY_VERIFY(noteIs(window, MainWindow::notSavedRotatedText()));
    QCOMPARE(readFile(path), theirs);
#else
    holding.releaseOne();
    QTRY_VERIFY(!saver->isBusy(path));
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    QCOMPARE(fileCorner(path), QStringLiteral("blue"));
#endif
    QCOMPARE(fake.callCount(), 3);

    closeWindow(window);
}

void RotateSaveTests::aRefusedUndoWithTurnsEndsItsGroup()
{
    const QStringList photos = makeFolder("refusedundo", 2);
    MainWindow *window = showWindow();
    QVERIFY(window);
    BomRotationSaver *saver = useFake(window, 10);
    QVERIFY(saver);
    auto *toast = window->findChild<BomToast *>();
    // Notes stay up however long the steps take (its clock stands still)
    toast->setClock([]() { return qint64(0); });
    const QString path = photos.at(0);
    QVERIFY(openPhoto(window, path));

    window->rotateRight();
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    QTRY_VERIFY(!saver->isBusy(path));

    // Turned again, its write held; Undo, and a turn that joins it
    HeldWrites holding(fake);
    window->rotateRight();
    QTRY_COMPARE(fake.held.loadAcquire(), 1);
    toast->actionButton()->click();
    window->rotateRight();
    holding.releaseOne();
    QTRY_COMPARE(fake.callCount(), 3);
    QTRY_COMPARE(fake.held.loadAcquire(), 1);
    QCOMPARE(fake.call(2).orientation, 6);
    QCOMPARE(fileCorner(path), QStringLiteral("white"));

    // While the Undo and its turn are being written, one more turn waits; then they are refused
    // (the file isn't the one saved). The turn waiting was given on top of them: it isn't
    // written, and nothing is offered to undo; the screen keeps it, on screen only.
    window->rotateRight();
    QCOMPARE(shownCorner(window), QStringLiteral("white"));
    QVERIFY(saver->isBusy(path));
    const quint64 refusedGroup = saver->group(path);
    QVERIFY(refusedGroup != 0);
    {
        QMutexLocker locker(&fake.mutex);
        fake.nextAnswers = { Status::Changed };
    }
    holding.stopHolding();
    holding.releaseOne();
    QTRY_VERIFY(!saver->isBusy(path));
    QTest::qWait(100);
    QCOMPARE(fake.callCount(), 3);
    QVERIFY(noteIs(window, MainWindow::notSavedRotatedText()));
    QVERIFY(toast->actionText().isEmpty());
    QCOMPARE(fileCorner(path), QStringLiteral("white"));
    QCOMPARE(shownCorner(window), QStringLiteral("white"));
    // The group is over: no group stands, and its Undo does nothing at all
    QCOMPARE(saver->group(path), quint64(0));
    bool photoChanged = true;
    QCOMPARE(saver->undo(path, refusedGroup, &photoChanged), -1);
    QVERIFY(!photoChanged);
    QTest::qWait(50);
    QCOMPARE(fake.callCount(), 3);

    // The next turn is a first one: its Undo puts back the orientation the file had just before
    // its own write
    window->rotateRight();
    QCOMPARE(shownCorner(window), QStringLiteral("green"));
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    QTRY_VERIFY(!saver->isBusy(path));
    QCOMPARE(fake.callCount(), 4);
    QCOMPARE(fake.call(3).quarterTurns, 1);
    QCOMPARE(fake.call(3).orientation, 0);
    QCOMPARE(fileCorner(path), QStringLiteral("green"));
    toast->actionButton()->click();
    QCOMPARE(shownCorner(window), QStringLiteral("white"));
    QTRY_COMPARE(fake.callCount(), 5);
    QCOMPARE(fake.call(4).orientation, 3);
    QTRY_VERIFY(!saver->isBusy(path));
    QCOMPARE(fileCorner(path), QStringLiteral("white"));
    QCOMPARE(shownCorner(window), QStringLiteral("white"));
    QVERIFY(!noteIs(window, MainWindow::notUndoneText()));

    closeWindow(window);
}

void RotateSaveTests::aRefusedTurnEndsItsGroup()
{
    const QStringList photos = makeFolder("refusedturn", 2);
    MainWindow *window = showWindow();
    QVERIFY(window);
    BomRotationSaver *saver = useFake(window, 10);
    QVERIFY(saver);
    auto *toast = window->findChild<BomToast *>();
    const QString path = photos.at(0);
    QVERIFY(openPhoto(window, path));

    {
        QMutexLocker locker(&fake.mutex);
        fake.nextAnswers = { Status::Changed };
    }
    HeldWrites holding(fake);

    // A turn whose write is held, and another turn waiting meanwhile; the first is refused. The
    // one waiting was given on top of it: it isn't written either, and nothing is offered to undo;
    // both stay on screen only.
    window->rotateRight();
    QTRY_COMPARE(fake.held.loadAcquire(), 1);
    window->rotateRight();
    QCOMPARE(shownCorner(window), QStringLiteral("white"));
    holding.stopHolding();
    holding.releaseOne();
    QTRY_VERIFY(!saver->isBusy(path));
    QTest::qWait(100);
    QCOMPARE(fake.callCount(), 1);
    QVERIFY(noteIs(window, MainWindow::notSavedRotatedText()));
    QVERIFY(toast->actionText().isEmpty());
    QCOMPARE(fileCorner(path), QStringLiteral("red"));
    QCOMPARE(shownCorner(window), QStringLiteral("white"));

    // The next turn is a first one: written alone, and its Undo takes back only it
    window->rotateRight();
    QCOMPARE(shownCorner(window), QStringLiteral("green"));
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    QTRY_VERIFY(!saver->isBusy(path));
    QCOMPARE(fake.callCount(), 2);
    QCOMPARE(fake.call(1).quarterTurns, 1);
    QCOMPARE(fake.call(1).orientation, 0);
    QCOMPARE(fileCorner(path), QStringLiteral("blue"));
    toast->actionButton()->click();
    QCOMPARE(shownCorner(window), QStringLiteral("white"));
    QTRY_COMPARE(fake.callCount(), 3);
    QCOMPARE(fake.call(2).orientation, 1);
    QTRY_VERIFY(!saver->isBusy(path));
    QCOMPARE(fileCorner(path), QStringLiteral("red"));
    QCOMPARE(shownCorner(window), QStringLiteral("white"));

    closeWindow(window);
}

void RotateSaveTests::aTurnWhileThePhotoIsReadAgainShowsAsSaved()
{
    const QStringList photos = makeFolder("readingagain", 2);
    MainWindow *window = showWindow();
    QVERIFY(window);
    // Turns aren't written on their own time here (a minute after the last): only when something
    // needs them written, as a load of the photo does, or Undo
    BomRotationSaver *saver = useFake(window, 60000);
    QVERIFY(saver);
    auto *toast = window->findChild<BomToast *>();
    auto *graphicsView = window->findChild<QVGraphicsView *>();
    const QString path = photos.at(0);
    QVERIFY(openPhoto(window, path));
    // The neighbours are read ahead meanwhile
    QTest::qWait(300);

    // Reads of the photo held until let go: a slow read, as of a cloud file. Shared with the
    // reading threads, which may still hold a copy of the hook after the test.
    struct ReadHold
    {
        QSemaphore gate;
        QAtomicInt holding{ 1 };
        QAtomicInt held{ 0 };
    };
    const auto hold = std::make_shared<ReadHold>();
    QVImageCore::setReadStartedForTests([hold, path](const QString &file) {
        if (file != path || !hold->holding.loadAcquire())
            return;
        hold->held.ref();
        hold->gate.acquire();
        hold->held.deref();
    });
    const auto letGo = qScopeGuard([hold]() {
        hold->holding.storeRelease(0);
        hold->gate.release(64);
        QVImageCore::setReadStartedForTests({});
    });

    // Read again (Reload File), and turned while that read is under way: the photo still showing
    // takes the turn
    window->reloadFile();
    QTRY_COMPARE(hold->held.loadAcquire(), 1);
    QVERIFY(graphicsView->isLoading());
    window->rotateRight();
    QCOMPARE(shownCorner(window), QStringLiteral("blue"));
    QVERIFY(saver->isBusy(path));
    hold->holding.storeRelease(0);
    hold->gate.release();

    // The turn is written as the read is done, and the photo shows as its file now is: turned in
    // its pixels, not on screen; then the note, whose Undo puts both back
    QTRY_VERIFY(!graphicsView->isLoading() && !saver->isBusy(path));
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    QCOMPARE(fake.callCount(), 1);
    QCOMPARE(fake.call(0).quarterTurns, 1);
    QCOMPARE(fileCorner(path), QStringLiteral("blue"));
    QCOMPARE(shownCorner(window), QStringLiteral("blue"));
    QCOMPARE(graphicsView->getCurrentRotation(), 0);
    QCOMPARE(graphicsView->getLoadedFileVersion(), QVImageCore::getFileVersion(path));

    toast->actionButton()->click();
    QCOMPARE(shownCorner(window), QStringLiteral("red"));
    QTRY_COMPARE(fake.callCount(), 2);
    QCOMPARE(fake.call(1).orientation, 1);
    QTRY_VERIFY(!saver->isBusy(path));
    QCOMPARE(fileCorner(path), QStringLiteral("red"));
    QCOMPARE(shownCorner(window), QStringLiteral("red"));
    QCOMPARE(graphicsView->getCurrentRotation(), 0);
    QVERIFY(!noteIs(window, MainWindow::notUndoneText()));

    // The same, but the turn can't be written (read-only, say): the note says it stays on screen
    // only, and so it does: the photo read again shows turned on screen, its file as it was
    toast->dismiss();
    QTRY_VERIFY(!toast->isShowing());
    hold->holding.storeRelease(1);
    window->reloadFile();
    QTRY_COMPARE(hold->held.loadAcquire(), 1);
    window->rotateRight();
    QCOMPARE(shownCorner(window), QStringLiteral("blue"));
    QVERIFY(saver->isBusy(path));
    {
        QMutexLocker locker(&fake.mutex);
        fake.nextAnswers = { Status::ReadOnly };
    }
    hold->holding.storeRelease(0);
    hold->gate.release();
    QTRY_VERIFY(!graphicsView->isLoading() && !saver->isBusy(path));
    QTRY_VERIFY(noteIs(window, MainWindow::notSavedRotatedText()));
    QCOMPARE(fake.callCount(), 3);
    QCOMPARE(fileCorner(path), QStringLiteral("red"));
    QCOMPARE(shownCorner(window), QStringLiteral("blue"));
    QCOMPARE(graphicsView->getCurrentRotation(), 90);
    QCOMPARE(graphicsView->getLoadedFileVersion(), QVImageCore::getFileVersion(path));

    closeWindow(window);
}

void RotateSaveTests::turnsKeptOnScreenStayWhereTheNoteSaysSo()
{
    const QStringList photos = makeFolder("keptonscreen", 3);
    MainWindow *window = showWindow();
    QVERIFY(window);
    // Turns are written only when something needs them written (a load of the photo, leaving it)
    BomRotationSaver *saver = useFake(window, 60000);
    QVERIFY(saver);
    auto *toast = window->findChild<BomToast *>();
    // Notes stay up however long the steps take (its clock stands still)
    toast->setClock([]() { return qint64(0); });
    auto *graphicsView = window->findChild<QVGraphicsView *>();
    const QString path = photos.at(0);
    QVERIFY(openPhoto(window, path));
    {
        QMutexLocker locker(&fake.mutex);
        fake.answer = Status::ReadOnly;
    }

    // Turned, and read again at once: the turn is written as the read starts, can't be, and stays
    // on screen, as the note says, on the photo read again
    window->rotateRight();
    QCOMPARE(shownCorner(window), QStringLiteral("blue"));
    window->reloadFile();
    QTRY_VERIFY(!graphicsView->isLoading() && !saver->isBusy(path));
    QVERIFY(waitForPhoto(window, path));
    QCOMPARE(fake.callCount(), 1);
    QVERIFY(noteIs(window, MainWindow::notSavedRotatedText()));
    QCOMPARE(graphicsView->getCurrentRotation(), 90);
    QCOMPARE(shownCorner(window), QStringLiteral("blue"));
    QCOMPARE(fileCorner(path), QStringLiteral("red"));

    // Read again while that note is up: still turned on screen
    window->reloadFile();
    QTRY_VERIFY(!graphicsView->isLoading());
    QVERIFY(waitForPhoto(window, path));
    QCOMPARE(fake.callCount(), 1);
    QVERIFY(noteIs(window, MainWindow::notSavedRotatedText()));
    QCOMPARE(graphicsView->getCurrentRotation(), 90);
    QCOMPARE(shownCorner(window), QStringLiteral("blue"));

    // Renamed (Rename…, this photo, the words "renamed"): the same photo under a new name, still
    // turned on screen
    window->rename();
    BomRenameWindow *rename = nullptr;
    QTRY_VERIFY((rename = window->findChild<BomRenameWindow *>()) != nullptr);
    rename->choosePreset(BomRename::Preset::WordsNumber);
    rename->findChild<BomEdit::TextField *>("words")->edit()->setText(QStringLiteral("renamed"));
    QTRY_VERIFY(!rename->preview().pending);
    QCOMPARE(rename->preview().rows.first().newName, QStringLiteral("renamed.png"));
    rename->findChild<QPushButton *>("renameButton")->click();
    const QString renamed =
            QFileInfo(QFileInfo(path).dir(), QStringLiteral("renamed.png")).absoluteFilePath();
    QVERIFY(waitForPhoto(window, renamed));
    QCOMPARE(graphicsView->getCurrentRotation(), 90);
    QCOMPARE(shownCorner(window), QStringLiteral("blue"));
    QCOMPARE(fileCorner(renamed), QStringLiteral("red"));

    // Turned again and left for another photo: the write (made as it is left) can't be, but the
    // photo's turns on screen went with it (spec §6.2), so nothing says they stay; back to it,
    // it shows as its file is
    toast->dismiss();
    QTRY_VERIFY(!toast->isShowing());
    window->rotateRight();
    // (renamed.png sorts after photo-2 and photo-3)
    window->previousFile();
    QVERIFY(waitForPhoto(window, photos.at(2)));
    QTRY_VERIFY(!saver->isBusy(renamed));
    QTest::qWait(100);
    QCOMPARE(fake.callCount(), 2);
    QVERIFY(!toast->isShowing());
    window->nextFile();
    QVERIFY(waitForPhoto(window, renamed));
    QCOMPARE(graphicsView->getCurrentRotation(), 0);
    QCOMPARE(shownCorner(window), QStringLiteral("red"));
    QVERIFY(!toast->isShowing());

    closeWindow(window);
}

void RotateSaveTests::renamingWritesTurnsFirst()
{
    // A turn still waiting to be written when Rename… opens goes into the file under its old
    // name first; once renamed, nothing is ever written under the old name (another photo may
    // take it). The rename's Undo writes what waits first too, under the name the file has then.
    const QStringList photos = makeFolder("renameturned", 2);
    MainWindow *window = showWindow();
    QVERIFY(window);
    // Turns are written only when something needs them written
    BomRotationSaver *saver = useFake(window, 60000);
    QVERIFY(saver);
    auto *toast = window->findChild<BomToast *>();
    toast->setClock([]() { return qint64(0); });
    const QString path = photos.at(0);
    const QString renamed =
            QFileInfo(QFileInfo(path).dir(), QStringLiteral("renamed.png")).absoluteFilePath();
    QVERIFY(openPhoto(window, path));
    window->rotateRight();
    QVERIFY(saver->isBusy(path));
    QCOMPARE(fake.callCount(), 0);

    // Rename… opens: the turn is in the file, under its old name, before the window reads it
    window->rename();
    BomRenameWindow *rename = nullptr;
    QTRY_VERIFY((rename = window->findChild<BomRenameWindow *>()) != nullptr);
    QCOMPARE(fake.callCount(), 1);
    QCOMPARE(fake.call(0).path, path);
    QVERIFY(!saver->isBusy(path));
    QCOMPARE(fileCorner(path), QStringLiteral("blue"));

    // Renamed (this photo, the words "renamed"): the turned file under its new name, shown there
    rename->choosePreset(BomRename::Preset::WordsNumber);
    rename->findChild<BomEdit::TextField *>("words")->edit()->setText(QStringLiteral("renamed"));
    QTRY_VERIFY(!rename->preview().pending);
    rename->findChild<QPushButton *>("renameButton")->click();
    QVERIFY(waitForPhoto(window, renamed));
    QVERIFY(!QFileInfo::exists(path));
    QCOMPARE(fileCorner(renamed), QStringLiteral("blue"));
    QVERIFY(noteIs(window, MainWindow::renamedText(1)));

    // Turned again, not written yet, and the rename undone from its note: the turn goes into the
    // file under the name it has now, before anything moves. The file is then not the one renamed,
    // so the names stay (Undo says so), and nothing is written under the old name.
    window->rotateRight();
    QVERIFY(saver->isBusy(renamed));
    QCOMPARE(fake.callCount(), 1);
    toast->actionButton()->click();
    QCOMPARE(fake.callCount(), 2);
    QCOMPARE(fake.call(1).path, renamed);
    QMessageBox *refused = nullptr;
    QTRY_VERIFY((refused = window->findChild<QMessageBox *>("undoRenameError")) != nullptr);
    refused->close();
    QVERIFY(QFileInfo::exists(renamed));
    QVERIFY(!QFileInfo::exists(path));

    // Leaving it and coming back writes nothing more anywhere, and never under the old name
    window->nextFile();
    QVERIFY(waitForPhoto(window, photos.at(1)));
    QTest::qWait(100);
    for (int i = 1; i < fake.callCount(); ++i)
        QVERIFY2(fake.call(i).path != path, qPrintable(fake.call(i).path));
    QVERIFY(!QFileInfo::exists(path));

    closeWindow(window);
}

void RotateSaveTests::aRefusedRenameKeepsTheTurnsUndo()
{
    // A rename that doesn't happen leaves the photo under its own name with its turns: their note
    // still undoes them. Only photos that moved are let go of.
    const QStringList photos = makeFolder("renamerefused", 2);
    MainWindow *window = showWindow();
    QVERIFY(window);
    BomRotationSaver *saver = useFake(window);
    QVERIFY(saver);
    auto *toast = window->findChild<BomToast *>();
    toast->setClock([]() { return qint64(0); });
    const QString path = photos.at(0);
    QVERIFY(openPhoto(window, path));
    window->rotateRight();
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    const quint64 group = saver->group(path);
    QVERIFY(group != 0);
    QCOMPARE(fileCorner(path), QStringLiteral("blue"));

    // Refused before anything moves: the new name is the folder's other photo's
    const BomRename::Change change{ path, photos.at(1), QVImageCore::getFileVersion(path) };
    const BomRename::Result result = window->renamePhotos({ change }, {});
    QVERIFY(!result.success);
    QVERIFY(result.changedSince);
    QVERIFY(QFileInfo::exists(path));
    QCOMPARE(saver->group(path), group);
    QVERIFY(noteIs(window, MainWindow::rotatedText()));

    // The note's Undo turns the photo back, on screen and in its file
    toast->actionButton()->click();
    QCOMPARE(shownCorner(window), QStringLiteral("red"));
    QTRY_COMPARE(fake.callCount(), 2);
    QCOMPARE(fake.call(1).path, path);
    QCOMPARE(fake.call(1).orientation, 1);
    QTRY_COMPARE(fileCorner(path), QStringLiteral("red"));
    closeWindow(window);
}

void RotateSaveTests::turnsInAnotherWindowAreWrittenFirst()
{
    // A photo open in two windows, turned in one: deleting or renaming it in the other writes
    // that turn into it first, as loading it does, rather than leaving it to fail afterwards
    const QStringList photos = makeFolder("twowindows", 3);
    MainWindow *first = showWindow();
    QVERIFY(first);
    QVERIFY(useFake(first, 60000));
    MainWindow *second = showWindow();
    QVERIFY(second);
    BomRotationSaver *secondSaver = useFake(second, 60000);
    QVERIFY(secondSaver);

    // Renamed in the first window while turned in the second
    QVERIFY(openPhoto(first, photos.at(0)));
    QVERIFY(openPhoto(second, photos.at(0)));
    second->rotateRight();
    QVERIFY(secondSaver->isBusy(photos.at(0)));
    const QString renamed = QFileInfo(QFileInfo(photos.at(0)).dir(), QStringLiteral("renamed.png"))
                                    .absoluteFilePath();
    const BomRename::Change change{ photos.at(0), renamed,
                                    QVImageCore::getFileVersion(photos.at(0)) };
    const BomRename::Result result = first->renamePhotos({ change }, {});
    QVERIFY(!secondSaver->isBusy(photos.at(0)));
    QCOMPARE(fake.callCount(), 1);
    QCOMPARE(fake.call(0).path, photos.at(0));
    // The turn changed the file since its version was taken, so it keeps its name
    QVERIFY(!result.success);
    QVERIFY(result.changedSince);
    QVERIFY(QFileInfo::exists(photos.at(0)));

    // Deleted in the first window while turned in the second
    QVERIFY(openPhoto(first, photos.at(1)));
    QVERIFY(openPhoto(second, photos.at(1)));
    second->rotateRight();
    QVERIFY(secondSaver->isBusy(photos.at(1)));
    first->deleteFile(false);
    QVERIFY(!secondSaver->isBusy(photos.at(1)));
    QCOMPARE(fake.callCount(), 2);
    QCOMPARE(fake.call(1).path, photos.at(1));
    QTRY_VERIFY(!QFileInfo::exists(photos.at(1)));
    QCOMPARE(trash.moved.size(), 1);
    closeWindow(second);
    closeWindow(first);
}

void RotateSaveTests::filesBomDidntMakeStay()
{
    // Bom removes only the turned copies it made in this run; files that look like them stay,
    // however old, whatever their neighbours, as photos show and turns are saved there: the
    // review's three (an exact name beside its photo, one ending in a newline, one beside a file
    // that only shares the start of its name), and exact names beside their photos
    const QString folder = dataDir.filePath("lookalikes");
    QVERIFY(QDir().mkpath(folder));
    QVERIFY(quarters().save(QDir(folder).filePath("photo.png")));
    QVERIFY(quarters().save(QDir(folder).filePath("other.png")));
    const QString longName = QString(40, QLatin1Char('a'));
    const QDateTime twoHoursAgo = QDateTime::currentDateTime().addSecs(-2 * 3600);
    const auto make = [&](const QString &name) {
        QFile file(QDir(folder).filePath(name));
        if (!file.open(QIODevice::WriteOnly) || file.write("the person's own") != 16
            || !file.flush())
            return false;
        return file.setFileTime(twoHoursAgo, QFileDevice::FileModificationTime);
    };
    const QStringList lookalikes = {
        QStringLiteral(".photo.png.bom-rotate-user01"),
        QStringLiteral(".photo.png.bom-rotate-user02\n"),
        QLatin1Char('.') + longName + QStringLiteral(".bom-rotate-Ab12Cd"),
        QStringLiteral(".other.png.bom-rotate-AbC123"),
        QStringLiteral(".photo.png.bom-rotate-zz9ZZ0"),
        longName + QStringLiteral("-unrelated.txt"),
    };
    for (const QString &name : lookalikes)
        QVERIFY(make(name));
    const auto names = [&folder]() {
        QStringList all = QDir(folder).entryList(QDir::AllEntries | QDir::Hidden | QDir::System
                                                 | QDir::NoDotAndDotDot);
        all.sort();
        return all;
    };
    QStringList expected = names();

    MainWindow *window = showWindow();
    QVERIFY(window);
    QVERIFY(useFake(window));
    QVERIFY(openPhoto(window, QDir(folder).filePath("photo.png")));
    window->rotateRight();
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    window->nextFile();
    QVERIFY(waitForPhoto(window, QDir(folder).filePath("other.png")));
    PhotoRotation::retryRemovingCopies();
    QTest::qWait(300);
#ifdef BOM_TEST_IMAGEIO
    // And a save by ImageIO itself in that folder
    const QString jpeg = QDir(folder).filePath("IMG_1.jpg");
    QVERIFY(writeImageIOJpeg(jpeg));
    expected.append(QStringLiteral("IMG_1.jpg"));
    expected.sort();
    auto *saver = window->findChild<BomRotationSaver *>();
    saver->setWriter(&QVCocoaFunctions::saveOrientation);
    QVERIFY(openPhoto(window, jpeg));
    auto *toast = window->findChild<BomToast *>();
    toast->dismiss();
    QTRY_VERIFY(!toast->isShowing());
    window->rotateRight();
    QTRY_VERIFY(noteIs(window, MainWindow::rotatedText()));
    QCOMPARE(imageIOOrientation(jpeg), 6);
#endif
    QCOMPARE(names(), expected);
    for (const QString &name : lookalikes)
        QCOMPARE(readFile(QDir(folder).filePath(name)), QByteArray("the person's own"));
    closeWindow(window);

    QCOMPARE(PhotoRotation::copyNamePrefix(QString(50, QLatin1Char('a'))),
             QLatin1Char('.') + QString(40, QLatin1Char('a')));
}

void RotateSaveTests::renderPreviews()
{
    // Off by default: BOM_ROTATE_RENDER_DIR=<folder> writes the two notes over a photo, with the
    // bar up and hidden, in English and Korean (the catalog the tests build, or BOM_RENDER_QM),
    // light and dark. Run with QT_FONT_DPI=72, as the design's points are pixels on macOS.
    const QString outputDir = qEnvironmentVariable("BOM_ROTATE_RENDER_DIR");
    if (outputDir.isEmpty())
        QSKIP("Set BOM_ROTATE_RENDER_DIR to write preview images");
    QVERIFY(QDir().mkpath(outputDir));

    // A made-up landscape (never a real photo): sky, sun and two hills
    QImage landscape(2400, 1600, QImage::Format_RGB32);
    {
        QPainter painter(&landscape);
        painter.setRenderHint(QPainter::Antialiasing);
        QLinearGradient sky(0, 0, 0, 1600);
        sky.setColorAt(0, QColor("#8EB8DE"));
        sky.setColorAt(0.6, QColor("#F3D2B5"));
        painter.fillRect(landscape.rect(), sky);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor("#FBE6A2"));
        painter.drawEllipse(QPointF(1650, 620), 150, 150);
        painter.setBrush(QColor("#5E7F5A"));
        painter.drawEllipse(QRectF(-600, 1050, 2400, 1400));
        painter.setBrush(QColor("#3F5E45"));
        painter.drawEllipse(QRectF(900, 1150, 2600, 1300));
    }

    const auto save = [&](QWidget *widget, const QString &name) {
        QImage image(widget->size() * 2, QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(2);
        image.fill(Qt::transparent);
        widget->render(&image);
        return image.save(QDir(outputDir).filePath(name));
    };

    int index = 0;
    for (const QString &language : { QStringLiteral("en"), QStringLiteral("ko") }) {
        QTranslator translator;
        if (language == QLatin1String("ko")) {
            if (!loadKorean(translator))
                continue;
            QCoreApplication::installTranslator(&translator);
        }
        for (const int appearance : { 1, 2 }) {
            setOption("appearance", appearance);
            const QString theme = appearance == 1 ? "light" : "dark";
            for (const QSize &size : { QSize(1440, 900), QSize(760, 540) }) {
                for (const bool saved : { true, false }) {
                    const QString folder =
                            dataDir.filePath(QStringLiteral("render-%1").arg(++index));
                    QDir().mkpath(folder);
                    QStringList photos;
                    for (int i = 0; i < 9; ++i) {
                        const QString path =
                                QDir(folder).filePath(QStringLiteral("IMG_%1.png").arg(4201 + i));
                        QVERIFY(landscape.save(path));
                        photos << path;
                    }
                    fake.reset();
                    {
                        QMutexLocker locker(&fake.mutex);
                        fake.answer = saved ? Status::Saved : Status::ReadOnly;
                    }
                    MainWindow *window = showWindow(size);
                    QVERIFY(window);
                    useFake(window, 10);
                    QVERIFY(openPhoto(window, photos.at(2)));
                    // Turned twice, so the photo stays a landscape
                    window->rotateRight();
                    window->rotateRight();
                    QTRY_VERIFY(noteIs(window,
                                       saved ? MainWindow::rotatedText()
                                             : MainWindow::notSavedRotatedText()));
                    const QString stem = QStringLiteral("rotate-%1-%2-%3-%4x%5")
                                                 .arg(saved ? "saved" : "unsaved", language, theme)
                                                 .arg(size.width())
                                                 .arg(size.height());
                    QVERIFY(save(window, stem + QStringLiteral("-nobar.png")));
                    auto *bar = window->findChild<BomControlBar *>();
                    bar->reveal();
                    QTRY_VERIFY(bar->isRevealed());
                    QCoreApplication::processEvents();
                    QVERIFY(save(window, stem + QStringLiteral("-bar.png")));
                    closeWindow(window);
                }
            }
        }
        if (language == QLatin1String("ko"))
            QCoreApplication::removeTranslator(&translator);
    }
    setOption("appearance", QVariant());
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
    RotateSaveTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "tst_rotatesavetests.moc"
