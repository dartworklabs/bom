#include <QtTest>
#include <QScopeGuard>

#include "actionmanager.h"
#include "bomcontrolbar.h"
#include "bominfopanel.h"
#include "bompillbutton.h"
#include "bomtheme.h"
#include "mainwindow.h"
#include "openwith.h"
#include "photometadata.h"
#include "qvapplication.h"
#include "qvgraphicsview.h"

#include <QAbstractButton>
#include <QDialog>
#include <QGraphicsPixmapItem>
#include <QGraphicsScene>
#include <QImageReader>
#include <QBuffer>
#include <QLabel>
#include <QLayout>
#include <QMenu>
#include <QMutex>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QTranslator>
#include <QWaitCondition>
#include <QWindow>
#include <QtMath>

#include <atomic>
#include <cstdio>
#include <functional>
#include <memory>

#ifdef Q_OS_UNIX
#  include <time.h>
#endif

namespace {

// Stands in for ImageIO: metadata by file name, reads that wait until released, and a record of
// what was read. The panel reads on a worker thread.
struct FakeMetadata
{
    QMutex mutex;
    QWaitCondition released;
    QHash<QString, PhotoMetadata> byName;
    QSet<QString> held;
    QStringList reads;
    int delayMsec = 0;

    PhotoMetadata read(const QString &path)
    {
        const QString name = QFileInfo(path).fileName();
        QMutexLocker locker(&mutex);
        reads.append(name);
        while (held.contains(name))
            released.wait(&mutex);
        const int delay = delayMsec;
        const PhotoMetadata metadata = byName.value(name);
        locker.unlock();
        if (delay > 0)
            QThread::msleep(static_cast<unsigned long>(delay));
        return metadata;
    }

    void set(const QString &name, const PhotoMetadata &metadata)
    {
        QMutexLocker locker(&mutex);
        byName.insert(name, metadata);
    }

    void hold(const QString &name)
    {
        QMutexLocker locker(&mutex);
        held.insert(name);
    }

    void release(const QString &name)
    {
        QMutexLocker locker(&mutex);
        held.remove(name);
        released.wakeAll();
    }

    void releaseAll()
    {
        QMutexLocker locker(&mutex);
        held.clear();
        released.wakeAll();
    }

    QStringList readsSoFar()
    {
        QMutexLocker locker(&mutex);
        return reads;
    }

    void setDelay(int msec)
    {
        QMutexLocker locker(&mutex);
        delayMsec = msec;
    }
};

// Stands in for the place lookup: keeps each request until the test answers it, and notes the
// ones cancelled
struct FakeGeocoder
{
    struct Request
    {
        double latitude;
        double longitude;
        QString language;
        std::function<void(const QString &)> done;
        bool cancelled = false;
    };
    QList<Request> requests;

    int cancelledCount() const
    {
        int count = 0;
        for (const Request &request : requests)
            count += request.cancelled ? 1 : 0;
        return count;
    }
};

PhotoMetadata metadataWith(const QString &camera, const QDateTime &taken = {})
{
    PhotoMetadata metadata;
    metadata.camera = camera;
    metadata.taken = taken;
    return metadata;
}

PhotoMetadata metadataAt(double latitude, double longitude, const QString &camera = {})
{
    PhotoMetadata metadata;
    metadata.camera = camera;
    metadata.hasLocation = true;
    metadata.latitude = latitude;
    metadata.longitude = longitude;
    return metadata;
}

// A narrow no-break space (CLDR's before AM/PM since 42) reads as a space
QString plainSpaces(QString text)
{
    text.replace(QChar(0x202F), QLatin1Char(' '));
    text.replace(QChar(0x00A0), QLatin1Char(' '));
    return text;
}

// What the panel shows, for following it as it changes
struct Snapshot
{
    QString title;
    QStringList rows;

    bool has(const QString &text) const
    {
        for (const QString &row : rows) {
            if (row.contains(text))
                return true;
        }
        return false;
    }
};

Snapshot snapshotOf(const BomInfoPanel *panel)
{
    Snapshot snapshot;
    snapshot.title = panel->titleText();
    const auto rows = panel->rows();
    for (const auto &row : rows)
        snapshot.rows.append(row.label + QStringLiteral(": ") + row.value);
    return snapshot;
}

// The File menu's Show in Finder (Show in Explorer, Open Containing Folder) without its mnemonic
QString menuFolderText()
{
    const QAction *action = qvApp->getActionManager().getAction("opencontainingfolder");
    return action ? BomInfoPanel::withoutMnemonic(action->text()) : QString();
}

// The pills under the rows: 32 high, the folder pill from 24, Share… 8 after it on the same line
// or 8 below it from 24; within the 24 padding, apart, whole inside the panel
void checkPills(const BomInfoPanel *panel)
{
    const QRect folder = panel->folderButton()->geometry();
    const QRect share = panel->shareButton()->geometry();
    QCOMPARE(folder.height(), 32);
    QCOMPARE(share.height(), 32);
    QCOMPARE(folder.left(), 24);
    const bool sideBySide = share.top() == folder.top();
    if (sideBySide)
        QCOMPARE(share.left(), folder.right() + 1 + 8);
    else
        QCOMPARE(share.topLeft(), QPoint(24, folder.bottom() + 1 + 8));
    QVERIFY(!folder.intersects(share));
    for (const QRect &pill : { folder, share }) {
        QVERIFY2(pill.right() + 1 <= 300 - 24, qPrintable(QString::number(pill.right())));
        QVERIFY(QRect(QPoint(), panel->size()).contains(pill));
    }
    // Their words fit them, in the font they are painted in, with at least 10 on each side
    for (const QAbstractButton *button : { panel->folderButton(), panel->shareButton() }) {
        const auto *pill = static_cast<const BomPillButton *>(button);
        const QFontMetricsF painted(pill->labelFont(), pill);
        QVERIFY2(painted.horizontalAdvance(pill->text()) + 2 * 10 <= pill->width() + 1,
                 qPrintable(pill->text()));
        QVERIFY2(pill->labelledSizeHint().width() <= pill->width(), qPrintable(pill->text()));
    }
}

QStringList labelsOf(const BomInfoPanel *panel)
{
    QStringList labels;
    const auto rows = panel->rows();
    for (const auto &row : rows)
        labels.append(row.label);
    return labels;
}

QString valueOf(const BomInfoPanel *panel, const QString &label)
{
    const auto rows = panel->rows();
    for (const auto &row : rows) {
        if (row.label == label)
            return row.value;
    }
    return {};
}

// Counts the paint events a widget gets
class PaintCounter : public QObject
{
public:
    int paints = 0;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        Q_UNUSED(watched)
        if (event->type() == QEvent::Paint)
            ++paints;
        return false;
    }
};

// A visible popup menu, if there is one
QMenu *visibleMenu()
{
    const auto widgets = QApplication::topLevelWidgets();
    for (QWidget *widget : widgets) {
        if (auto *menu = qobject_cast<QMenu *>(widget)) {
            if (menu->isVisible())
                return menu;
        }
    }
    return nullptr;
}

} // namespace

class InfoPanelTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();

    void panelGeometry_data();
    void panelGeometry();
    void titleElidesInTheMiddle();
    void photoInsetAndBarCentring();
    void barFitsNarrowWindowWithPanel();
    void panelFitsShortWindows();
    void toggleFromBarMenuShortcutAndClose();
    void dateTakenOrModified();
    void takenDateTimeFromExif_data();
    void takenDateTimeFromExif();
    void megapixels_data();
    void megapixels();
    void fileSize_data();
    void fileSize();
    void menuWordsWithoutMnemonic_data();
    void menuWordsWithoutMnemonic();
    void pillsWrapWhenTheyDontFit();
    void pillWordsFitTheRoom();
    void pillsRefitWhenTheFontChanges();
    void cameraName_data();
    void cameraName();
    void coordinates_data();
    void coordinates();
    void dateInUiLanguage();
    void panelInKorean();
    void staleMetadataIgnored();
    void actionsFollowTheShownPhoto();
    void stuckReadDoesNotHoldUpTheNext();
    void closingWithAReadUnderWay();
    void placeLookupsOnlyWhileOnScreen();
    void cancelledAnswerAfterReopening();
    void noLookupWhileMinimized();
    void shareOtherActsOnThePanelsPhoto();
    void menuAndShortcutFollowTheRoom();
    void staleOrClosedPlaceLookupIgnored();
    void noFlickerWithinTheHold();
    void slowReadShowsWhatIsKnownFirst();
    void failedFileShowsWhatIsKnown();
    void hiddenWhileTheWindowIsEmpty();
    void themeSwitchRepaints();
    void namesAndKeyboard();
    void pillsAndLink();
    void fullScreen();
    void notKeptForNewWindows();
    void sizeAsThePhotoShows();
    void noTestPoseInOrdinaryBuilds();
    void renderPreviews();

private:
    static void setOption(const QString &key, const QVariant &value);
    static void closeWindow(MainWindow *window);
    // A shown window with the bar's waits out of the way
    static MainWindow *showWindow(const QSize &size);
    static bool openPhoto(MainWindow *window, const QString &path);
    static BomInfoPanel *panelOf(MainWindow *window);
    // Puts the stand-ins for the metadata and the place lookup in the window's panel
    void useFakes(MainWindow *window, int holdMsec = BomInfoPanel::HoldMsec,
                  int geocodeDelayMsec = 0);
    // Writes a photo of that size into a folder of the test's own
    QString makePhoto(const QString &folder, const QString &name, const QSize &size = QSize(64, 48),
                      const char *format = "PNG");
    // The colour at a point of a widget as it renders, in logical pixels
    static QColor colorAt(QWidget *widget, const QPoint &point);
    // Bom's Korean catalog, when the build has it
    static bool loadKorean(QTranslator &translator);

    QTemporaryDir dataDir;
    std::shared_ptr<FakeMetadata> fake;
    std::shared_ptr<FakeGeocoder> geocoder;
};

void InfoPanelTests::setOption(const QString &key, const QVariant &value)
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

void InfoPanelTests::closeWindow(MainWindow *window)
{
    auto &actionManager = qvApp->getActionManager();
    const auto menus = window->findChildren<QMenu *>();
    for (const QMenu *menu : menus)
        actionManager.untrackClonedActions(menu);
    actionManager.untrackClonedActions(window->menuBar());
    qvApp->deleteFromLastActiveWindows(window);
    delete window;
}

MainWindow *InfoPanelTests::showWindow(const QSize &size)
{
    auto *window = new MainWindow;
    window->resize(size);
    window->show();
    if (!QTest::qWaitForWindowExposed(window))
        return nullptr;
    window->findChild<BomControlBar *>()->setTimings(10000, 10000, 0);
    return window;
}

bool InfoPanelTests::openPhoto(MainWindow *window, const QString &path)
{
    window->openFile(path);
    return QTest::qWaitFor(
            [&]() {
                const auto &details = window->getCurrentFileDetails();
                return (details.isPixmapLoaded || details.errorData.hasError)
                        && details.fileInfo.absoluteFilePath()
                        == QFileInfo(path).absoluteFilePath();
            },
            5000);
}

BomInfoPanel *InfoPanelTests::panelOf(MainWindow *window)
{
    return window->findChild<BomInfoPanel *>();
}

void InfoPanelTests::useFakes(MainWindow *window, int holdMsec, int geocodeDelayMsec)
{
    BomInfoPanel *panel = panelOf(window);
    const std::shared_ptr<FakeMetadata> metadata = fake;
    panel->setMetadataReader([metadata](const QString &path) { return metadata->read(path); });
    const std::shared_ptr<FakeGeocoder> places = geocoder;
    panel->setGeocoder([places](double latitude, double longitude, const QString &language,
                                const std::function<void(const QString &)> &done) {
        const int index = static_cast<int>(places->requests.size());
        places->requests.append({ latitude, longitude, language, done, false });
        return std::function<void()>(
                [places, index]() { places->requests[index].cancelled = true; });
    });
    panel->setTimings(holdMsec, geocodeDelayMsec);
}

QString InfoPanelTests::makePhoto(const QString &folder, const QString &name, const QSize &size,
                                  const char *format)
{
    const QString directory = dataDir.filePath(folder);
    QDir().mkpath(directory);
    QImage image(size, QImage::Format_RGB32);
    image.fill(QColor::fromHsv(static_cast<int>(qHash(name) % 360), 90, 200));
    const QString path = QDir(directory).filePath(name);
    if (!image.save(path, format))
        return {};
    return path;
}

QColor InfoPanelTests::colorAt(QWidget *widget, const QPoint &point)
{
    const QImage image = widget->grab().toImage();
    const qreal ratio = image.devicePixelRatio();
    return image.pixelColor(qFloor(point.x() * ratio), qFloor(point.y() * ratio));
}

bool InfoPanelTests::loadKorean(QTranslator &translator)
{
#ifdef KO_CATALOG_QM
    return translator.load(QStringLiteral(KO_CATALOG_QM));
#else
    Q_UNUSED(translator)
    return false;
#endif
}

void InfoPanelTests::initTestCase()
{
#ifdef Q_OS_UNIX
    // main() put the tests in Los Angeles' time, which skips 2:00-3:00 on 2026-03-08
    QCOMPARE(QDateTime(QDate(2026, 3, 8), QTime(2, 30)).time(), QTime(3, 30));
#endif
    // main() points QSettings at a temporary INI file before the application reads any settings
    QCOMPARE(QSettings::defaultFormat(), QSettings::IniFormat);
    QSettings settings;
    QCOMPARE(settings.format(), QSettings::IniFormat);
    QVERIFY(!settings.fileName().contains("Library/Preferences"));
    QVERIFY(dataDir.isValid());
}

void InfoPanelTests::init()
{
    {
        QSettings settings;
        settings.remove("options");
    }
    // There is no display to ask for a color space
    setOption("colorspaceconversion", 2);
    fake = std::make_shared<FakeMetadata>();
    geocoder = std::make_shared<FakeGeocoder>();
}

void InfoPanelTests::cleanup()
{
    // A read left waiting would hold its worker thread
    if (fake)
        fake->releaseAll();
    QLocale::setDefault(QLocale::c());
}

void InfoPanelTests::panelGeometry_data()
{
    QTest::addColumn<QSize>("size");
    QTest::addColumn<int>("appearance");
    QTest::newRow("1440x900 light") << QSize(1440, 900) << 1;
    QTest::newRow("760x540 dark") << QSize(760, 540) << 2;
}

void InfoPanelTests::panelGeometry()
{
    QFETCH(QSize, size);
    QFETCH(int, appearance);
    setOption("appearance", appearance);

    const QString photo = makePhoto("geometry", "PHOTO_4203.JPG", QSize(2976, 1600), "JPEG");
    fake->set("PHOTO_4203.JPG", metadataAt(37.5665, 126.978, QStringLiteral("Canon EOS R5")));
    MainWindow *window = showWindow(size);
    QVERIFY(window);
    useFakes(window);
    QVERIFY(openPhoto(window, photo));
    window->setInfoPanelOpen(true);
    BomInfoPanel *panel = panelOf(window);
    QTRY_VERIFY(panel->isShown());
    QVERIFY(panel->isVisible());

    // 300 wide down the right of the view, as tall as it (spec §6.3)
    auto *graphicsView = window->findChild<QVGraphicsView *>();
    const QRect viewport = graphicsView->viewport()->geometry();
    QCOMPARE(panel->geometry(),
             QRect(viewport.left() + viewport.width() - 300, viewport.top(), 300,
                   viewport.height()));
    QCOMPARE(panel->topInset(), 0);

    // Canvas, with a hairline down its left edge
    const BomTheme::Palette colors = BomTheme::palette();
    const int middle = panel->height() / 2;
    const QColor edge = colorAt(panel, QPoint(0, middle));
    const qreal alpha = colors.hairline.alphaF();
    const auto blend = [&](int canvas, int line) {
        return qRound(canvas * (1 - alpha) + line * alpha);
    };
    QVERIFY2(qAbs(edge.red() - blend(colors.canvas.red(), colors.hairline.red())) <= 1,
             qPrintable(edge.name()));
    QCOMPARE(colorAt(panel, QPoint(1, middle)), colors.canvas);
    QCOMPARE(colorAt(panel, QPoint(150, panel->height() - 4)), colors.canvas);

    // The rows: date, size, file, camera, place, folder; labels 50 apart, values 20 below them
    QCOMPARE(
            labelsOf(panel),
            QStringList({ "Date Modified", "Dimensions", "File", "Camera", "Location", "Folder" }));
    QCOMPARE(valueOf(panel, "Dimensions"), QStringLiteral("2976 × 1600 · 4.8 MP"));
    QVERIFY2(valueOf(panel, "File").startsWith(QStringLiteral("JPEG · ")),
             qPrintable(valueOf(panel, "File")));
    QCOMPARE(valueOf(panel, "Location"), QStringLiteral("37.5665° N, 126.9780° E"));
    QCOMPARE(valueOf(panel, "Folder"), QStringLiteral("geometry"));
    const QList<int> labels = panel->labelBaselines();
    const QList<int> values = panel->valueBaselines();
    QCOMPARE(labels.size(), 6);
    QCOMPARE(labels.first() - panel->titleBaseline(), 44);
    for (int i = 0; i < labels.size(); ++i) {
        QCOMPARE(values.at(i) - labels.at(i), 20);
        if (i > 0)
            QCOMPARE(labels.at(i) - labels.at(i - 1), 50);
    }

    // 24 inside: the title's capitals start 24 below the top, and the ink of the title, the
    // labels and the values, and the pills, start 24 from the left
    const QImage image = panel->grab().toImage();
    const qreal ratio = image.devicePixelRatio();
    const QColor canvas = colors.canvas;
    const auto inked = [&](int x, int y) {
        const QColor color = image.pixelColor(x, y);
        return qAbs(color.lightness() - canvas.lightness()) > 40;
    };
    const auto firstInkLeft = [&](int top, int bottom) {
        for (int x = qRound(4 * ratio); x < image.width(); ++x) {
            for (int y = qRound(top * ratio); y < qRound(bottom * ratio); ++y) {
                if (inked(x, y))
                    return x / ratio;
            }
        }
        return -1.0;
    };
    const int titleBaseline = panel->titleBaseline();
    int titleTop = -1;
    for (int y = qRound(4 * ratio); y < qRound(titleBaseline * ratio) && titleTop < 0; ++y) {
        for (int x = qRound(24 * ratio); x < qRound(200 * ratio); ++x) {
            if (inked(x, y)) {
                titleTop = y;
                break;
            }
        }
    }
    // (within the antialiasing and the overshoot of round capitals, which differ by font)
    QVERIFY2(qAbs(titleTop / ratio - 24) <= 2, qPrintable(QString::number(titleTop / ratio)));
    const qreal titleLeft = firstInkLeft(titleBaseline - 14, titleBaseline);
    QVERIFY2(titleLeft >= 24 && titleLeft < 26.5, qPrintable(QString::number(titleLeft)));
    for (int i = 0; i < labels.size(); ++i) {
        const qreal labelLeft = firstInkLeft(labels.at(i) - 9, labels.at(i));
        const qreal valueLeft = firstInkLeft(values.at(i) - 10, values.at(i));
        QVERIFY2(labelLeft >= 24 && labelLeft < 26.5, qPrintable(QString::number(labelLeft)));
        QVERIFY2(valueLeft >= 24 && valueLeft < 26.5, qPrintable(QString::number(valueLeft)));
    }

    // The close button: round, its × in the middle of the title's capitals and ending at the right
    // padding
    QAbstractButton *close = panel->closeButton();
    QCOMPARE(close->size(), QSize(28, 28));
    const QFontMetricsF heading(BomTheme::font(panel, 17, 600, -0.02), panel);
    QVERIFY(qAbs(close->geometry().center().y() + 0.5 - (titleBaseline - heading.capHeight() / 2))
            <= 1);
    int crossRight = -1;
    for (int x = image.width() - 1; x >= 0 && crossRight < 0; --x) {
        for (int y = qRound(close->y() * ratio); y < qRound((close->y() + 28) * ratio); ++y) {
            if (inked(x, y) || qAbs(image.pixelColor(x, y).lightness() - canvas.lightness()) > 20) {
                crossRight = x;
                break;
            }
        }
    }
    QVERIFY2(qAbs((crossRight + 1) / ratio - 276) <= 1,
             qPrintable(QString::number((crossRight + 1) / ratio)));

    // "Show in Maps" on the Location label's line, ending at the right padding
    QAbstractButton *link = panel->mapsLink();
    QVERIFY(link->isVisible());
    QCOMPARE(link->geometry().right() + 1 - 4, 276);
    QVERIFY(qAbs(link->geometry().center().y() - (labels.at(4) - 4)) <= 6);

    // The pills 26 below the last value, 32 high, from 24; Share… 8 after Show in Finder on the
    // same line, or 8 below it from 24 where the two don't fit side by side (the folder pill's
    // words differ by system and language). Either way within the 24 padding, apart, whole.
    checkPills(panel);
    QCOMPARE(panel->folderButton()->geometry().topLeft(), QPoint(24, values.last() + 26));

    // In the window: the bar's Info is on
    QVERIFY(window->findChild<BomControlBar *>()->isInfoOpen());

    closeWindow(window);
    setOption("appearance", QVariant());
}

void InfoPanelTests::titleElidesInTheMiddle()
{
    const QString name = QStringLiteral(
            "A very long name for a photo of the sea at dusk, taken from the pier 2026.jpg");
    const QString photo = makePhoto("elide", name);
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window);
    QVERIFY(openPhoto(window, photo));
    window->setInfoPanelOpen(true);
    BomInfoPanel *panel = panelOf(window);
    QTRY_VERIFY(panel->isShown());

    // Shortened in the middle, as the title's font shortens it in the room up to the close button
    // (how much of each end shows depends on the system's fonts)
    const QString title = panel->titleText();
    auto *line = panel->findChild<QLabel *>(QStringLiteral("infoTitle"));
    QVERIFY(line);
    const QFontMetricsF metrics(BomTheme::font(panel, 17, 600, -0.02), panel);
    QCOMPARE(line->font(), BomTheme::font(panel, 17, 600, -0.02));
    QCOMPARE(title, metrics.elidedText(name, Qt::ElideMiddle, line->width()));
    QVERIFY2(title.contains(QChar(0x2026)), qPrintable(title));
    QVERIFY2(title.at(0) == name.at(0) && title.endsWith(QStringLiteral("jpg")), qPrintable(title));
    QCOMPARE(line->text(), name);
    QCOMPARE(line->toolTip(), name);
    QVERIFY(line->geometry().right() < panel->closeButton()->x());
    QVERIFY(metrics.horizontalAdvance(title) <= line->width());

    // A short name shows whole, without a tooltip
    const QString shortPhoto = makePhoto("elide", "IMG_4203.jpg");
    QVERIFY(openPhoto(window, shortPhoto));
    QTRY_COMPARE(panel->titleText(), QStringLiteral("IMG_4203.jpg"));
    QVERIFY(line->toolTip().isEmpty());
    closeWindow(window);
}

void InfoPanelTests::photoInsetAndBarCentring()
{
    const QString photo = makePhoto("inset", "wide.png", QSize(1600, 900));
    MainWindow *window = showWindow(QSize(1440, 900));
    QVERIFY(window);
    useFakes(window);
    QVERIFY(openPhoto(window, photo));
    auto *graphicsView = window->findChild<QVGraphicsView *>();
    auto *bar = window->findChild<BomControlBar *>();
    const QRect viewport = graphicsView->viewport()->geometry();
    QCOMPARE(graphicsView->contentInsets(), QMargins());

    const auto photoRect = [&]() {
        const auto items = graphicsView->scene()->items();
        for (QGraphicsItem *item : items) {
            if (auto *pixmap = dynamic_cast<QGraphicsPixmapItem *>(item))
                return graphicsView->mapFromScene(pixmap->sceneBoundingRect()).boundingRect();
        }
        return QRect();
    };

    // Open: the photo keeps 300 clear on the right and centres in the rest, and so does the bar
    window->setInfoPanelOpen(true);
    BomInfoPanel *panel = panelOf(window);
    QTRY_VERIFY(panel->isShown());
    QCOMPARE(graphicsView->contentInsets(), QMargins(0, 0, 300, 0));
    const QRect area = graphicsView->contentRect();
    QCOMPARE(area.width(), viewport.width() - 300);
    QCOMPARE(area.right() + 1, panel->geometry().left());
    QCOMPARE(bar->area(), area);
    QTRY_VERIFY(!photoRect().isEmpty());
    const QRect shown = photoRect();
    // Fitted to the area, overhanging by a few pixels as the view always has (2 a side, and the
    // rounding of the mapped rectangle), and centred
    const QString where = QStringLiteral("photo %1,%2 %3x%4 in area %5,%6 %7x%8")
                                  .arg(shown.x())
                                  .arg(shown.y())
                                  .arg(shown.width())
                                  .arg(shown.height())
                                  .arg(area.x())
                                  .arg(area.y())
                                  .arg(area.width())
                                  .arg(area.height());
    QVERIFY2(shown.left() >= area.left() - 3 && shown.right() <= area.right() + 3,
             qPrintable(where));
    QVERIFY2(qAbs(shown.width() - area.width()) <= 6, qPrintable(where));
    QVERIFY2(qAbs((shown.left() + shown.right()) - (area.left() + area.right())) <= 4,
             qPrintable(where));
    const QRect barRect = bar->barRect();
    QVERIFY(qAbs((barRect.left() - area.left()) - (area.right() + 1 - barRect.right() - 1)) <= 1);
    QVERIFY(barRect.right() + 16 < panel->geometry().left());
    QCOMPARE(bar->layoutMode(), BomControlBar::Layout::Labelled);

    // Closed: the whole view again
    window->setInfoPanelOpen(false);
    QTRY_VERIFY(!panel->isVisible());
    QCOMPARE(graphicsView->contentInsets(), QMargins());
    QCOMPARE(bar->area(), graphicsView->contentRect());
    QVERIFY(qAbs(bar->barRect().center().x() - viewport.center().x()) <= 1);
    closeWindow(window);
}

void InfoPanelTests::barFitsNarrowWindowWithPanel()
{
    // Review Focus: with the panel open, at every window width down to the smallest, the panel
    // shows only beside a photo area that holds the icons-only bar (a view 300 + 324 wide), whole
    // and with its close button inside it; the bar never lies on it nor leaves the photo area
    // (16 a side, 20 above the bottom). Narrower, the panel leaves the screen, the photo has the
    // whole view and the bar's Info shows off; it comes back when the window widens again.
    const QString photo = makePhoto("narrow", "narrow.png", QSize(800, 600));
    MainWindow *window = showWindow(QSize(1440, 600));
    QVERIFY(window);
    useFakes(window);
    QVERIFY(openPhoto(window, photo));
    window->setInfoPanelOpen(true);
    BomInfoPanel *panel = panelOf(window);
    QTRY_VERIFY(panel->isShown());
    auto *graphicsView = window->findChild<QVGraphicsView *>();
    auto *bar = window->findChild<BomControlBar *>();
    QAbstractButton *info = bar->button(BomControlBar::Button::Info);

    window->resize(1, 600);
    QTest::qWait(50);
    const int smallest = window->width();
    QVERIFY(smallest < 300);
    qInfo("Smallest window %d wide, view %d wide", smallest, graphicsView->width());

    int firstShown = -1;
    int firstPanel = -1;
    int firstLabelled = -1;
    const auto check = [&](int width) {
        window->resize(width, 600);
        QCoreApplication::processEvents();
        if (window->width() != width)
            QTRY_COMPARE(window->width(), width);
        const QString where = QStringLiteral("window %1").arg(width);
        const QRect viewport = graphicsView->viewport()->geometry();
        const QRect panelRect = panel->geometry();
        const QRect area = graphicsView->contentRect();
        QVERIFY2(window->isInfoPanelOpen(), qPrintable(where));
        QVERIFY2(bar->area() == area, qPrintable(where));

        const bool room = viewport.width() >= 624;
        QVERIFY2(panel->isShown() == room, qPrintable(where));
        QVERIFY2(panel->isVisible() == room, qPrintable(where));
        QVERIFY2(bar->isInfoOpen() == room, qPrintable(where));
        QVERIFY2(info->isEnabled() == room, qPrintable(where));
        if (room) {
            if (firstPanel < 0)
                firstPanel = width;
            // 300 wide at the right, whole; the photo area left of it, as wide as the bar needs
            QVERIFY2(panelRect
                             == QRect(viewport.right() + 1 - 300, viewport.top(), 300,
                                      viewport.height()),
                     qPrintable(where));
            QVERIFY2(area.right() + 1 == panelRect.left(), qPrintable(where));
            QVERIFY2(area.width() >= 324, qPrintable(where));
            // The close button whole inside the panel, and the title clear of it
            const QRect close = panel->closeButton()->geometry();
            QVERIFY2(QRect(QPoint(), panelRect.size()).contains(close), qPrintable(where));
            QVERIFY2(panel->findChild<QLabel *>(QStringLiteral("infoTitle"))->geometry().right()
                             < close.left(),
                     qPrintable(where));
        } else {
            // Off the screen, still open: the photo has the whole view
            QVERIFY2(graphicsView->contentInsets() == QMargins(), qPrintable(where));
            QVERIFY2(area == viewport, qPrintable(where));
        }

        if (bar->layoutMode() == BomControlBar::Layout::Hidden) {
            QVERIFY2(bar->isHidden(), qPrintable(where));
            return;
        }
        if (firstShown < 0)
            firstShown = width;
        if (firstLabelled < 0 && room && bar->layoutMode() == BomControlBar::Layout::Labelled)
            firstLabelled = width;
        const QRect barRect = bar->barRect();
        if (room)
            QVERIFY2(!barRect.intersects(panelRect), qPrintable(where));
        QVERIFY2(barRect.left() >= area.left() + 16, qPrintable(where));
        QVERIFY2(barRect.right() <= area.right() - 16, qPrintable(where));
        QVERIFY2(barRect.bottom() + 1 == area.bottom() + 1 - 20, qPrintable(where));
        QVERIFY2(viewport.contains(barRect), qPrintable(where));
        // Words only where the window is 660 wide and the area has room for them
        if (width < 660)
            QVERIFY2(bar->layoutMode() != BomControlBar::Layout::Labelled, qPrintable(where));
        // Whatever layout the bar takes (beside the panel the compact one too, where the words and
        // gaps don't fit), every button it shows lies whole inside it, apart from the others
        const QRect inside(QPoint(), barRect.size());
        QList<QRect> parts;
        for (BomControlBar::Button button :
             { BomControlBar::Button::Previous, BomControlBar::Button::Next,
               BomControlBar::Button::Rotate, BomControlBar::Button::Share,
               BomControlBar::Button::Delete, BomControlBar::Button::Info }) {
            if (!bar->button(button)->isHidden())
                parts.append(bar->button(button)->geometry());
        }
        if (!bar->positionRect().isEmpty())
            parts.append(bar->positionRect());
        for (int i = 0; i < parts.size(); ++i) {
            QVERIFY2(inside.contains(parts.at(i)), qPrintable(where));
            for (int j = i + 1; j < parts.size(); ++j)
                QVERIFY2(!parts.at(i).intersects(parts.at(j)), qPrintable(where));
        }
        QVERIFY2(!bar->button(BomControlBar::Button::Previous)->isHidden(), qPrintable(where));
        QVERIFY2(!bar->button(BomControlBar::Button::Next)->isHidden(), qPrintable(where));
    };
    for (int width = smallest; width <= 1440; width += width < 900 ? 1 : 9) {
        check(width);
        if (QTest::currentTestFailed())
            break;
    }
    // Narrow again and back: it leaves and comes back, still open
    for (int width : { 1000, 500, 300, 700, 1440 }) {
        check(width);
        if (QTest::currentTestFailed())
            break;
    }
    qInfo("The panel shows from a %d-wide window; the bar from %d, with words beside the panel "
          "from %d",
          firstPanel, firstShown, firstLabelled);
    QVERIFY(firstPanel > 600);
    closeWindow(window);
}

void InfoPanelTests::panelFitsShortWindows()
{
    // In a short window the panel shows what fits whole: its close button and title always (it
    // doesn't show at all without room for them), then the rows and pills that fit, none cut
    const QString photo = makePhoto("short", "short.png", QSize(800, 600));
    fake->set("short.png", metadataAt(37.5665, 126.978, QStringLiteral("Camera")));
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window);
    QVERIFY(openPhoto(window, photo));
    window->setInfoPanelOpen(true);
    BomInfoPanel *panel = panelOf(window);
    QTRY_VERIFY(panel->isShown());
    QTRY_VERIFY(panel->mapsLink()->isVisible());
    auto *graphicsView = window->findChild<QVGraphicsView *>();

    window->resize(1000, 1);
    QTest::qWait(50);
    const int smallest = window->height();
    for (int height = smallest; height <= 700; height += 3) {
        window->resize(1000, height);
        QCoreApplication::processEvents();
        if (window->height() != height)
            QTRY_COMPARE(window->height(), height);
        const QString where = QStringLiteral("window height %1").arg(height);
        const QRect viewport = graphicsView->viewport()->geometry();
        const bool room = viewport.height() >= panel->topInset() + 76;
        QVERIFY2(panel->isShown() == room, qPrintable(where));
        if (!room)
            continue;
        const QRect inside(QPoint(), panel->size());
        const auto children = panel->findChildren<QWidget *>();
        for (const QWidget *child : children) {
            if (child->isVisibleTo(panel))
                QVERIFY2(inside.contains(child->geometry()),
                         qPrintable(where + QStringLiteral(": ") + child->objectName()));
        }
        QVERIFY2(panel->closeButton()->isVisibleTo(panel), qPrintable(where));
        if (QTest::currentTestFailed())
            break;
    }
    // Tall again: everything back
    QVERIFY(panel->mapsLink()->isVisible());
    QVERIFY(panel->folderButton()->isVisible());
    closeWindow(window);
}
void InfoPanelTests::toggleFromBarMenuShortcutAndClose()
{
    const QString photo = makePhoto("toggle", "toggle.png");
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window);
    QVERIFY(openPhoto(window, photo));
    BomInfoPanel *panel = panelOf(window);
    auto *bar = window->findChild<BomControlBar *>();
    QAbstractButton *info = bar->button(BomControlBar::Button::Info);
    QVERIFY(!window->isInfoPanelOpen());
    QVERIFY(!panel->isVisible());

    // The bar's Info, both ways, and it looks "on" while the panel is open
    info->click();
    QVERIFY(window->isInfoPanelOpen());
    QVERIFY(bar->isInfoOpen());
    QTRY_VERIFY(panel->isVisible());
    info->click();
    QVERIFY(!window->isInfoPanelOpen());
    QVERIFY(!bar->isInfoOpen());
    QVERIFY(!panel->isVisible());

    // The File menu's item
    QAction *menuItem = nullptr;
    const auto menuActions = ActionManager::getAllNestedActions(window->menuBar()->actions());
    for (QAction *action : menuActions) {
        if (action->data().toStringList().value(0) == QLatin1String("showfileinfo"))
            menuItem = action;
    }
    QVERIFY(menuItem);
    QVERIFY(menuItem->isEnabled());
    ActionManager::actionTriggered(menuItem, window);
    QVERIFY(window->isInfoPanelOpen());
    QVERIFY(bar->isInfoOpen());
    QTRY_VERIFY(panel->isVisible());
    ActionManager::actionTriggered(menuItem, window);
    QVERIFY(!window->isInfoPanelOpen());
    QVERIFY(!bar->isInfoOpen());

    // Its shortcut (I), on the window
    window->activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(window));
    const QKeySequence shortcut = qvApp->getActionManager().getAction("showfileinfo")->shortcut();
    QCOMPARE(shortcut, QKeySequence(Qt::Key_I));
    QTest::keyClick(window, Qt::Key_I);
    QTRY_VERIFY(window->isInfoPanelOpen());
    QVERIFY(bar->isInfoOpen());
    QTRY_VERIFY(panel->isVisible());
    QCOMPARE(panel->closeButton()->toolTip(), QStringLiteral("Close (I)"));

    // Its close button
    panel->closeButton()->click();
    QVERIFY(!window->isInfoPanelOpen());
    QVERIFY(!bar->isInfoOpen());
    QVERIFY(!panel->isVisible());
    QTest::keyClick(window, Qt::Key_I);
    QTRY_VERIFY(window->isInfoPanelOpen());
    QTest::keyClick(window, Qt::Key_I);
    QTRY_VERIFY(!window->isInfoPanelOpen());
    closeWindow(window);
}

void InfoPanelTests::dateTakenOrModified()
{
    // With a date taken in the photo: "Date Taken", the clock time the camera wrote
    const QString taken = makePhoto("dates", "taken.png");
    const QString modified = makePhoto("dates", "modified.png");
    fake->set("taken.png",
              metadataWith({}, QDateTime(QDate(2026, 12, 2), QTime(19, 39), QTimeZone(9 * 3600))));
    {
        QFile file(modified);
        QVERIFY(file.open(QIODevice::ReadWrite));
        QVERIFY(file.setFileTime(QDateTime(QDate(2026, 3, 14), QTime(9, 26)),
                                 QFileDevice::FileModificationTime));
    }
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window);
    BomInfoPanel *panel = panelOf(window);
    panel->setLanguage(QStringLiteral("en"));
    QVERIFY(openPhoto(window, taken));
    window->setInfoPanelOpen(true);
    QTRY_VERIFY(panel->isShown());
    QTRY_COMPARE(labelsOf(panel).value(0), QStringLiteral("Date Taken"));
    QCOMPARE(plainSpaces(valueOf(panel, "Date Taken")),
             QStringLiteral("December 2, 2026 at 7:39 PM"));

    // Without one: "Date Modified", from the file
    QVERIFY(openPhoto(window, modified));
    QTRY_COMPARE(panel->titleText(), QStringLiteral("modified.png"));
    QTRY_COMPARE(labelsOf(panel).value(0), QStringLiteral("Date Modified"));
    QCOMPARE(plainSpaces(valueOf(panel, "Date Modified")),
             QStringLiteral("March 14, 2026 at 9:26 AM"));
    QVERIFY(!labelsOf(panel).contains(QStringLiteral("Date Taken")));
    closeWindow(window);
}

void InfoPanelTests::takenDateTimeFromExif_data()
{
    QTest::addColumn<QString>("dateTime");
    QTest::addColumn<QString>("offset");
    QTest::addColumn<bool>("valid");
    QTest::addColumn<QDate>("date");
    QTest::addColumn<QTime>("time");
    QTest::addColumn<bool>("hasOffset");
    QTest::addColumn<int>("offsetSeconds");
    QTest::addColumn<QString>("shown");
    const QDate december(2026, 12, 2);
    const QTime evening(19, 39);
    QTest::newRow("zone-less") << "2026:12:02 19:39:00" << "" << true << december << evening
                               << false << 0 << "December 2, 2026 at 7:39 PM";
    QTest::newRow("+09:00") << "2026:12:02 19:39:00" << "+09:00" << true << december << evening
                            << true << 32400 << "December 2, 2026 at 7:39 PM";
    QTest::newRow("-05:30") << "2026:12:02 19:39:00" << "-05:30" << true << december << evening
                            << true << -19800 << "December 2, 2026 at 7:39 PM";
    QTest::newRow("bad offset") << "2026:12:02 19:39:00" << "09" << true << december << evening
                                << false << 0 << "December 2, 2026 at 7:39 PM";
    QTest::newRow("too far east") << "2026:12:02 19:39:00" << "+14:59" << true << december
                                  << evening << false << 0 << "December 2, 2026 at 7:39 PM";
    QTest::newRow("dashes, no seconds") << "2026-12-02 19:39" << "" << true << december << evening
                                        << false << 0 << "December 2, 2026 at 7:39 PM";
    // main() runs the tests in Los Angeles' time: clocks there went from 2:00 to 3:00 on
    // 2026-03-08 and from 2:00 back to 1:00 on 2026-11-01. A camera elsewhere wrote these times
    // all the same.
    QTest::newRow("spring-forward gap") << "2026:03:08 02:30:00" << "" << true << QDate(2026, 3, 8)
                                        << QTime(2, 30) << false << 0 << "March 8, 2026 at 2:30 AM";
    QTest::newRow("fall-back overlap")
            << "2026:11:01 01:30:00" << "" << true << QDate(2026, 11, 1) << QTime(1, 30) << false
            << 0 << "November 1, 2026 at 1:30 AM";
    QTest::newRow("gap, with offset")
            << "2026:03:08 02:30:00" << "-08:00" << true << QDate(2026, 3, 8) << QTime(2, 30)
            << true << -28800 << "March 8, 2026 at 2:30 AM";
    QTest::newRow("zeros") << "0000:00:00 00:00:00" << "" << false << QDate() << QTime() << false
                           << 0 << "";
    QTest::newRow("blanks") << "    :  :     :  :  " << "" << false << QDate() << QTime() << false
                            << 0 << "";
    QTest::newRow("empty") << "" << "+09:00" << false << QDate() << QTime() << false << 0 << "";
}
void InfoPanelTests::takenDateTimeFromExif()
{
    QFETCH(QString, dateTime);
    QFETCH(QString, offset);
    QFETCH(bool, valid);
    QFETCH(QDate, date);
    QFETCH(QTime, time);
    QFETCH(bool, hasOffset);
    QFETCH(int, offsetSeconds);
    QFETCH(QString, shown);

    bool hadOffset = !hasOffset;
    const QDateTime taken = PhotoMetadataText::takenDateTime(dateTime, offset, &hadOffset);
    QCOMPARE(taken.isValid(), valid);
    QCOMPARE(hadOffset, hasOffset);
    if (!valid)
        return;
    // The clock time as written, never moved by this computer's zone
    QCOMPARE(taken.date(), date);
    QCOMPARE(taken.time(), time);
    if (hasOffset) {
        QCOMPARE(taken.offsetFromUtc(), offsetSeconds);
        QCOMPARE(taken.toUTC(), QDateTime(date, time, QTimeZone::utc()).addSecs(-offsetSeconds));
    } else {
        // Floating: the fields in UTC, where no hour is skipped or repeated
        QCOMPARE(taken.offsetFromUtc(), 0);
        QCOMPARE(taken.timeSpec(), Qt::UTC);
    }
    QCOMPARE(plainSpaces(BomInfoPanel::formatDateTime(taken, QStringLiteral("en"))), shown);
}
void InfoPanelTests::megapixels_data()
{
    QTest::addColumn<QSize>("size");
    QTest::addColumn<QString>("language");
    QTest::addColumn<QString>("text");
    QTest::newRow("en") << QSize(2976, 1600) << "en" << QStringLiteral("2976 × 1600 · 4.8 MP");
    QTest::newRow("en 24") << QSize(6000, 4000) << "en" << QStringLiteral("6000 × 4000 · 24.0 MP");
    QTest::newRow("en tiny") << QSize(64, 48) << "en" << QStringLiteral("64 × 48");
    QTest::newRow("de") << QSize(2976, 1600) << "de" << QStringLiteral("2976 × 1600 · 4,8 MP");
    QTest::newRow("ko") << QSize(2976, 1600) << "ko" << QStringLiteral("2976 × 1600 · 476만 화소");
    QTest::newRow("ko 24") << QSize(6000, 4000) << "ko"
                           << QStringLiteral("6000 × 4000 · 2400만 화소");
    QTest::newRow("ko round") << QSize(1000, 4755) << "ko"
                              << QStringLiteral("1000 × 4755 · 476만 화소");
}

void InfoPanelTests::megapixels()
{
    QFETCH(QSize, size);
    QFETCH(QString, language);
    QFETCH(QString, text);

    // In Korean the words come from the catalog, as in the app
    QTranslator korean;
    if (language == QLatin1String("ko")) {
        if (!loadKorean(korean))
            QSKIP("No Korean catalog in this build");
        QCoreApplication::installTranslator(&korean);
    }
    QCOMPARE(BomInfoPanel::dimensionsText(size, language), text);
    QCoreApplication::removeTranslator(&korean);
}

void InfoPanelTests::fileSize_data()
{
    QTest::addColumn<QByteArray>("format");
    QTest::addColumn<qint64>("bytes");
    QTest::addColumn<QString>("language");
    QTest::addColumn<QString>("text");
    // SI units: 1 MB is 1,000,000 bytes
    QTest::newRow("1.0 MB") << QByteArray("jpeg") << qint64(1000000) << "en" << "JPEG · 1.0 MB";
    QTest::newRow("1 MiB") << QByteArray("jpeg") << qint64(1048576) << "en" << "JPEG · 1.0 MB";
    QTest::newRow("12.3 MB") << QByteArray("png") << qint64(12345678) << "en" << "PNG · 12.3 MB";
    QTest::newRow("2.5 kB") << QByteArray("webp") << qint64(2500) << "en" << "WebP · 2.5 kB";
    QTest::newRow("de") << QByteArray("tiff") << qint64(2400000) << "de" << "TIFF · 2,4 MB";
    QTest::newRow("JPEG XL") << QByteArray("jxl") << qint64(3000000) << "en" << "JPEG XL · 3.0 MB";
    QTest::newRow("no format") << QByteArray() << qint64(1000000) << "en" << "1.0 MB";
    QTest::newRow("no size") << QByteArray("heif") << qint64(-1) << "en" << "HEIF";
}

void InfoPanelTests::fileSize()
{
    QFETCH(QByteArray, format);
    QFETCH(qint64, bytes);
    QFETCH(QString, language);
    QFETCH(QString, text);
    QCOMPARE(BomInfoPanel::fileText(format, bytes, language), text);
}

void InfoPanelTests::menuWordsWithoutMnemonic_data()
{
    QTest::addColumn<QString>("menu");
    QTest::addColumn<QString>("words");
    QTest::newRow("macOS") << "Show in &Finder" << "Show in Finder";
    QTest::newRow("Windows") << "Show in E&xplorer" << "Show in Explorer";
    QTest::newRow("other") << "Open Containing &Folder" << "Open Containing Folder";
    QTest::newRow("ko") << QStringLiteral("Finder에서 보기(&F)")
                        << QStringLiteral("Finder에서 보기");
    QTest::newRow("ko, space") << QStringLiteral("폴더 열기 (&F)") << QStringLiteral("폴더 열기");
    QTest::newRow("ampersand") << "Copy && Paste" << "Copy & Paste";
    QTest::newRow("none") << "Plain" << "Plain";
}

void InfoPanelTests::menuWordsWithoutMnemonic()
{
    QFETCH(QString, menu);
    QFETCH(QString, words);
    QCOMPARE(BomInfoPanel::withoutMnemonic(menu), words);
}

void InfoPanelTests::pillsWrapWhenTheyDontFit()
{
    // Words too long for both pills on one line (as Linux's "Open Containing Folder" in some
    // languages): Share… goes below Show in Finder, 8 apart, both from 24, nothing cut
    class LongWords : public QTranslator
    {
    public:
        QString translate(const char *context, const char *sourceText, const char *disambiguation,
                          int n) const override
        {
            Q_UNUSED(disambiguation)
            Q_UNUSED(n)
            if (qstrcmp(context, "BomInfoPanel") == 0 && qstrcmp(sourceText, "Share…") == 0)
                return QStringLiteral("Share this photo…");
            return {};
        }
        bool isEmpty() const override { return false; }
    };
    const QString photo = makePhoto("wrap", "wrap.png");
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window);
    BomInfoPanel *panel = panelOf(window);
    QVERIFY(openPhoto(window, photo));
    window->setInfoPanelOpen(true);
    QTRY_VERIFY(panel->isShown());
    checkPills(panel);

    LongWords translator;
    QCoreApplication::installTranslator(&translator);
    QTRY_COMPARE(panel->shareButton()->text(), QStringLiteral("Share this photo…"));
    checkPills(panel);
    QCOMPARE(panel->shareButton()->geometry().topLeft(),
             QPoint(24, panel->folderButton()->geometry().bottom() + 1 + 8));
    QCoreApplication::removeTranslator(&translator);
    QTRY_COMPARE(panel->shareButton()->text(), QStringLiteral("Share…"));
    checkPills(panel);
    closeWindow(window);
}

void InfoPanelTests::pillWordsFitTheRoom()
{
    // The folder pill takes the menu's words, which can be wider than the panel's 252 of room
    // (Linux's "Open Containing Folder" at 96 DPI in DejaVu Sans Bold). It keeps them whole: less
    // room inside, then a smaller size, and only past that shortened, with the whole words in its
    // tooltip and for screen readers.
    QAction *folderAction = qvApp->getActionManager().getAction("opencontainingfolder");
    QVERIFY(folderAction);
    const QString menuWords = folderAction->text();
    const auto restore = qScopeGuard([&]() { folderAction->setText(menuWords); });
    const QString photo = makePhoto("roomy", "roomy.png");
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window);
    BomInfoPanel *panel = panelOf(window);
    QVERIFY(openPhoto(window, photo));
    window->setInfoPanelOpen(true);
    QTRY_VERIFY(panel->isShown());
    auto *folder = static_cast<BomPillButton *>(panel->folderButton());
    const auto useMenuWords = [&](const QString &words) {
        folderAction->setText(words);
        QEvent change(QEvent::LanguageChange);
        QCoreApplication::sendEvent(panel, &change);
    };

    // Linux's own words: whole, in any font, at 72 or 96 DPI
    useMenuWords(QStringLiteral("Open Containing &Folder"));
    QCOMPARE(folder->text(), QStringLiteral("Open Containing Folder"));
    QVERIFY(folder->toolTip().isEmpty());
    checkPills(panel);
    QVERIFY(folder->width() <= 252);
    QCOMPARE(folder->accessibleName(), QStringLiteral("Open Containing Folder"));

    // Words too wide for 13pt with 15 inside: smaller, and whole where 10pt holds them; else
    // shortened, with the whole words in the tooltip (which one depends on the font and the DPI)
    const QString longer = QStringLiteral("Open the Folder That Holds This Photo");
    useMenuWords(QStringLiteral("Open the Folder &That Holds This Photo"));
    QVERIFY(folder->labelFont().pointSizeF() < 13 || folder->text() != longer
            || folder->labelledSizeHint().width() <= 252);
    if (folder->text() == longer) {
        QVERIFY(folder->toolTip().isEmpty());
    } else {
        QVERIFY2(folder->text().endsWith(QChar(0x2026)), qPrintable(folder->text()));
        QCOMPARE(folder->toolTip(), longer);
        QCOMPARE(folder->labelFont().pointSizeF(), 10.0);
    }
    checkPills(panel);
    QVERIFY(folder->width() <= 252);
    QCOMPARE(folder->accessibleName(), longer);

    // Words that don't fit even small: shortened, the whole words in the tooltip
    const QString endless = QStringLiteral(
            "Open the Folder That Holds This Photo, Wherever It Is Kept On This Computer");
    useMenuWords(endless);
    checkPills(panel);
    QVERIFY(folder->width() <= 252);
    QVERIFY2(folder->text().endsWith(QChar(0x2026)), qPrintable(folder->text()));
    QCOMPARE(folder->toolTip(), endless);
    QCOMPARE(folder->accessibleName(), endless);

    // Back to the usual words: the usual size again
    useMenuWords(menuWords);
    QCOMPARE(folder->text(), BomInfoPanel::withoutMnemonic(menuWords));
    QCOMPARE(folder->labelFont().pointSizeF(), 13.0);
    QVERIFY(folder->toolTip().isEmpty());
    checkPills(panel);
    closeWindow(window);
}

void InfoPanelTests::pillsRefitWhenTheFontChanges()
{
    // The app's font changes while the panel keeps its size (nothing resizes it to refit it by):
    // the pills and the rows are measured again in the new font, and the pills' words still fit.
    // On a panel of its own at a fixed place, as in a window whose layout doesn't move.
    const QFont original = QApplication::font();
    const auto restore = qScopeGuard([&]() { QApplication::setFont(original); });
    QWidget host;
    host.resize(800, 700);
    auto *panel = new BomInfoPanel(&host);
    panel->setGeometry(500, 0, 300, 700);
    const std::shared_ptr<FakeMetadata> metadata = fake;
    panel->setMetadataReader([metadata](const QString &path) { return metadata->read(path); });
    panel->setGeocoder(nullptr);
    const QString photo = makePhoto("fontswap", "fontswap.png");
    fake->set("fontswap.png", metadataAt(37.5665, 126.978, QStringLiteral("Camera")));
    BomInfoPanel::Photo shown;
    shown.path = photo;
    shown.size = QFileInfo(photo).size();
    shown.modified = QFileInfo(photo).lastModified();
    shown.dimensions = QSize(64, 48);
    shown.format = "png";
    panel->setPhoto(shown);
    panel->setOpen(true);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    QTRY_VERIFY(panel->mapsLink()->isVisible());
    checkPills(panel);

    for (const QString &family :
         { QStringLiteral("Courier New"), QStringLiteral("Verdana"), original.family() }) {
        QFont font = original;
        font.setFamily(family);
        QApplication::setFont(font);
        QCoreApplication::processEvents();
        const QString where = QStringLiteral("font %1").arg(family);
        QVERIFY2(panel->geometry() == QRect(500, 0, 300, 700), qPrintable(where));
        checkPills(panel);
        if (QTest::currentTestFailed())
            return;
        // The rows too: the title in the new font
        auto *title = panel->findChild<QLabel *>(QStringLiteral("infoTitle"));
        QVERIFY2(title->font().family() == QApplication::font().family(), qPrintable(where));
    }

    // The screen's logical DPI changing, or the window moving to another screen, measures
    // everything again too
    QSignalSpy remeasured(panel, &BomInfoPanel::contentChanged);
    QWindow *handle = host.windowHandle();
    QVERIFY(handle && handle->screen());
    emit handle->screen()->logicalDotsPerInchChanged(handle->screen()->logicalDotsPerInch());
    QCOMPARE(remeasured.size(), 1);
    emit handle->screenChanged(handle->screen());
    QCOMPARE(remeasured.size(), 2);
    checkPills(panel);
}

void InfoPanelTests::cameraName_data()
{
    QTest::addColumn<QString>("make");
    QTest::addColumn<QString>("model");
    QTest::addColumn<QString>("name");
    QTest::newRow("model has make") << "Canon" << "Canon EOS R5" << "Canon EOS R5";
    QTest::newRow("make + model") << "Apple" << "iPhone 15 Pro" << "Apple iPhone 15 Pro";
    QTest::newRow("model has brand") << "NIKON CORPORATION" << "NIKON D850" << "NIKON D850";
    QTest::newRow("case") << "SONY" << "Sony ILCE-7M4" << "Sony ILCE-7M4";
    QTest::newRow("padded") << "FUJIFILM   " << QStringLiteral("X100V\u0000\u0000")
                            << "FUJIFILM X100V";
    QTest::newRow("model only") << "" << "X100V" << "X100V";
    QTest::newRow("make only") << "Leica" << "" << "Leica";
    QTest::newRow("neither") << "  " << "" << "";
    QTest::newRow("make glued to the model") << "PENTAX" << "PENTAXK-1" << "PENTAXK-1";
}

void InfoPanelTests::cameraName()
{
    QFETCH(QString, make);
    QFETCH(QString, model);
    QFETCH(QString, name);
    QCOMPARE(PhotoMetadataText::cameraName(make, model), name);
}

void InfoPanelTests::coordinates_data()
{
    QTest::addColumn<double>("latitude");
    QTest::addColumn<double>("longitude");
    QTest::addColumn<QString>("text");
    QTest::addColumn<QString>("url");
    QTest::newRow("N E") << 37.5665 << 126.978 << QStringLiteral("37.5665° N, 126.9780° E")
                         << "maps://?ll=37.566500,126.978000";
    QTest::newRow("S E") << -33.8568 << 151.2153 << QStringLiteral("33.8568° S, 151.2153° E")
                         << "maps://?ll=-33.856800,151.215300";
    QTest::newRow("N W") << 40.7128 << -74.006 << QStringLiteral("40.7128° N, 74.0060° W")
                         << "maps://?ll=40.712800,-74.006000";
    QTest::newRow("S W") << -22.9069 << -43.17294 << QStringLiteral("22.9069° S, 43.1729° W")
                         << "maps://?ll=-22.906900,-43.172940";
}

void InfoPanelTests::coordinates()
{
    QFETCH(double, latitude);
    QFETCH(double, longitude);
    QFETCH(QString, text);
    QFETCH(QString, url);
    // Whatever the region's decimal comma
    QLocale::setDefault(QLocale(QLocale::German, QLocale::Germany));
    QCOMPARE(BomInfoPanel::coordinatesText(latitude, longitude), text);
    QCOMPARE(BomInfoPanel::mapsUrl(latitude, longitude).toString(), url);
}

void InfoPanelTests::dateInUiLanguage()
{
    // The system's region says German; the app's language decides
    QLocale::setDefault(QLocale(QLocale::German, QLocale::Germany));
    const QDateTime seoul(QDate(2026, 12, 2), QTime(19, 39), QTimeZone(9 * 3600));
    const QDateTime newYork(QDate(2026, 12, 2), QTime(19, 39), QTimeZone(-5 * 3600));
    const QDateTime local(QDate(2026, 12, 2), QTime(19, 39));
    for (const QDateTime &dateTime : { seoul, newYork, local }) {
        QCOMPARE(plainSpaces(BomInfoPanel::formatDateTime(dateTime, QStringLiteral("en"))),
                 QStringLiteral("December 2, 2026 at 7:39 PM"));
    }

    QTranslator korean;
    if (!loadKorean(korean))
        QSKIP("No Korean catalog in this build");
    QCoreApplication::installTranslator(&korean);
    for (const QDateTime &dateTime : { seoul, newYork, local }) {
        QCOMPARE(plainSpaces(BomInfoPanel::formatDateTime(dateTime, QStringLiteral("ko"))),
                 QStringLiteral("2026년 12월 2일 오후 7:39"));
    }
    QCoreApplication::removeTranslator(&korean);
    QVERIFY(BomInfoPanel::formatDateTime(QDateTime(), QStringLiteral("en")).isEmpty());
}

void InfoPanelTests::panelInKorean()
{
    QTranslator korean;
    if (!loadKorean(korean))
        QSKIP("No Korean catalog in this build");
    QCoreApplication::installTranslator(&korean);
    QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));

    const QString photo = makePhoto("korean", "IMG_4203.jpg", QSize(2976, 1600), "JPEG");
    PhotoMetadata metadata = metadataAt(37.5665, 126.978, QStringLiteral("Apple iPhone 15 Pro"));
    metadata.taken = QDateTime(QDate(2026, 12, 2), QTime(19, 39));
    fake->set("IMG_4203.jpg", metadata);
    MainWindow *window = showWindow(QSize(1440, 900));
    QVERIFY(window);
    useFakes(window);
    BomInfoPanel *panel = panelOf(window);
    panel->setLanguage(QStringLiteral("ko"));
    QVERIFY(openPhoto(window, photo));
    window->setInfoPanelOpen(true);
    QTRY_VERIFY(panel->isShown());
    QTRY_COMPARE(labelsOf(panel),
                 QStringList({ "찍은 날짜", "크기", "파일", "카메라", "장소", "폴더" }));
    QCOMPARE(plainSpaces(valueOf(panel, "찍은 날짜")), QStringLiteral("2026년 12월 2일 오후 7:39"));
    QCOMPARE(valueOf(panel, "크기"), QStringLiteral("2976 × 1600 · 476만 화소"));
    QCOMPARE(panel->mapsLink()->text(), QStringLiteral("지도에서 보기"));
    // The menus' own words for it (Finder에서 보기 on macOS): the action keeps the language it was
    // made in, so the same words as the menu, whatever the test installed since
    QCOMPARE(panel->folderButton()->text(), menuFolderText());
    QCOMPARE(panel->shareButton()->text(), QStringLiteral("공유…"));
    QCOMPARE(panel->closeButton()->accessibleName(), QStringLiteral("닫기"));
    closeWindow(window);
    QCoreApplication::removeTranslator(&korean);
}

void InfoPanelTests::staleMetadataIgnored()
{
    const QString first = makePhoto("stale", "a.png");
    const QString second = makePhoto("stale", "b.png");
    fake->set("a.png", metadataWith(QStringLiteral("Camera A")));
    fake->set("b.png", metadataWith(QStringLiteral("Camera B")));
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window);
    BomInfoPanel *panel = panelOf(window);
    QList<Snapshot> seen;
    connect(panel, &BomInfoPanel::contentChanged, panel, [&]() { seen.append(snapshotOf(panel)); });

    // a's read waits; the panel shows a without it after the moment's hold
    fake->hold("a.png");
    QVERIFY(openPhoto(window, first));
    window->setInfoPanelOpen(true);
    QTRY_VERIFY(panel->isShown());
    QCOMPARE(panel->titleText(), QStringLiteral("a.png"));
    QVERIFY(!snapshotOf(panel).has(QStringLiteral("Camera")));

    // On to b while a's read still waits; then a's comes in: it isn't shown for b
    QVERIFY(openPhoto(window, second));
    QTRY_COMPARE(panel->titleText(), QStringLiteral("b.png"));
    fake->release("a.png");
    QTRY_VERIFY(snapshotOf(panel).has(QStringLiteral("Camera B")));
    QCOMPARE(panel->titleText(), QStringLiteral("b.png"));
    const QList<Snapshot> seenSoFar = seen;
    for (const Snapshot &snapshot : seenSoFar) {
        if (snapshot.title == QLatin1String("b.png"))
            QVERIFY2(!snapshot.has(QStringLiteral("Camera A")),
                     qPrintable(snapshot.rows.join('|')));
    }
    // One read each: b's started once a's was in
    QCOMPARE(fake->readsSoFar(), QStringList({ "a.png", "b.png" }));

    // Back to a: its metadata is known, and shows at once
    QVERIFY(openPhoto(window, first));
    QTRY_VERIFY(snapshotOf(panel).has(QStringLiteral("Camera A")));
    QCOMPARE(fake->readsSoFar().size(), 2);
    closeWindow(window);
}

void InfoPanelTests::staleOrClosedPlaceLookupIgnored()
{
    const QString first = makePhoto("places", "a.png");
    const QString second = makePhoto("places", "b.png");
    const QString third = makePhoto("places", "c.png");
    fake->set("a.png", metadataAt(37.5665, 126.978));
    fake->set("b.png", metadataAt(-33.8568, 151.2153));
    fake->set("c.png", metadataAt(48.8584, 2.2945));
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window, BomInfoPanel::HoldMsec, 20);
    BomInfoPanel *panel = panelOf(window);
    panel->setLanguage(QStringLiteral("en"));

    // a: coordinates at once, and a lookup in the app's language
    QVERIFY(openPhoto(window, first));
    window->setInfoPanelOpen(true);
    QTRY_COMPARE(valueOf(panel, "Location"), QStringLiteral("37.5665° N, 126.9780° E"));
    QTRY_COMPARE(geocoder->requests.size(), 1);
    QCOMPARE(geocoder->requests.at(0).latitude, 37.5665);
    QCOMPARE(geocoder->requests.at(0).language, QStringLiteral("en"));

    // On to b before a's name comes: a's lookup is cancelled and its late name shows nowhere
    QVERIFY(openPhoto(window, second));
    QTRY_COMPARE(valueOf(panel, "Location"), QStringLiteral("33.8568° S, 151.2153° E"));
    QVERIFY(geocoder->requests.at(0).cancelled);
    geocoder->requests.at(0).done(QStringLiteral("Seoul, South Korea"));
    QCoreApplication::processEvents();
    QCOMPARE(valueOf(panel, "Location"), QStringLiteral("33.8568° S, 151.2153° E"));
    QTRY_COMPARE(geocoder->requests.size(), 2);
    geocoder->requests.at(1).done(QStringLiteral("Sydney, Australia"));
    QTRY_COMPARE(valueOf(panel, "Location"), QStringLiteral("Sydney, Australia"));

    // Back to a: asked again (the cancelled answer wasn't kept), and its name shows
    QVERIFY(openPhoto(window, first));
    QTRY_COMPARE(geocoder->requests.size(), 3);
    QCOMPARE(valueOf(panel, "Location"), QStringLiteral("37.5665° N, 126.9780° E"));
    geocoder->requests.at(2).done(QStringLiteral("Seoul, South Korea"));
    QTRY_COMPARE(valueOf(panel, "Location"), QStringLiteral("Seoul, South Korea"));
    // To b and back: both names from before, without asking again
    QVERIFY(openPhoto(window, second));
    QTRY_COMPARE(valueOf(panel, "Location"), QStringLiteral("Sydney, Australia"));
    QVERIFY(openPhoto(window, first));
    QTRY_COMPARE(valueOf(panel, "Location"), QStringLiteral("Seoul, South Korea"));
    QTest::qWait(60);
    QCOMPARE(geocoder->requests.size(), 3);

    // Closed: no lookups for c
    window->setInfoPanelOpen(false);
    QVERIFY(openPhoto(window, third));
    QTest::qWait(150);
    QCOMPARE(geocoder->requests.size(), 3);
    // A lookup that fails keeps the coordinates
    window->setInfoPanelOpen(true);
    QTRY_COMPARE(valueOf(panel, "Location"), QStringLiteral("48.8584° N, 2.2945° E"));
    QTRY_COMPARE(geocoder->requests.size(), 4);
    geocoder->requests.at(3).done(QString());
    QCoreApplication::processEvents();
    QCOMPARE(valueOf(panel, "Location"), QStringLiteral("48.8584° N, 2.2945° E"));
    closeWindow(window);
}

void InfoPanelTests::actionsFollowTheShownPhoto()
{
    // The reviewer's case: the canvas already shows B while the panel, waiting a moment for B's
    // metadata, still names A. Its link and pills act on A, the photo it names.
    const QString first = makePhoto("actions", "A.png");
    const QString second = makePhoto("actions", "B.png");
    fake->set("A.png", metadataAt(37.5665, 126.978, QStringLiteral("Camera A")));
    fake->set("B.png", metadataAt(-33.8568, 151.2153, QStringLiteral("Camera B")));
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    // A hold long enough to click through
    useFakes(window, 5000, 100000);
    BomInfoPanel *panel = panelOf(window);
    // What the panel asks for, without opening the Finder or Maps here
    disconnect(panel, &BomInfoPanel::showInFolderRequested, window, nullptr);
    disconnect(panel, &BomInfoPanel::showInMapsRequested, window, nullptr);
    disconnect(panel, &BomInfoPanel::shareRequested, window, nullptr);
    QSignalSpy folder(panel, &BomInfoPanel::showInFolderRequested);
    QSignalSpy maps(panel, &BomInfoPanel::showInMapsRequested);
    QSignalSpy share(panel, &BomInfoPanel::shareRequested);

    QVERIFY(openPhoto(window, first));
    window->setInfoPanelOpen(true);
    QTRY_VERIFY(snapshotOf(panel).has(QStringLiteral("Camera A")));
    fake->hold("B.png");
    QVERIFY(openPhoto(window, second));
    QCOMPARE(window->getCurrentFileDetails().fileInfo.fileName(), QStringLiteral("B.png"));
    QCOMPARE(panel->titleText(), QStringLiteral("A.png"));
    QCOMPARE(panel->shownPath(), QFileInfo(first).absoluteFilePath());

    panel->mapsLink()->click();
    panel->folderButton()->click();
    panel->shareButton()->click();
    QCOMPARE(maps.size(), 1);
    QCOMPARE(maps.first().first().toUrl(), BomInfoPanel::mapsUrl(37.5665, 126.978));
    QCOMPARE(folder.size(), 1);
    QCOMPARE(folder.first().first().toString(), QFileInfo(first).absoluteFilePath());
    QCOMPARE(share.size(), 1);
    QCOMPARE(share.first().first().toString(), QFileInfo(first).absoluteFilePath());

    // B's metadata in: the panel names B, and its buttons act on B
    fake->release("B.png");
    QTRY_COMPARE(panel->titleText(), QStringLiteral("B.png"));
    QTRY_VERIFY(snapshotOf(panel).has(QStringLiteral("Camera B")));
    panel->mapsLink()->click();
    panel->folderButton()->click();
    panel->shareButton()->click();
    QCOMPARE(maps.last().first().toUrl(), BomInfoPanel::mapsUrl(-33.8568, 151.2153));
    QCOMPARE(folder.last().first().toString(), QFileInfo(second).absoluteFilePath());
    QCOMPARE(share.last().first().toString(), QFileInfo(second).absoluteFilePath());
    closeWindow(window);
}

void InfoPanelTests::stuckReadDoesNotHoldUpTheNext()
{
    // A read stuck on A (a cloud drive that doesn't answer) doesn't keep B's metadata from showing
    const QString first = makePhoto("stuck", "a.png");
    const QString second = makePhoto("stuck", "b.png");
    const QString third = makePhoto("stuck", "c.png");
    fake->set("a.png", metadataWith(QStringLiteral("Camera A")));
    fake->set("b.png", metadataWith(QStringLiteral("Camera B")));
    fake->set("c.png", metadataWith(QStringLiteral("Camera C")));
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window, 50);
    BomInfoPanel *panel = panelOf(window);
    fake->hold("a.png");
    QVERIFY(openPhoto(window, first));
    window->setInfoPanelOpen(true);
    QTRY_VERIFY(panel->isShown());
    QVERIFY(!snapshotOf(panel).has(QStringLiteral("Camera")));

    QVERIFY(openPhoto(window, second));
    QTRY_VERIFY(snapshotOf(panel).has(QStringLiteral("Camera B")));
    QCOMPARE(panel->titleText(), QStringLiteral("b.png"));
    QVERIFY(fake->readsSoFar().contains(QStringLiteral("a.png")));
    QVERIFY(fake->held.contains(QStringLiteral("a.png")));

    // A third photo the same way, A still stuck; A's own result, when it comes, isn't shown for C
    QVERIFY(openPhoto(window, third));
    QTRY_VERIFY(snapshotOf(panel).has(QStringLiteral("Camera C")));
    fake->release("a.png");
    QTest::qWait(50);
    QVERIFY(!snapshotOf(panel).has(QStringLiteral("Camera A")));
    QVERIFY(snapshotOf(panel).has(QStringLiteral("Camera C")));
    closeWindow(window);
}

void InfoPanelTests::closingWithAReadUnderWay()
{
    // Closing the window while a read waits on the file returns at once; the read, when it ends,
    // finds no panel and is dropped
    const QString photo = makePhoto("closing", "closing.png");
    fake->set("closing.png", metadataWith(QStringLiteral("Camera")));
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window);
    fake->hold("closing.png");
    QVERIFY(openPhoto(window, photo));
    window->setInfoPanelOpen(true);
    QTRY_VERIFY(fake->readsSoFar().contains(QStringLiteral("closing.png")));
    QElapsedTimer clock;
    clock.start();
    closeWindow(window);
    QVERIFY2(clock.elapsed() < 500, qPrintable(QString::number(clock.elapsed())));
    fake->release("closing.png");
    QTest::qWait(50);
}

void InfoPanelTests::placeLookupsOnlyWhileOnScreen()
{
    const QString first = makePhoto("lookups", "a.png");
    const QString second = makePhoto("lookups", "b.png");
    fake->set("a.png", metadataAt(37.5665, 126.978));
    fake->set("b.png", metadataAt(-33.8568, 151.2153));
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window, BomInfoPanel::HoldMsec, 100);
    BomInfoPanel *panel = panelOf(window);
    panel->setLanguage(QStringLiteral("en"));
    QVERIFY(openPhoto(window, first));

    // Open, then the window hides before the lookup is due: none is made while it is hidden
    window->setInfoPanelOpen(true);
    QTRY_VERIFY(panel->isShown());
    window->hide();
    QTest::qWait(300);
    QCOMPARE(geocoder->requests.size(), 0);
    // On the screen again: the lookup is made
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QTRY_COMPARE(geocoder->requests.size(), 1);

    // Closed while the lookup is under way: it is cancelled, and its late answer isn't kept or
    // shown
    window->setInfoPanelOpen(false);
    QVERIFY(geocoder->requests.at(0).cancelled);
    geocoder->requests.at(0).done(QStringLiteral("Late Place"));
    QCoreApplication::processEvents();
    window->setInfoPanelOpen(true);
    QTRY_VERIFY(panel->isShown());
    QCOMPARE(valueOf(panel, "Location"), QStringLiteral("37.5665° N, 126.9780° E"));
    // Asked again, now it is open
    QTRY_COMPARE(geocoder->requests.size(), 2);

    // On to another photo while it is under way: cancelled too, its answer not shown for B
    QVERIFY(openPhoto(window, second));
    QVERIFY(geocoder->requests.at(1).cancelled);
    geocoder->requests.at(1).done(QStringLiteral("Seoul, South Korea"));
    QTRY_COMPARE(valueOf(panel, "Location"), QStringLiteral("33.8568° S, 151.2153° E"));
    QTRY_COMPARE(geocoder->requests.size(), 3);
    QCOMPARE(geocoder->requests.at(2).latitude, -33.8568);

    // Hidden with its window while under way: cancelled
    window->hide();
    QVERIFY(geocoder->requests.at(2).cancelled);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QTRY_COMPARE(geocoder->requests.size(), 4);

    // Closing the window while under way: cancelled
    closeWindow(window);
    QVERIFY(geocoder->requests.at(3).cancelled);
    geocoder->requests.at(3).done(QStringLiteral("Sydney, Australia"));
    QCoreApplication::processEvents();
    QCOMPARE(geocoder->cancelledCount(), 4);
}

void InfoPanelTests::cancelledAnswerAfterReopening()
{
    // The reviewer's sequence: a lookup is cancelled (closed), the panel opens again on the same
    // photo and asks again, and only then the cancelled lookup answers. Only the new lookup's
    // answer counts, and the cancelled one is neither shown nor kept.
    const QString photo = makePhoto("reopen", "a.png");
    fake->set("a.png", metadataAt(37.5665, 126.978));
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window, BomInfoPanel::HoldMsec, 20);
    BomInfoPanel *panel = panelOf(window);
    panel->setLanguage(QStringLiteral("en"));
    QVERIFY(openPhoto(window, photo));
    window->setInfoPanelOpen(true);
    QTRY_COMPARE(geocoder->requests.size(), 1);
    window->setInfoPanelOpen(false);
    QVERIFY(geocoder->requests.at(0).cancelled);
    window->setInfoPanelOpen(true);
    QTRY_COMPARE(geocoder->requests.size(), 2);
    QVERIFY(!geocoder->requests.at(1).cancelled);

    geocoder->requests.at(0).done(QStringLiteral("Old cancelled answer"));
    QCoreApplication::processEvents();
    QCOMPARE(valueOf(panel, "Location"), QStringLiteral("37.5665° N, 126.9780° E"));
    // The new lookup still counts
    geocoder->requests.at(1).done(QStringLiteral("Seoul, South Korea"));
    QTRY_COMPARE(valueOf(panel, "Location"), QStringLiteral("Seoul, South Korea"));
    // And the cancelled answer wasn't kept: closed and opened again, the name is the new one
    window->setInfoPanelOpen(false);
    window->setInfoPanelOpen(true);
    QTRY_COMPARE(valueOf(panel, "Location"), QStringLiteral("Seoul, South Korea"));
    QTest::qWait(60);
    QCOMPARE(geocoder->requests.size(), 2);
    closeWindow(window);
}

void InfoPanelTests::noLookupWhileMinimized()
{
    const QString photo = makePhoto("minimized", "a.png");
    fake->set("a.png", metadataAt(37.5665, 126.978));
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window, BomInfoPanel::HoldMsec, 20);
    BomInfoPanel *panel = panelOf(window);
    QVERIFY(openPhoto(window, photo));

    // Opened while the window is minimized: nothing is looked up until it is back on the screen
    window->showMinimized();
    QTRY_VERIFY(window->isMinimized());
    window->setInfoPanelOpen(true);
    QTRY_VERIFY(panel->isShown());
    QTest::qWait(200);
    QCOMPARE(geocoder->requests.size(), 0);
    // Nor does it keep waking up to look again: being restored brings the lookup back
    QVERIFY(!panel->isPlaceLookupDue());
    QTest::qWait(60);
    QVERIFY(!panel->isPlaceLookupDue());
    window->showNormal();
    QTRY_VERIFY(!window->isMinimized());
    QTRY_COMPARE(geocoder->requests.size(), 1);

    // Minimized while a lookup is under way: it is cancelled; back on the screen, asked again
    window->showMinimized();
    QTRY_VERIFY(window->isMinimized());
    QVERIFY(geocoder->requests.at(0).cancelled);
    QTest::qWait(100);
    QCOMPARE(geocoder->requests.size(), 1);
    window->showNormal();
    QTRY_COMPARE(geocoder->requests.size(), 2);
    closeWindow(window);
}

void InfoPanelTests::shareOtherActsOnThePanelsPhoto()
{
    // The reviewer's case through the window's own Share: the canvas shows B while the panel still
    // names A; Share… there opens the share menu for A (Open With here, without Cocoa), and its
    // Other… opens the chooser for A, not for B. The chooser is a stand-in: no system dialog opens
    // (Windows' is native and modal).
    // Shared so the stand-in never refers to this function's stack, and reset however the test
    // ends (a failed check returns early)
    const auto chosen = std::make_shared<QStringList>();
    OpenWith::setChooserForTesting(
            [chosen](QWidget *, const QString &filePath) { chosen->append(filePath); });
    const auto resetChooser = qScopeGuard([] { OpenWith::setChooserForTesting(nullptr); });
    const QString first = makePhoto("other", "A.png");
    const QString second = makePhoto("other", "B.png");
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window, 5000);
    BomInfoPanel *panel = panelOf(window);
    QVERIFY(openPhoto(window, first));
    window->setInfoPanelOpen(true);
    QTRY_VERIFY(panel->isShown());
    fake->hold("B.png");
    QVERIFY(openPhoto(window, second));
    QCOMPARE(panel->titleText(), QStringLiteral("A.png"));

    panel->shareButton()->click();
    QMenu *menu = nullptr;
    QTRY_VERIFY((menu = visibleMenu()) != nullptr);
    QAction *other = nullptr;
    const auto actions = menu->actions();
    for (QAction *action : actions) {
        if (action->data().toString() == QLatin1String("other"))
            other = action;
    }
    QVERIFY(other);
    other->trigger();
    menu->close();
    QCOMPARE(*chosen, QStringList({ QFileInfo(first).absoluteFilePath() }));
    fake->release("B.png");
    closeWindow(window);
}

void InfoPanelTests::menuAndShortcutFollowTheRoom()
{
    // The File menu's item and its shortcut do what the bar's Info does: nothing where the window
    // has no room for the panel, which comes back as it was when the window widens
    const QString photo = makePhoto("menuroom", "photo.png");
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window);
    BomInfoPanel *panel = panelOf(window);
    auto *bar = window->findChild<BomControlBar *>();
    QVERIFY(openPhoto(window, photo));
    window->activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(window));
    QAction *menuItem = nullptr;
    const auto menuActions = ActionManager::getAllNestedActions(window->menuBar()->actions());
    for (QAction *action : menuActions) {
        if (action->data().toStringList().value(0) == QLatin1String("showfileinfo"))
            menuItem = action;
    }
    QVERIFY(menuItem);
    const auto infoClones = qvApp->getActionManager().getAllClonesOfAction("showfileinfo", window);
    const auto allMatch = [&](bool enabled) {
        for (const QAction *clone : infoClones) {
            if (clone->isEnabled() != enabled)
                return false;
        }
        return bar->button(BomControlBar::Button::Info)->isEnabled() == enabled;
    };

    QTest::keyClick(window, Qt::Key_I);
    QTRY_VERIFY(panel->isShown());
    QVERIFY(allMatch(true));

    // Narrow: everything off and unusable; the menu item and the key change nothing
    window->resize(500, 700);
    QTRY_VERIFY(!panel->isShown());
    QVERIFY(allMatch(false));
    QVERIFY(!bar->isInfoOpen());
    ActionManager::actionTriggered(menuItem, window);
    QTest::keyClick(window, Qt::Key_I);
    QVERIFY(window->isInfoPanelOpen());
    // Wide again: it comes back, open as it was
    window->resize(1000, 700);
    QTRY_VERIFY(panel->isShown());
    QVERIFY(allMatch(true));
    QVERIFY(bar->isInfoOpen());

    // Closed, then narrow: it stays closed through the narrow window and after
    QTest::keyClick(window, Qt::Key_I);
    QTRY_VERIFY(!window->isInfoPanelOpen());
    window->resize(500, 700);
    QTRY_VERIFY(allMatch(false));
    ActionManager::actionTriggered(menuItem, window);
    QTest::keyClick(window, Qt::Key_I);
    window->resize(1000, 700);
    QTRY_VERIFY(allMatch(true));
    QTest::qWait(150);
    QVERIFY(!window->isInfoPanelOpen());
    QVERIFY(!panel->isVisible());
    closeWindow(window);
}

void InfoPanelTests::noFlickerWithinTheHold()
{
    const QString first = makePhoto("flicker", "a.png");
    const QString second = makePhoto("flicker", "b.png");
    fake->set("a.png",
              metadataWith(QStringLiteral("Camera A"), QDateTime(QDate(2025, 5, 1), QTime(8, 0))));
    fake->set("b.png",
              metadataWith(QStringLiteral("Camera B"), QDateTime(QDate(2025, 6, 1), QTime(9, 0))));
    fake->setDelay(30);
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    // A hold long enough for a 30 ms read on a busy test machine
    useFakes(window, 1000);
    BomInfoPanel *panel = panelOf(window);
    QSignalSpy shown(panel, &BomInfoPanel::shownChanged);

    // Opening: nothing shows until a's metadata is in, then all of it at once
    QVERIFY(openPhoto(window, first));
    QList<Snapshot> seen;
    connect(panel, &BomInfoPanel::contentChanged, panel, [&]() { seen.append(snapshotOf(panel)); });
    window->setInfoPanelOpen(true);
    QVERIFY(!panel->isVisible());
    QTRY_VERIFY(panel->isShown());
    QCOMPARE(shown.size(), 1);
    QCOMPARE(seen.size(), 1);
    QVERIFY(seen.first().has(QStringLiteral("Date Taken")));
    QVERIFY(seen.first().has(QStringLiteral("Camera A")));

    // Paging: a's details stay until b's are in, then b's at once; the panel stays up
    seen.clear();
    QVERIFY(openPhoto(window, second));
    QTRY_VERIFY(snapshotOf(panel).has(QStringLiteral("Camera B")));
    QCOMPARE(seen.size(), 1);
    QCOMPARE(seen.first().title, QStringLiteral("b.png"));
    QVERIFY(seen.first().has(QStringLiteral("Date Taken")));
    QCOMPARE(shown.size(), 1);
    closeWindow(window);
}

void InfoPanelTests::slowReadShowsWhatIsKnownFirst()
{
    const QString first = makePhoto("slow", "a.png");
    const QString second = makePhoto("slow", "b.png");
    fake->set("a.png", metadataWith(QStringLiteral("Camera A")));
    fake->set("b.png", metadataWith(QStringLiteral("Camera B")));
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window, 50);
    BomInfoPanel *panel = panelOf(window);
    QVERIFY(openPhoto(window, first));
    window->setInfoPanelOpen(true);
    QTRY_VERIFY(snapshotOf(panel).has(QStringLiteral("Camera A")));

    // A read that takes longer than the hold (a cloud download): b's name and what the file
    // system says first, never a's rows under b's name, then b's metadata
    QList<Snapshot> seen;
    connect(panel, &BomInfoPanel::contentChanged, panel, [&]() { seen.append(snapshotOf(panel)); });
    fake->hold("b.png");
    QVERIFY(openPhoto(window, second));
    QTRY_COMPARE(panel->titleText(), QStringLiteral("b.png"));
    QVERIFY(!snapshotOf(panel).has(QStringLiteral("Camera")));
    QCOMPARE(labelsOf(panel), QStringList({ "Date Modified", "Dimensions", "File", "Folder" }));
    fake->release("b.png");
    QTRY_VERIFY(snapshotOf(panel).has(QStringLiteral("Camera B")));
    const QList<Snapshot> seenSoFar = seen;
    for (const Snapshot &snapshot : seenSoFar)
        QVERIFY(!snapshot.has(QStringLiteral("Camera A")));
    closeWindow(window);
}

void InfoPanelTests::failedFileShowsWhatIsKnown()
{
    const QString good = makePhoto("failed", "good.png");
    const QString broken = dataDir.filePath("failed/broken.jpg");
    {
        QFile file(broken);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("not a photo at all");
    }
    fake->set("good.png", metadataAt(37.5665, 126.978, QStringLiteral("Camera A")));
    fake->set("broken.jpg", metadataWith(QStringLiteral("Never shown")));
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window);
    BomInfoPanel *panel = panelOf(window);
    QVERIFY(openPhoto(window, good));
    window->setInfoPanelOpen(true);
    QTRY_VERIFY(snapshotOf(panel).has(QStringLiteral("Camera A")));

    // The broken file: its name, its date and its folder; none of the last photo's rows, no pills
    QVERIFY(openPhoto(window, broken));
    QVERIFY(window->getCurrentFileDetails().errorData.hasError);
    QTRY_COMPARE(panel->titleText(), QStringLiteral("broken.jpg"));
    QCOMPARE(labelsOf(panel), QStringList({ "Date Modified", "Folder" }));
    QCOMPARE(valueOf(panel, "Folder"), QStringLiteral("failed"));
    QVERIFY(!panel->mapsLink()->isVisible());
    QVERIFY(!panel->folderButton()->isVisible());
    QVERIFY(!panel->shareButton()->isVisible());
    QVERIFY(panel->isShown());
    // Nothing read for it
    QVERIFY(!fake->readsSoFar().contains(QStringLiteral("broken.jpg")));
    // The bar's Info still closes the panel, though there is no photo to open it for again
    QAbstractButton *info =
            window->findChild<BomControlBar *>()->button(BomControlBar::Button::Info);
    QVERIFY(info->isEnabled());
    info->click();
    QVERIFY(!window->isInfoPanelOpen());
    QVERIFY(!panel->isVisible());
    QVERIFY(!info->isEnabled());
    window->setInfoPanelOpen(true);
    QTRY_VERIFY(panel->isShown());
    QVERIFY(info->isEnabled());

    // Back to a good photo: all of it again
    QVERIFY(openPhoto(window, good));
    QTRY_VERIFY(snapshotOf(panel).has(QStringLiteral("Camera A")));
    QVERIFY(panel->folderButton()->isVisible());
    closeWindow(window);
}

void InfoPanelTests::hiddenWhileTheWindowIsEmpty()
{
    const QString photo = makePhoto("empty", "photo.png");
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window);
    BomInfoPanel *panel = panelOf(window);
    auto *graphicsView = window->findChild<QVGraphicsView *>();
    QVERIFY(openPhoto(window, photo));
    window->setInfoPanelOpen(true);
    QTRY_VERIFY(panel->isShown());

    // The photo closes: nothing to tell about, and the empty window has the whole view; it
    // stays open for the next photo
    graphicsView->closeImage();
    QTRY_VERIFY(!panel->isVisible());
    QCOMPARE(graphicsView->contentInsets(), QMargins());
    QVERIFY(window->isInfoPanelOpen());
    QVERIFY(openPhoto(window, photo));
    QTRY_VERIFY(panel->isShown());
    QCOMPARE(graphicsView->contentInsets(), QMargins(0, 0, 300, 0));
    closeWindow(window);
}

void InfoPanelTests::themeSwitchRepaints()
{
    setOption("appearance", 1);
    const QString photo = makePhoto("theme", "theme.png");
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window);
    BomInfoPanel *panel = panelOf(window);
    QVERIFY(openPhoto(window, photo));
    window->setInfoPanelOpen(true);
    QTRY_VERIFY(panel->isShown());
    const QPoint canvas(200, panel->height() - 10);
    QCOMPARE(colorAt(panel, canvas), QColor(0xFF, 0xFF, 0xFF));

    // Dark: the panel and its words repaint without reopening
    PaintCounter paints;
    panel->findChild<QLabel *>(QStringLiteral("infoTitle"))->installEventFilter(&paints);
    setOption("appearance", 2);
    QTRY_VERIFY(paints.paints > 0);
    QCOMPARE(colorAt(panel, canvas), QColor(0x16, 0x16, 0x16));
    // The title in dark ink: light on the dark canvas
    const QImage image = panel->grab().toImage();
    int lightest = 0;
    const qreal ratio = image.devicePixelRatio();
    for (int x = qRound(24 * ratio); x < qRound(120 * ratio); ++x) {
        for (int y = qRound((panel->titleBaseline() - 12) * ratio);
             y < qRound(panel->titleBaseline() * ratio); ++y)
            lightest = qMax(lightest, image.pixelColor(x, y).lightness());
    }
    QVERIFY2(lightest > 200, qPrintable(QString::number(lightest)));
    closeWindow(window);
    setOption("appearance", QVariant());
}

void InfoPanelTests::namesAndKeyboard()
{
    const QString photo = makePhoto("names", "names.png");
    fake->set("names.png", metadataAt(37.5665, 126.978));
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window);
    BomInfoPanel *panel = panelOf(window);
    QVERIFY(openPhoto(window, photo));
    window->setInfoPanelOpen(true);
    QTRY_VERIFY(panel->mapsLink()->isVisible());

    // Names for screen readers, and every control reachable with Tab but none taking a click's
    // focus from the photo
    QCOMPARE(panel->accessibleName(), QStringLiteral("Info"));
    QCOMPARE(panel->closeButton()->accessibleName(), QStringLiteral("Close"));
    QCOMPARE(panel->mapsLink()->accessibleName(), QStringLiteral("Show in Maps"));
#ifdef Q_OS_MACOS
    QCOMPARE(panel->folderButton()->text(), menuFolderText());
#  ifdef Q_OS_MACOS
    QCOMPARE(panel->folderButton()->text(), QStringLiteral("Show in Finder"));
#  endif
#endif
    QCOMPARE(panel->shareButton()->text(), QStringLiteral("Share…"));
    const QList<QAbstractButton *> controls = { panel->closeButton(), panel->mapsLink(),
                                                panel->folderButton(), panel->shareButton() };
    for (QAbstractButton *control : controls)
        QCOMPARE(control->focusPolicy(), Qt::TabFocus);
    for (int i = 0; i + 1 < controls.size(); ++i)
        QCOMPARE(controls.at(i)->nextInFocusChain(), static_cast<QWidget *>(controls.at(i + 1)));
    const auto rows = panel->findChildren<QLabel *>();
    bool readsDate = false;
    for (const QLabel *line : rows)
        readsDate = readsDate || line->text() == QLatin1String("Date Modified");
    QVERIFY(readsDate);

    // From the keyboard: Return on the close button closes it, and the keys go back to the photo
    panel->closeButton()->setFocus(Qt::TabFocusReason);
    QVERIFY(panel->closeButton()->hasFocus());
    QTest::keyClick(panel->closeButton(), Qt::Key_Return);
    QVERIFY(!window->isInfoPanelOpen());
    QVERIFY(!panel->isAncestorOf(QApplication::focusWidget()));
    closeWindow(window);
}

void InfoPanelTests::pillsAndLink()
{
    // On a panel of its own: the link and the pills say what they are for
    QWidget host;
    host.resize(800, 600);
    auto *panel = new BomInfoPanel(&host);
    panel->setGeometry(500, 0, 300, 600);
    const std::shared_ptr<FakeMetadata> metadata = fake;
    panel->setMetadataReader([metadata](const QString &path) { return metadata->read(path); });
    panel->setGeocoder(nullptr);
    const QString photo = makePhoto("pills", "pills.png");
    fake->set("pills.png", metadataAt(-33.8568, 151.2153));
    BomInfoPanel::Photo shown;
    shown.path = photo;
    shown.size = QFileInfo(photo).size();
    shown.modified = QFileInfo(photo).lastModified();
    shown.dimensions = QSize(64, 48);
    shown.format = "png";
    panel->setPhoto(shown);
    panel->setOpen(true);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    QTRY_VERIFY(panel->mapsLink()->isVisible());

    QSignalSpy maps(panel, &BomInfoPanel::showInMapsRequested);
    QSignalSpy folder(panel, &BomInfoPanel::showInFolderRequested);
    QSignalSpy share(panel, &BomInfoPanel::shareRequested);
    QSignalSpy closing(panel, &BomInfoPanel::closeRequested);
    QTest::mouseClick(panel->mapsLink(), Qt::LeftButton, {}, panel->mapsLink()->rect().center());
    QCOMPARE(maps.size(), 1);
    QCOMPARE(maps.first().first().toUrl(),
             QUrl(QStringLiteral("maps://?ll=-33.856800,151.215300")));
    QTest::mouseClick(panel->folderButton(), Qt::LeftButton, {},
                      panel->folderButton()->rect().center());
    QCOMPARE(folder.size(), 1);
    QCOMPARE(folder.first().first().toString(), photo);
    QTest::mouseClick(panel->shareButton(), Qt::LeftButton, {},
                      panel->shareButton()->rect().center());
    QCOMPARE(share.size(), 1);
    QCOMPARE(share.first().at(0).toString(), photo);
    QCOMPARE(share.first().at(1).value<QWidget *>(), static_cast<QWidget *>(panel->shareButton()));
    // The close button is round: its corner isn't it
    QTest::mouseClick(panel->closeButton(), Qt::LeftButton, {}, QPoint(1, 1));
    QCOMPARE(closing.size(), 0);
    QTest::mouseClick(panel->closeButton(), Qt::LeftButton, {}, QPoint(14, 14));
    QCOMPARE(closing.size(), 1);
    // Clicks and double clicks on the panel stop there
    QMouseEvent press(QEvent::MouseButtonDblClick, QPointF(150, 500), QPointF(150, 500),
                      QPointF(panel->mapToGlobal(QPoint(150, 500))), Qt::LeftButton, Qt::LeftButton,
                      Qt::NoModifier);
    QCoreApplication::sendEvent(panel, &press);
    QVERIFY(press.isAccepted());

    // In the window, Share… shows the share menu by the pill (Open With here, without Cocoa)
    const QString windowPhoto = makePhoto("pills", "window.png");
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window);
    QVERIFY(openPhoto(window, windowPhoto));
    QTRY_VERIFY(!window->isOpenWithLookupPending());
    window->setInfoPanelOpen(true);
    BomInfoPanel *windowPanel = panelOf(window);
    QTRY_VERIFY(windowPanel->isShown());
    windowPanel->shareButton()->click();
    QMenu *menu = nullptr;
    QTRY_VERIFY((menu = visibleMenu()) != nullptr);
    const QRect pill(windowPanel->shareButton()->mapToGlobal(QPoint()),
                     windowPanel->shareButton()->size());
    QVERIFY(!menu->geometry().intersects(pill));
    menu->close();
    closeWindow(window);
}

void InfoPanelTests::fullScreen()
{
    const QString photo = makePhoto("fullscreen", "full.png", QSize(800, 600));
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window);
    QVERIFY(openPhoto(window, photo));
    window->setInfoPanelOpen(true);
    BomInfoPanel *panel = panelOf(window);
    QTRY_VERIFY(panel->isShown());
    window->showFullScreen();
    QTRY_VERIFY(window->isFullScreen());
    auto *graphicsView = window->findChild<QVGraphicsView *>();
    QTRY_COMPARE(panel->geometry().right(), graphicsView->viewport()->geometry().right());
    QCOMPARE(panel->width(), 300);
    QCOMPARE(panel->height(), graphicsView->viewport()->height());
    QVERIFY(panel->isVisible());
    QCOMPARE(graphicsView->contentRect().right() + 1, panel->geometry().left());
    window->showNormal();
    closeWindow(window);
}

void InfoPanelTests::sizeAsThePhotoShows()
{
    // A photo stored on its side with an orientation that turns it upright (as phones write them):
    // its size as it shows, and the format the reader read it as
    const QString path = dataDir.filePath("orientation/portrait.jpg");
    QDir().mkpath(QFileInfo(path).path());
    {
        QImage image(640, 480, QImage::Format_RGB32);
        image.fill(Qt::darkGreen);
        QBuffer buffer;
        buffer.open(QIODevice::WriteOnly);
        QVERIFY(image.save(&buffer, "JPEG"));
        // Qt doesn't write the orientation: an EXIF segment right after the start of the image,
        // big-endian TIFF with one entry, Orientation (0x0112) = 6, a quarter turn clockwise
        static const char exif[] = { '\xFF', '\xE1', 0x00, 0x22, 'E',  'x',  'i',  'f',  0,
                                     0,      'M',    'M',  0x00, 0x2A, 0x00, 0x00, 0x00, 0x08,
                                     0x00,   0x01,   0x01, 0x12, 0x00, 0x03, 0x00, 0x00, 0x00,
                                     0x01,   0x00,   0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
        QByteArray bytes = buffer.data();
        bytes.insert(2, exif, sizeof(exif));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write(bytes) == bytes.size());
    }
    QVERIFY(QImageReader(path).transformation().testFlag(QImageIOHandler::TransformationRotate90));
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window);
    BomInfoPanel *panel = panelOf(window);
    QVERIFY(openPhoto(window, path));
    QCOMPARE(window->getCurrentFileDetails().format, QByteArray("jpeg"));
    window->setInfoPanelOpen(true);
    QTRY_VERIFY(panel->isShown());
    QVERIFY2(valueOf(panel, "Dimensions").startsWith(QStringLiteral("480 × 640")),
             qPrintable(valueOf(panel, "Dimensions")));
    QVERIFY(valueOf(panel, "File").startsWith(QStringLiteral("JPEG · ")));
    closeWindow(window);
}

void InfoPanelTests::notKeptForNewWindows()
{
    // Open in one window; a new window starts with it closed (it isn't saved)
    const QString photo = makePhoto("session", "session.png");
    MainWindow *window = showWindow(QSize(1000, 700));
    QVERIFY(window);
    useFakes(window);
    QVERIFY(openPhoto(window, photo));
    window->setInfoPanelOpen(true);
    closeWindow(window);
    MainWindow *next = showWindow(QSize(1000, 700));
    QVERIFY(next);
    useFakes(next);
    QVERIFY(openPhoto(next, photo));
    QTest::qWait(150);
    QVERIFY(!next->isInfoPanelOpen());
    QVERIFY(!panelOf(next)->isVisible());
    closeWindow(next);
}

void InfoPanelTests::noTestPoseInOrdinaryBuilds()
{
    // main() set BOM_TEST_PANEL=open; builds without QV_TEST_IDENTITY ignore it
    QCOMPARE(qEnvironmentVariable("BOM_TEST_PANEL"), QStringLiteral("open"));
    const QString photo = makePhoto("nopose", "nopose.png");
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photo));
    QTest::qWait(800);
    QVERIFY(!window->isInfoPanelOpen());
    QVERIFY(!panelOf(window)->isVisible());
    closeWindow(window);
}

void InfoPanelTests::renderPreviews()
{
    // Off by default: BOM_INFOPANEL_RENDER_DIR=<folder> writes the window with the panel open, at
    // 1440x900 and 760x540, light and dark, with and without a place, and with a long name; in
    // Korean too with BOM_INFOPANEL_KO_QM=<qview_ko.qm>. BOM_INFOPANEL_PHOTO=<a copy of a photo>
    // shows that photo.
    const QString outputDir = qEnvironmentVariable("BOM_INFOPANEL_RENDER_DIR");
    if (outputDir.isEmpty())
        QSKIP("Set BOM_INFOPANEL_RENDER_DIR to write preview images");
    QVERIFY(QDir().mkpath(outputDir));

    const QString folder = dataDir.filePath("photos");
    QDir().mkpath(folder);
    QImage image;
    const QString source = qEnvironmentVariable("BOM_INFOPANEL_PHOTO");
    if (!source.isEmpty())
        image.load(source);
    if (image.isNull()) {
        image = QImage(2976, 1600, QImage::Format_RGB32);
        QPainter painter(&image);
        QLinearGradient gradient(0, 0, 0, 1600);
        gradient.setColorAt(0, QColor("#8FB8DE"));
        gradient.setColorAt(0.6, QColor("#E9D8C4"));
        gradient.setColorAt(1, QColor("#7A8C6E"));
        painter.fillRect(image.rect(), gradient);
    }
    const QString plain = QDir(folder).filePath("IMG_4203.jpg");
    const QString placed = QDir(folder).filePath("IMG_4204.jpg");
    const QString longName = QDir(folder).filePath(
            "Summer holiday at the beach with the whole family, late afternoon light 2026.jpg");
    for (const QString &path : { plain, placed, longName })
        QVERIFY(image.save(path, "JPEG", 90));
    for (const QString &path : { plain, placed, longName }) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadWrite));
        QVERIFY(file.setFileTime(QDateTime(QDate(2026, 12, 2), QTime(19, 39)),
                                 QFileDevice::FileModificationTime));
    }
    PhotoMetadata cameraOnly;
    cameraOnly.taken = QDateTime(QDate(2026, 12, 2), QTime(19, 39));
    cameraOnly.camera = QStringLiteral("Apple iPhone 15 Pro");
    PhotoMetadata withPlace = cameraOnly;
    withPlace.hasLocation = true;
    withPlace.latitude = 37.5665;
    withPlace.longitude = 126.978;
    fake->set("IMG_4203.jpg", cameraOnly);
    fake->set("IMG_4204.jpg", withPlace);
    PhotoMetadata longPhoto;
    fake->set(QFileInfo(longName).fileName(), longPhoto);

    const QString koreanCatalog = qEnvironmentVariable("BOM_INFOPANEL_KO_QM");
    const QStringList languages =
            koreanCatalog.isEmpty() ? QStringList{ "en" } : QStringList{ "en", "ko" };

    const auto save = [&](QWidget *window, const QString &name) {
        QImage shot(window->size() * 2, QImage::Format_ARGB32_Premultiplied);
        shot.setDevicePixelRatio(2);
        shot.fill(Qt::transparent);
        window->render(&shot);
        return shot.save(QDir(outputDir).filePath(name));
    };

    for (const QString &language : languages) {
        QTranslator translator;
        if (language == QLatin1String("ko")) {
            QVERIFY(translator.load(koreanCatalog));
            QCoreApplication::installTranslator(&translator);
        }
        const QString placeName = language == QLatin1String("ko")
                ? QStringLiteral("서울특별시, 대한민국")
                : QStringLiteral("Seoul, South Korea");
        for (int appearance : { 1, 2 }) {
            setOption("appearance", appearance);
            const QString tone = appearance == 1 ? "light" : "dark";
            for (const QSize &size : { QSize(1440, 900), QSize(760, 540) }) {
                for (const QString &kind :
                     { QStringLiteral("plain"), QStringLiteral("place"), QStringLiteral("long") }) {
                    MainWindow *window = showWindow(size);
                    QVERIFY(window);
                    useFakes(window, BomInfoPanel::HoldMsec, 0);
                    BomInfoPanel *panel = panelOf(window);
                    panel->setLanguage(language);
                    const QString path = kind == QLatin1String("plain") ? plain
                            : kind == QLatin1String("place")            ? placed
                                                                        : longName;
                    QVERIFY(openPhoto(window, path));
                    window->setInfoPanelOpen(true);
                    QTRY_VERIFY(panel->isShown());
                    QTRY_VERIFY(!panel->isWaitingForMetadata());
                    if (kind == QLatin1String("place")) {
                        // The coordinates first, then the name as the lookup brings it
                        QTRY_VERIFY(panel->mapsLink()->isVisible());
                        QVERIFY(save(window,
                                     QStringLiteral("panel-%1-%2-%3x%4-coords.png")
                                             .arg(language, tone)
                                             .arg(size.width())
                                             .arg(size.height())));
                        QTRY_VERIFY(!geocoder->requests.isEmpty());
                        geocoder->requests.last().done(placeName);
                        QCoreApplication::processEvents();
                    }
                    // The bar up, as when the mouse moves
                    QWindow *handle = window->windowHandle();
                    QTest::mouseMove(handle, QPoint(30, 60));
                    QTest::mouseMove(handle, QPoint(36, 64));
                    QVERIFY(save(window,
                                 QStringLiteral("panel-%1-%2-%3x%4-%5.png")
                                         .arg(language, tone)
                                         .arg(size.width())
                                         .arg(size.height())
                                         .arg(kind)));
                    closeWindow(window);
                }
            }
        }
        setOption("appearance", QVariant());
        if (language == QLatin1String("ko"))
            QCoreApplication::removeTranslator(&translator);
    }
}

namespace {

// Builds the app, opens a photo with the panel open while its metadata read is stuck (a reader that
// sleeps for half a minute), and goes: the app and its window must go at once, without waiting for
// the read. Run as its own test (BOM_INFOPANEL_QUIT_PROBE=1).
int quitProbe(int argc, char *argv[])
{
    QElapsedTimer clock;
    {
        QVApplication app(argc, argv);
        QTemporaryDir dir;
        QImage image(64, 48, QImage::Format_RGB32);
        image.fill(Qt::darkCyan);
        const QString photo = dir.filePath("stuck.png");
        if (!image.save(photo))
            return 2;
        auto *window = new MainWindow;
        auto *panel = window->findChild<BomInfoPanel *>();
        // Outlives the scope, as the stuck read does
        static std::atomic<bool> started(false);
        panel->setMetadataReader([](const QString &) {
            started = true;
            QThread::sleep(30);
            return PhotoMetadata();
        });
        window->resize(800, 600);
        window->show();
        window->openFile(photo);
        if (!QTest::qWaitFor([&]() { return window->getIsPixmapLoaded(); }, 5000))
            return 3;
        window->setInfoPanelOpen(true);
        if (!QTest::qWaitFor([&]() { return started.load(); }, 5000))
            return 4;
        // As a person quits: the window closes (and deletes itself), the event loop ends, and the
        // app goes
        clock.start();
        window->close();
        QTimer::singleShot(0, &app, &QCoreApplication::quit);
        app.exec();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
    const qint64 elapsed = clock.elapsed();
    printf("Quitting with a metadata read stuck took %lld ms\n", static_cast<long long>(elapsed));
    return elapsed < 3000 ? 0 : 1;
}

} // namespace

int main(int argc, char *argv[])
{
    // In a time zone with daylight saving (see takenDateTimeFromExif)
#ifdef Q_OS_UNIX
    qputenv("TZ", "America/Los_Angeles");
    tzset();
#endif
    // Settings go to a temporary INI file, never to the app's real settings
    QTemporaryDir settingsDir;
    if (!settingsDir.isValid())
        return 1;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());

    // The panel's pose for screenshots exists only in test-identity builds: with it set, an
    // ordinary build behaves as ever (noTestPoseInOrdinaryBuilds, and every test here)
    qputenv("BOM_TEST_PANEL", "open");

    if (qEnvironmentVariable("BOM_INFOPANEL_QUIT_PROBE") == QLatin1String("1"))
        return quitProbe(argc, argv);

    QVApplication app(argc, argv);
    const QString family = qEnvironmentVariable("BOM_INFOPANEL_FONT");
    if (!family.isEmpty()) {
        QFont font = QGuiApplication::font();
        font.setFamily(family);
        QGuiApplication::setFont(font);
    }
    InfoPanelTests infoPanelTests;
    return QTest::qExec(&infoPanelTests, argc, argv);
}

#include "tst_infopaneltests.moc"
