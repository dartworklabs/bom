#include <QtTest>

#include "bomcontrolbar.h"
#include "bominfopanel.h"
#include "bomtheme.h"
#include "bomtoast.h"
#include "mainwindow.h"
#include "qvapplication.h"
#include "qvgraphicsview.h"
#include "qvloadingindicator.h"

#include <QAbstractButton>
#include <QGraphicsPixmapItem>
#include <QGraphicsScene>
#include <QLayout>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTranslator>
#include <QVBoxLayout>
#include <QWindow>
#include <QtMath>

#include <functional>

#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
// Qt 6.12 moved drag events to QPointF positions
using DragPoint = QPointF;
#else
using DragPoint = QPoint;
#endif

using Button = BomControlBar::Button;
using Layout = BomControlBar::Layout;

namespace {

const Button allButtons[] = { Button::Previous, Button::Next,   Button::Rotate,
                              Button::Share,    Button::Delete, Button::Info };

// Stands in for a language whose words run long: every bar word three times over
class LongTranslator : public QTranslator
{
public:
    QString translate(const char *context, const char *sourceText, const char *disambiguation,
                      int n) const override
    {
        Q_UNUSED(disambiguation)
        Q_UNUSED(n)
        if (qstrcmp(context, "BomControlBar") != 0 || qstrcmp(sourceText, "%1 / %2") == 0)
            return {};
        const QString text = QString::fromUtf8(sourceText);
        return text + QLatin1Char(' ') + text + QLatin1Char(' ') + text;
    }

    bool isEmpty() const override { return false; }
};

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

// Records where the wheel turned over it
class WheelCanvas : public QWidget
{
public:
    using QWidget::QWidget;
    QList<QPointF> positions;

protected:
    void wheelEvent(QWheelEvent *event) override
    {
        positions.append(event->position());
        event->accept();
    }
};

QPoint centreInWindow(const QWidget *widget)
{
    return widget->mapTo(widget->window(), widget->rect().center());
}

// A plain window with a bar in it, as MainWindow has one over the graphics view
struct BarHost
{
    QWidget host;
    BomControlBar *bar;

    // With the waits out of the way and no fades, unless it keeps its own timings
    explicit BarHost(const QSize &size, bool ownTimings = false)
    {
        host.resize(size);
        bar = new BomControlBar(&host);
        bar->setPosition(2, 9);
        bar->setAvailable(true);
        if (!ownTimings)
            bar->setTimings(10000, 10000, 0);
        host.show();
    }

    QWindow *window() const { return host.windowHandle(); }

    // Moves the mouse in the window as a person does: into it, then across it
    void moveMouse(const QPoint &from, const QPoint &to) const
    {
        QTest::mouseMove(window(), from);
        QTest::mouseMove(window(), to);
    }

    void wakeUp() const { moveMouse(QPoint(10, 10), QPoint(24, 16)); }
};

// How long, in milliseconds, until the condition holds, looking every few milliseconds; -1 if it
// doesn't within the limit
qint64 timeUntil(const std::function<bool()> &condition, int limit)
{
    QElapsedTimer clock;
    clock.start();
    while (!condition() && clock.elapsed() < limit)
        QTest::qWait(4);
    return condition() ? clock.elapsed() : -1;
}

// The space between the bottom of one rectangle and the top of the one below it
int gapAbove(const QRect &upper, const QRect &lower)
{
    return lower.top() - (upper.top() + upper.height());
}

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

class ControlBarTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();

    void barGeometry_data();
    void barGeometry();
    void labelsDropBelow660();
    void barFitsNarrowWindow();
    void positionText();
    void buttonsEmitSignals();
    void showsOnMouseMove();
    void hidesWhenStill();
    void specTimings();
    void staysOverButton();
    void hidesAfterLeaving();
    void unavailableBarStaysHidden();
    void keyboardDoesNotShow();
    void doubleClickOnBarKeepsWindow();
    void tooltipsAndNames();
    void wheelOverBarReachesCanvas();
    void dropOnBarOpensFile();
    void buttonsDoTheWindowsActions();
    void positionFollowsThePhotoShown();
    void toastPlacement();
    void toastAction();
    void toastReplacedDuringPress();
    void noteFitsItsWidth();
    void noteTimeCountsOnScreen();
    void overlaysNeverOverlap();
    void contentInsetsCentreImage();
    void insetsTakingTheWholeView();
    void loadingPillPlacement();
    void overlaysClearTheFadingBar();
    void themeSwitchRepaints();
    void shareFallsBackToOpenWith();
    void shareMenuOpensWhatItShows();
    void shareMenuStaysOnScreen();
    void noTestPoseInOrdinaryBuilds();
    void renderPreviews();

private:
    // Writes (or with an invalid value, removes) one option and reloads the settings
    static void setOption(const QString &key, const QVariant &value);
    // What closing does, without the window's own close handling
    static void closeWindow(MainWindow *window);
    // A shown window with the bar's and the note's waits out of the way and no fades
    static MainWindow *showWindow(const QSize &size);
    // Opens the photo and waits for it
    static bool openPhoto(MainWindow *window, const QString &path);

    // The window's bar, note and loading pill as they are now (the pill loading, the note up):
    // inside the photo area, apart from each other, 10 or more above the bar, and showing exactly
    // where the rule has room for them
    static void checkOverlays(MainWindow *window, const QString &where);

    // The narrowest a note with "Undo" may be and keep its action readable, from the fonts: 6
    // at each end and "U" with an ellipsis
    static int narrowestNote(const QWidget *toast);

    // count PNGs in a folder of their own, photo-1.png on
    QStringList makeFolder(const QString &name, int count, const QSize &size = QSize(64, 48));

    QTemporaryDir dataDir;
};

void ControlBarTests::setOption(const QString &key, const QVariant &value)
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

void ControlBarTests::closeWindow(MainWindow *window)
{
    auto &actionManager = qvApp->getActionManager();
    const auto menus = window->findChildren<QMenu *>();
    for (const QMenu *menu : menus)
        actionManager.untrackClonedActions(menu);
    actionManager.untrackClonedActions(window->menuBar());
    qvApp->deleteFromLastActiveWindows(window);
    delete window;
}

MainWindow *ControlBarTests::showWindow(const QSize &size)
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

void ControlBarTests::checkOverlays(MainWindow *window, const QString &where)
{
    auto *bar = window->findChild<BomControlBar *>();
    auto *toast = window->findChild<BomToast *>();
    auto *graphicsView = window->findChild<QVGraphicsView *>();
    auto *indicator = graphicsView->findChild<QVLoadingIndicator *>();
    const QRect area = graphicsView->contentRect();
    const bool barShows = !bar->isHidden();
    const bool notePresent = toast->isShowing();
    const bool toastShows = !toast->isHidden();
    const bool pillShows = indicator->isVisible();
    const QRect barRect = bar->barRect();
    const QRect toastRect = toast->geometry();
    const QRect pill = indicator->pillRect();
    const QString context = QStringLiteral("%1: area %2x%3, bar %4 (%5), note %6/%7, pill %8")
                                    .arg(where)
                                    .arg(area.width())
                                    .arg(area.height())
                                    .arg(barShows)
                                    .arg(bar->revealAmount())
                                    .arg(notePresent)
                                    .arg(toastShows)
                                    .arg(pillShows);

    // The rule: the note 10 above the bar while it shows at all, in its place while it doesn't,
    // as wide as it may be (the area less 16 a side) with its action readable; the pill 10 above
    // whatever is below it (or 24 above the bottom), 8 + 28 + 8 wide at least; all 8 or more from
    // the top. What doesn't fit waits, the pill first.
    const int highest = area.top() + 8;
    const int lowest = area.top() + area.height();
    bool stacking = barShows;
    int stackBottom = barRect.top() - 10;
    const int toastBottom = barShows ? stackBottom : barRect.top() + (46 + 34) / 2;
    const bool toastFits = notePresent && area.width() - 32 >= narrowestNote(toast)
            && toastBottom - 34 >= highest && toastBottom <= lowest;
    QVERIFY2(toastShows == toastFits, qPrintable(context));
    if (toastFits) {
        stacking = true;
        stackBottom = toastBottom - 34 - 10;
    }
    const int pillBottom = stacking ? stackBottom : lowest - 24;
    const bool pillFits = pillBottom - 28 >= highest && 28 + 16 <= area.width();
    QVERIFY2(pillShows == pillFits, qPrintable(context));
    if (pillShows && indicator->showsText())
        QVERIFY2(pill.width() + 16 <= area.width(), qPrintable(context));
    if (pillShows && !indicator->showsText())
        QVERIFY2(pill.size() == QSize(28, 28), qPrintable(context));

    // What shows: inside the area, over nothing else, 10 or more above what is below it
    QList<QRect> shown;
    if (barShows) {
        QVERIFY2(area.contains(barRect), qPrintable(context));
        shown.append(barRect);
    }
    if (toastShows) {
        QVERIFY2(toastRect.height() == 34, qPrintable(context));
        QVERIFY2(toastRect.width() <= area.width() - 32, qPrintable(context));
        QVERIFY2(area.contains(toastRect), qPrintable(context));
        if (barShows)
            QVERIFY2(gapAbove(toastRect, barRect) >= 10, qPrintable(context));
        shown.append(toastRect);
    }
    if (pillShows) {
        QVERIFY2(area.contains(pill), qPrintable(context));
        if (toastShows)
            QVERIFY2(gapAbove(pill, toastRect) >= 10, qPrintable(context));
        else if (barShows)
            QVERIFY2(gapAbove(pill, barRect) >= 10, qPrintable(context));
        shown.append(pill);
    }
    for (int i = 0; i < shown.size(); ++i) {
        for (int j = i + 1; j < shown.size(); ++j)
            QVERIFY2(!shown.at(i).intersects(shown.at(j)), qPrintable(context));
    }
}

int ControlBarTests::narrowestNote(const QWidget *toast)
{
    const QFontMetricsF action(BomTheme::font(toast, 13, 600, -0.005));
    return 2 * 6 + qCeil(action.horizontalAdvance(QStringLiteral("U") + QChar(0x2026)));
}

bool ControlBarTests::openPhoto(MainWindow *window, const QString &path)
{
    window->openFile(path);
    return QTest::qWaitFor(
            [&]() {
                return window->getIsPixmapLoaded()
                        && window->getCurrentFileDetails().fileInfo.absoluteFilePath()
                        == QFileInfo(path).absoluteFilePath();
            },
            5000);
}

QStringList ControlBarTests::makeFolder(const QString &name, int count, const QSize &size)
{
    const QString folder = dataDir.filePath(name);
    QDir().mkpath(folder);
    QStringList paths;
    for (int i = 0; i < count; ++i) {
        QImage image(size, QImage::Format_RGB32);
        image.fill(QColor::fromHsv((i * 67) % 360, 120, 210));
        const QString path = QDir(folder).filePath(QStringLiteral("photo-%1.png").arg(i + 1));
        if (!image.save(path))
            return {};
        paths.append(path);
    }
    return paths;
}

void ControlBarTests::initTestCase()
{
    // main() points QSettings at a temporary INI file before the application reads any settings
    QCOMPARE(QSettings::defaultFormat(), QSettings::IniFormat);
    QSettings settings;
    QCOMPARE(settings.format(), QSettings::IniFormat);
    QVERIFY(!settings.fileName().contains("Library/Preferences"));
    QVERIFY(dataDir.isValid());
}

void ControlBarTests::init()
{
    {
        QSettings settings;
        settings.remove("options");
    }
    // There is no display to ask for a color space
    setOption("colorspaceconversion", 2);
}

void ControlBarTests::barGeometry_data()
{
    QTest::addColumn<QSize>("size");
    QTest::newRow("1440x900") << QSize(1440, 900);
    QTest::newRow("760x540") << QSize(760, 540);
}

void ControlBarTests::barGeometry()
{
    QFETCH(QSize, size);

    QWidget host;
    host.resize(size);
    auto *bar = new BomControlBar(&host);
    bar->setPosition(2, 9);
    bar->setArea(host.rect());

    // 46 high, 20 above the bottom, centred, with words (spec §6.2)
    const QRect rect = bar->barRect();
    QCOMPARE(bar->geometry(), rect);
    QCOMPARE(rect.height(), 46);
    QCOMPARE(rect.top() + rect.height(), size.height() - 20);
    QVERIFY2(qAbs(rect.left() - (size.width() - rect.left() - rect.width())) <= 1,
             qPrintable(QStringLiteral("%1 + %2 in %3")
                                .arg(rect.left())
                                .arg(rect.width())
                                .arg(size.width())));
    QCOMPARE(bar->layoutMode(), Layout::Labelled);

    // The approved PoC's spacing: 6 from the ends, buttons 34 high and 6 from the top, 2 between
    // neighbours, 13 between groups; Previous and Next round, the others with their words
    const auto at = [&](Button button) { return bar->button(button)->geometry(); };
    const QRect position = bar->positionRect();
    QCOMPARE(at(Button::Previous), QRect(6, 6, 34, 34));
    QCOMPARE(position.left(), 6 + 34 + 2);
    QCOMPARE(position.top(), 6);
    QCOMPARE(position.height(), 34);
    QCOMPARE(at(Button::Next), QRect(position.left() + position.width() + 2, 6, 34, 34));
    QCOMPARE(at(Button::Rotate).left(), at(Button::Next).left() + 34 + 13);
    QCOMPARE(at(Button::Share).left(), at(Button::Rotate).left() + at(Button::Rotate).width() + 2);
    QCOMPARE(at(Button::Delete).left(), at(Button::Share).left() + at(Button::Share).width() + 2);
    QCOMPARE(at(Button::Info).left(), at(Button::Delete).left() + at(Button::Delete).width() + 13);
    QCOMPARE(rect.width(), at(Button::Info).left() + at(Button::Info).width() + 6);

    // Words: 12, the 18 glyph, 6, the label at 13pt/600, 13
    for (Button button : { Button::Rotate, Button::Share, Button::Delete, Button::Info }) {
        QAbstractButton *widget = bar->button(button);
        QCOMPARE(widget->height(), 34);
        QCOMPARE(widget->y(), 6);
        const QFontMetricsF metrics(BomTheme::font(widget, 13, 600, -0.005));
        QCOMPARE(widget->width(),
                 qCeil(12 + 18 + 6 + metrics.horizontalAdvance(widget->text()) + 13));
    }

    // Masked to its rounded shape: the corners of its rectangle aren't the bar's
    QVERIFY(bar->mask().contains(QPoint(23, 23)));
    QVERIFY(bar->mask().contains(QPoint(rect.width() / 2, 0)));
    QVERIFY(!bar->mask().contains(QPoint(1, 1)));
    QVERIFY(!bar->mask().contains(QPoint(rect.width() - 2, 44)));
}

void ControlBarTests::labelsDropBelow660()
{
    QWidget host;
    auto *bar = new BomControlBar(&host);
    bar->setPosition(2, 9);
    const auto at = [&](int width, const QRect &area = QRect()) {
        host.resize(width, 400);
        bar->setArea(area.isNull() ? host.rect() : area);
        return bar->layoutMode();
    };

    // Words from a 660-wide window, icons only below it (spec §6.2)
    QCOMPARE(at(660), Layout::Labelled);
    QCOMPARE(at(659), Layout::IconsOnly);
    for (Button button : allButtons)
        QCOMPARE(bar->button(button)->size(), QSize(34, 34));
    QVERIFY(!bar->positionRect().isEmpty());
    QCOMPARE(at(1000), Layout::Labelled);

    // In a wide window whose photo area is too narrow for the words (the info panel open), icons
    QCOMPARE(at(1000, QRect(0, 0, 360, 400)), Layout::IconsOnly);
    const QRect rect = bar->barRect();
    QVERIFY(qAbs(rect.left() - (360 - rect.left() - rect.width())) <= 1);

    // Words three times as long: only where they fit
    LongTranslator translator;
    QCoreApplication::installTranslator(&translator);
    QCoreApplication::processEvents();
    QVERIFY(bar->button(Button::Rotate)->text().startsWith(QStringLiteral("Rotate Rotate")));
    for (int width : { 660, 800, 1000, 1440, 2000 }) {
        const Layout layout = at(width);
        QVERIFY(layout == Layout::Labelled || layout == Layout::IconsOnly);
        QVERIFY2(bar->barRect().width() <= width - 32, qPrintable(QString::number(width)));
    }
    QCOMPARE(at(659), Layout::IconsOnly);
    QCoreApplication::removeTranslator(&translator);
    QCoreApplication::processEvents();
}

void ControlBarTests::barFitsNarrowWindow()
{
    // The window at its smallest, laid out as it would be
    auto *window = new MainWindow;
    window->resize(1, 1);
    window->layout()->activate();
    window->centralWidget()->layout()->activate();
    auto *graphicsView = window->findChild<QVGraphicsView *>();
    auto *windowBar = window->findChild<BomControlBar *>();
    const QSize smallest = graphicsView->size();
    qInfo("Smallest window %dx%d, photo area %dx%d", window->width(), window->height(),
          smallest.width(), smallest.height());
    QCOMPARE(windowBar->area(), graphicsView->contentRect());
    if (windowBar->layoutMode() != Layout::Hidden)
        QVERIFY(QRect(QPoint(), smallest).contains(windowBar->barRect()));
    closeWindow(window);

    // Every width from there up: words, icons, the compact bar, or hidden; never past the area's
    // sides (16 each) or its top (8), and nothing on top of anything else
    QWidget host;
    auto *bar = new BomControlBar(&host);
    QHash<int, int> firstWidth;
    for (bool longWords : { false, true }) {
        LongTranslator translator;
        if (longWords) {
            QCoreApplication::installTranslator(&translator);
            QCoreApplication::processEvents();
        }
        for (int count : { 9, 1234 }) {
            bar->setPosition(count - 1, count);
            int lastRank = -1;
            for (int width = qMin(smallest.width(), 60); width <= 1440; ++width) {
                host.resize(width, 600);
                const QRect area(0, 0, width, 600);
                bar->setArea(area);
                const Layout layout = bar->layoutMode();
                const QRect rect = bar->barRect();
                const QString where = QStringLiteral("width %1, count %2%3")
                                              .arg(width)
                                              .arg(count)
                                              .arg(longWords ? ", long words" : "");

                // Hidden only where not even Previous and Next fit: 4 + 34 + 34 + 4 and 16 a side
                QCOMPARE((layout == Layout::Hidden), width - 32 < 76);
                if (layout == Layout::Hidden) {
                    QVERIFY(bar->isHidden());
                    lastRank = 0;
                    continue;
                }
                QVERIFY2(rect.left() >= area.left() + 16
                                 && rect.left() + rect.width() <= area.right() + 1 - 16,
                         qPrintable(where));
                QVERIFY(rect.top() >= area.top() + 8);
                QCOMPARE(rect.top() + rect.height(), area.bottom() + 1 - 20);
                if (width < 660)
                    QVERIFY2(layout != Layout::Labelled, qPrintable(where));

                // Inside the bar and apart
                QList<QRect> parts;
                int shown = 0;
                for (Button button : allButtons) {
                    if (!bar->button(button)->isHidden()) {
                        parts.append(bar->button(button)->geometry());
                        ++shown;
                    }
                }
                if (!bar->positionRect().isEmpty())
                    parts.append(bar->positionRect());
                const QRect inside(0, 0, rect.width(), rect.height());
                for (int i = 0; i < parts.size(); ++i) {
                    QVERIFY2(inside.contains(parts.at(i)), qPrintable(where));
                    for (int j = i + 1; j < parts.size(); ++j)
                        QVERIFY2(!parts.at(i).intersects(parts.at(j)), qPrintable(where));
                }

                // Previous and Next always; the others go Share, Info, Rotate, Delete
                QVERIFY(!bar->button(Button::Previous)->isHidden());
                QVERIFY(!bar->button(Button::Next)->isHidden());
                const auto shows = [&](Button button) { return !bar->button(button)->isHidden(); };
                if (shows(Button::Share))
                    QVERIFY(shows(Button::Info));
                if (shows(Button::Info))
                    QVERIFY(shows(Button::Rotate));
                if (shows(Button::Rotate))
                    QVERIFY(shows(Button::Delete));

                // Wider never shows less
                const int rank = (layout == Layout::Labelled            ? 300
                                          : layout == Layout::IconsOnly ? 200
                                                                        : 100)
                        + shown;
                QVERIFY2(rank >= lastRank, qPrintable(where));
                if (rank != lastRank && !longWords && !firstWidth.contains(rank * 10000 + count))
                    firstWidth.insert(rank * 10000 + count, width);
                lastRank = rank;
            }
        }
        if (longWords)
            QCoreApplication::removeTranslator(&translator);
    }
    for (int count : { 9, 1234 }) {
        qInfo("count %d: icons only from %d px, compact (all six) from %d px, words from %d px",
              count, firstWidth.value(206 * 10000 + count), firstWidth.value(106 * 10000 + count),
              firstWidth.value(306 * 10000 + count));
    }

    // Too short for the bar, 8 above it and 20 below: hidden
    host.resize(800, 600);
    bar->setArea(QRect(0, 0, 800, 73));
    QCOMPARE(bar->layoutMode(), Layout::Hidden);
    bar->setArea(QRect(0, 0, 800, 74));
    QVERIFY(bar->layoutMode() != Layout::Hidden);
}

void ControlBarTests::positionText()
{
    QWidget host;
    host.resize(800, 600);
    auto *bar = new BomControlBar(&host);
    bar->setArea(host.rect());

    bar->setPosition(2, 9);
    QCOMPARE(bar->positionText(), QStringLiteral("3 / 9"));
    QCOMPARE(bar->accessibleDescription(), QStringLiteral("3 / 9"));

    // The bar keeps its width from one photo to the next
    const int width = bar->barRect().width();
    for (int index = 0; index < 9; ++index) {
        bar->setPosition(index, 9);
        QCOMPARE(bar->positionText(), QStringLiteral("%1 / 9").arg(index + 1));
        QCOMPARE(bar->barRect().width(), width);
    }

    // No position without a place in a folder, but the room stays while there is a count
    bar->setPosition(-1, 9);
    QCOMPARE(bar->positionText(), QString());
    QCOMPARE(bar->barRect().width(), width);
    bar->setPosition(9, 9);
    QCOMPARE(bar->positionText(), QString());
    bar->setPosition(0, 0);
    QCOMPARE(bar->positionText(), QString());
    QVERIFY(bar->positionRect().isEmpty());
    QVERIFY(bar->barRect().width() < width);

    // More digits, more room
    bar->setPosition(9, 10);
    QCOMPARE(bar->positionText(), QStringLiteral("10 / 10"));
    QVERIFY(bar->barRect().width() > width);
}

void ControlBarTests::buttonsEmitSignals()
{
    BarHost host(QSize(780, 560));
    QVERIFY(QTest::qWaitForWindowExposed(&host.host));
    BomControlBar *bar = host.bar;
    host.wakeUp();
    QVERIFY(bar->isRevealed());
    QVERIFY(!bar->isHidden());

    QSignalSpy previous(bar, &BomControlBar::previousRequested);
    QSignalSpy next(bar, &BomControlBar::nextRequested);
    QSignalSpy rotate(bar, &BomControlBar::rotateRequested);
    QSignalSpy share(bar, &BomControlBar::shareRequested);
    QSignalSpy remove(bar, &BomControlBar::deleteRequested);
    QSignalSpy info(bar, &BomControlBar::infoToggled);
    const QList<QSignalSpy *> spies = { &previous, &next, &rotate, &share, &remove, &info };

    for (int i = 0; i < 6; ++i) {
        QAbstractButton *button = bar->button(allButtons[i]);
        QCOMPARE(host.host.childAt(centreInWindow(button)), button);
        QTest::mouseClick(host.window(), Qt::LeftButton, Qt::NoModifier, centreInWindow(button));
        for (int j = 0; j < 6; ++j)
            QCOMPARE(spies.at(j)->count(), j <= i ? 1 : 0);
    }

    // Info toggles, and says which way
    QCOMPARE(info.first().first().toBool(), true);
    QVERIFY(bar->isInfoOpen());
    QTest::mouseClick(host.window(), Qt::LeftButton, Qt::NoModifier,
                      centreInWindow(bar->button(Button::Info)));
    QCOMPARE(info.count(), 2);
    QCOMPARE(info.last().first().toBool(), false);
    QVERIFY(!bar->isInfoOpen());

    // Opened or closed from elsewhere: the look follows without a signal
    bar->setInfoOpen(true);
    QVERIFY(bar->isInfoOpen());
    QCOMPARE(info.count(), 2);
    bar->setInfoOpen(false);

    // From the keyboard: Space and Return
    QAbstractButton *nextButton = bar->button(Button::Next);
    QVERIFY(nextButton->focusPolicy() & Qt::TabFocus);
    QVERIFY(!(nextButton->focusPolicy() & Qt::ClickFocus));
    nextButton->setFocus(Qt::TabFocusReason);
    QTest::keyClick(nextButton, Qt::Key_Space);
    QCOMPARE(next.count(), 2);
    QTest::keyClick(nextButton, Qt::Key_Return);
    QCOMPARE(next.count(), 3);
}

void ControlBarTests::showsOnMouseMove()
{
    BarHost host(QSize(780, 560));
    QVERIFY(QTest::qWaitForWindowExposed(&host.host));
    BomControlBar *bar = host.bar;
    QVERIFY(bar->isHidden());
    QVERIFY(!bar->isRevealed());
    QCOMPARE(bar->revealAmount(), 0.0);

    // The mouse moving over the window brings it up
    host.moveMouse(QPoint(300, 200), QPoint(310, 204));
    QVERIFY(bar->isRevealed());
    QVERIFY(!bar->isHidden());
    QCOMPARE(bar->revealAmount(), 1.0);

    // A move to where the pointer already is (Qt or the system repeating it) is no movement
    bar->conceal();
    QVERIFY(bar->isHidden());
    const QPoint still(310, 204);
    QMouseEvent repeat(QEvent::MouseMove, QPointF(still), QPointF(host.host.mapToGlobal(still)),
                       Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(host.window(), &repeat);
    QVERIFY(!bar->isRevealed());
    QVERIFY(bar->isHidden());

    // A real move does
    const QPoint moved(330, 210);
    QMouseEvent move(QEvent::MouseMove, QPointF(moved), QPointF(host.host.mapToGlobal(moved)),
                     Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(host.window(), &move);
    QVERIFY(bar->isRevealed());
}

void ControlBarTests::hidesWhenStill()
{
    BarHost host(QSize(780, 560));
    QVERIFY(QTest::qWaitForWindowExposed(&host.host));
    BomControlBar *bar = host.bar;
    bar->setTimings(300, 10000, 0);

    QElapsedTimer still;
    host.wakeUp();
    still.start();
    QVERIFY(bar->isRevealed());
    QTest::qWait(120);
    QVERIFY(bar->isRevealed());
    QTRY_VERIFY_WITH_TIMEOUT(bar->isHidden(), 3000);
    QVERIFY(still.elapsed() >= 280);
    QCOMPARE(bar->revealAmount(), 0.0);

    // Moving again brings it back, and the wait starts over
    host.moveMouse(QPoint(100, 100), QPoint(120, 110));
    QVERIFY(bar->isRevealed());
}

void ControlBarTests::specTimings()
{
    // Spec §6.1: hidden 2.2 s after the mouse stops or 0.7 s after it leaves the window, fading in
    // and out in 160 ms. The bar as made, with its own timings, measured both ways.
    QCOMPARE(int(BomControlBar::IdleMsec), 2200);
    QCOMPARE(int(BomControlBar::LeaveMsec), 700);
    QCOMPARE(int(BomControlBar::FadeMsec), 160);

    BarHost host(QSize(780, 560), true);
    QVERIFY(QTest::qWaitForWindowExposed(&host.host));
    BomControlBar *bar = host.bar;
    const auto inRange = [](qint64 value, qint64 low, qint64 high) {
        return value >= low && value <= high;
    };

    // Fades in, in about 160 ms
    host.wakeUp();
    QElapsedTimer still;
    still.start();
    QVERIFY(bar->isRevealed());
    QVERIFY(bar->revealAmount() < 1.0);
    const qint64 fadeIn = timeUntil([&]() { return bar->revealAmount() >= 1.0; }, 2000);
    QVERIFY2(inRange(fadeIn, 120, 300), qPrintable(QString::number(fadeIn)));

    // The mouse still: it starts to fade 2.2 s after the last move, and is gone about 160 ms later
    timeUntil([&]() { return bar->revealAmount() < 1.0; }, 4000);
    const qint64 idle = still.elapsed();
    QVERIFY2(inRange(idle, 2150, 2600), qPrintable(QString::number(idle)));
    const qint64 fadeOut = timeUntil([&]() { return bar->isHidden(); }, 2000);
    QVERIFY2(inRange(fadeOut, 100, 300), qPrintable(QString::number(fadeOut)));

    // The mouse gone from the window: it starts to fade 0.7 s later
    host.moveMouse(QPoint(100, 100), QPoint(120, 110));
    QVERIFY(timeUntil([&]() { return bar->revealAmount() >= 1.0; }, 2000) >= 0);
    QEvent leave(QEvent::Leave);
    QCoreApplication::sendEvent(host.window(), &leave);
    const qint64 left = timeUntil([&]() { return bar->revealAmount() < 1.0; }, 2000);
    QVERIFY2(inRange(left, 650, 1000), qPrintable(QString::number(left)));
    const qint64 fadeAfterLeaving = timeUntil([&]() { return bar->isHidden(); }, 2000);
    QVERIFY2(inRange(fadeAfterLeaving, 100, 300), qPrintable(QString::number(fadeAfterLeaving)));
}

void ControlBarTests::staysOverButton()
{
    BarHost host(QSize(780, 560));
    QVERIFY(QTest::qWaitForWindowExposed(&host.host));
    BomControlBar *bar = host.bar;
    bar->setTimings(150, 10000, 0);
    host.wakeUp();
    QVERIFY(bar->isRevealed());

    // On a button, it stays however long the mouse rests there
    const QPoint onNext = centreInWindow(bar->button(Button::Next));
    host.moveMouse(onNext + QPoint(-3, 0), onNext);
    QTest::qWait(600);
    QVERIFY(bar->isRevealed());

    // So it does on the bar between its buttons
    const QPoint onPosition = bar->mapTo(&host.host, bar->positionRect().center());
    host.moveMouse(onPosition + QPoint(0, 2), onPosition);
    QTest::qWait(600);
    QVERIFY(bar->isRevealed());

    // Off the bar, it goes after the wait
    host.moveMouse(QPoint(40, 40), QPoint(30, 30));
    QTRY_VERIFY_WITH_TIMEOUT(bar->isHidden(), 2000);
}

void ControlBarTests::hidesAfterLeaving()
{
    BarHost host(QSize(780, 560));
    QVERIFY(QTest::qWaitForWindowExposed(&host.host));
    BomControlBar *bar = host.bar;
    bar->setTimings(10000, 120, 0);
    host.wakeUp();
    QVERIFY(bar->isRevealed());

    // The mouse left the window: gone after the shorter wait
    QElapsedTimer clock;
    QEvent leave(QEvent::Leave);
    QCoreApplication::sendEvent(host.window(), &leave);
    clock.start();
    QTRY_VERIFY_WITH_TIMEOUT(bar->isHidden(), 2000);
    QVERIFY(clock.elapsed() >= 100);

    // Back in before the wait is up: it stays
    host.moveMouse(QPoint(100, 100), QPoint(120, 110));
    QVERIFY(bar->isRevealed());
    QCoreApplication::sendEvent(host.window(), &leave);
    const QPoint inside(120, 110);
    QEnterEvent enter(QPointF(inside), QPointF(inside), QPointF(host.host.mapToGlobal(inside)));
    QCoreApplication::sendEvent(host.window(), &enter);
    QTest::qWait(400);
    QVERIFY(bar->isRevealed());
}

void ControlBarTests::unavailableBarStaysHidden()
{
    BarHost host(QSize(780, 560));
    QVERIFY(QTest::qWaitForWindowExposed(&host.host));
    BomControlBar *bar = host.bar;
    host.wakeUp();
    QVERIFY(bar->isRevealed());

    // A photo closing and the next one opening in one go (deleting, say) keep it up
    bar->setAvailable(false);
    bar->setAvailable(true);
    QCoreApplication::processEvents();
    QVERIFY(bar->isRevealed());

    // No photo: hidden, and the mouse doesn't bring it back
    bar->setAvailable(false);
    QTRY_VERIFY(bar->isHidden());
    host.moveMouse(QPoint(100, 100), QPoint(140, 120));
    QVERIFY(!bar->isRevealed());
    QVERIFY(bar->isHidden());
}

void ControlBarTests::keyboardDoesNotShow()
{
    const QStringList photos = makeFolder("keys", 3);
    QCOMPARE(photos.size(), 3);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.first()));
    auto *bar = window->findChild<BomControlBar *>();
    QTRY_COMPARE(bar->positionText(), QStringLiteral("1 / 3"));
    QVERIFY(bar->isAvailable());
    window->activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(window));
    QVERIFY(bar->isHidden());

    // Paging with the keys moves on and leaves the photo alone
    QTest::keyClick(window, Qt::Key_Right);
    QTRY_COMPARE(window->getCurrentFileDetails().fileInfo.fileName(),
                 QStringLiteral("photo-2.png"));
    QCOMPARE(bar->positionText(), QStringLiteral("2 / 3"));
    QTest::keyClick(window, Qt::Key_Right);
    QTRY_COMPARE(window->getCurrentFileDetails().fileInfo.fileName(),
                 QStringLiteral("photo-3.png"));
    QTest::qWait(50);
    QVERIFY(!bar->isRevealed());
    QVERIFY(bar->isHidden());

    // The mouse moving brings the bar
    QTest::mouseMove(window->windowHandle(), QPoint(200, 200));
    QTest::mouseMove(window->windowHandle(), QPoint(214, 206));
    QVERIFY(bar->isRevealed());
    QCOMPARE(bar->positionText(), QStringLiteral("3 / 3"));

    // Its buttons page too, and go where the keys go
    QTest::mouseClick(window->windowHandle(), Qt::LeftButton, Qt::NoModifier,
                      centreInWindow(bar->button(Button::Previous)));
    QTRY_COMPARE(window->getCurrentFileDetails().fileInfo.fileName(),
                 QStringLiteral("photo-2.png"));
    QCOMPARE(bar->positionText(), QStringLiteral("2 / 3"));
    QVERIFY(bar->isRevealed());

    closeWindow(window);
}

void ControlBarTests::doubleClickOnBarKeepsWindow()
{
    const QStringList photos = makeFolder("doubleclick", 3);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.at(1)));
    auto *bar = window->findChild<BomControlBar *>();
    auto *graphicsView = window->findChild<QVGraphicsView *>();
    QWindow *handle = window->windowHandle();
    QTest::mouseMove(handle, QPoint(200, 200));
    QTest::mouseMove(handle, QPoint(214, 206));
    QVERIFY(bar->isRevealed());

    // On the bar between its buttons: nothing, and certainly not full screen
    const QPoint blank = bar->mapTo(window, bar->positionRect().center());
    QCOMPARE(window->childAt(blank), bar);
    QTest::mouseDClick(handle, Qt::LeftButton, Qt::NoModifier, blank);
    QCoreApplication::processEvents();
    QVERIFY(!window->windowState().testFlag(Qt::WindowFullScreen));

    // On a button: it clicks, still no full screen
    QSignalSpy rotated(bar, &BomControlBar::rotateRequested);
    QTest::mouseDClick(handle, Qt::LeftButton, Qt::NoModifier,
                       centreInWindow(bar->button(Button::Rotate)));
    QCoreApplication::processEvents();
    QVERIFY(rotated.count() >= 1);
    QVERIFY(!window->windowState().testFlag(Qt::WindowFullScreen));

    // The corners of the bar's rectangle, outside its rounded shape, are the photo's
    const QPoint corner = bar->mapTo(window, QPoint(1, 1));
    QCOMPARE(window->childAt(corner), graphicsView->viewport());

    // On the photo, a double click goes full screen as before, with the same bar
    QTest::mouseDClick(handle, Qt::LeftButton, Qt::NoModifier,
                       graphicsView->mapTo(window, QPoint(120, 120)));
    QTRY_VERIFY(window->windowState().testFlag(Qt::WindowFullScreen));
    window->toggleFullScreen();
    QTRY_VERIFY(!window->windowState().testFlag(Qt::WindowFullScreen));

    closeWindow(window);
}

void ControlBarTests::tooltipsAndNames()
{
    auto *window = new MainWindow;
    auto *bar = window->findChild<BomControlBar *>();
    const auto shortcutOf = [](const char *action) {
        return qvApp->getActionManager().getAction(action)->shortcut().toString(
                QKeySequence::NativeText);
    };

    // "Name (shortcut)", the shortcut of the action the button stands for
    QCOMPARE(bar->button(Button::Previous)->toolTip(),
             QStringLiteral("Previous (%1)").arg(shortcutOf("previousfile")));
    QCOMPARE(bar->button(Button::Next)->toolTip(),
             QStringLiteral("Next (%1)").arg(shortcutOf("nextfile")));
    QCOMPARE(bar->button(Button::Rotate)->toolTip(),
             QStringLiteral("Rotate (%1)").arg(shortcutOf("rotateright")));
    QCOMPARE(bar->button(Button::Delete)->toolTip(),
             QStringLiteral("Delete (%1)").arg(shortcutOf("delete")));
    QCOMPARE(bar->button(Button::Info)->toolTip(),
             QStringLiteral("Info (%1)").arg(shortcutOf("showfileinfo")));
    QVERIFY(!shortcutOf("nextfile").isEmpty());

    // Share has no action, so no shortcut, today (shortcut changes are PR 10's): its tooltip is
    // its name alone. Once an action for it comes, the bar's tooltip should name its shortcut.
    QVERIFY(!qvApp->getActionManager().getActionLibrary().contains(QStringLiteral("share")));
    QCOMPARE(bar->button(Button::Share)->toolTip(), QStringLiteral("Share"));

    // The names, for screen readers and the icon-only bar
    const QStringList names = { "Previous", "Next", "Rotate", "Share", "Delete", "Info" };
    for (int i = 0; i < 6; ++i) {
        QCOMPARE(bar->button(allButtons[i])->text(), names.at(i));
        QCOMPARE(bar->button(allButtons[i])->accessibleName(), names.at(i));
    }

    // Without a photo there's nothing for them to do
    for (Button button : allButtons)
        QVERIFY(!bar->button(button)->isEnabled());

    closeWindow(window);
}

void ControlBarTests::wheelOverBarReachesCanvas()
{
    QWidget host;
    host.resize(780, 560);
    auto *canvas = new WheelCanvas(&host);
    canvas->setGeometry(host.rect());
    auto *bar = new BomControlBar(&host);
    bar->setCanvas(canvas);
    bar->setPosition(2, 9);
    bar->setAvailable(true);
    bar->setTimings(10000, 10000, 0);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    bar->reveal();
    QVERIFY(!bar->isHidden());

    // On the bar and on a button: the canvas turns, at that place in its own coordinates
    for (QWidget *receiver :
         { static_cast<QWidget *>(bar), static_cast<QWidget *>(bar->button(Button::Share)) }) {
        const QPoint local = receiver->rect().center();
        const QPoint global = receiver->mapToGlobal(local);
        QWheelEvent wheel(QPointF(local), QPointF(global), QPoint(), QPoint(0, 120), Qt::NoButton,
                          Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(receiver, &wheel);
        QVERIFY(!canvas->positions.isEmpty());
        QCOMPARE(canvas->positions.last(), QPointF(canvas->mapFromGlobal(global)));
    }
    QCOMPARE(canvas->positions.size(), 2);
}

void ControlBarTests::buttonsDoTheWindowsActions()
{
    const QStringList photos = makeFolder("actions", 3);
    // Shown and laid out: Info needs a window with room for the info panel
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.at(1)));
    auto *bar = window->findChild<BomControlBar *>();
    QTRY_COMPARE(bar->positionText(), QStringLiteral("2 / 3"));
    for (Button button : allButtons)
        QVERIFY(bar->button(button)->isEnabled());

    // Previous and Next: the window's previous and next file
    bar->button(Button::Next)->click();
    QTRY_COMPARE(window->getCurrentFileDetails().fileInfo.fileName(),
                 QStringLiteral("photo-3.png"));
    QCOMPARE(bar->positionText(), QStringLiteral("3 / 3"));
    bar->button(Button::Previous)->click();
    QTRY_COMPARE(window->getCurrentFileDetails().fileInfo.fileName(),
                 QStringLiteral("photo-2.png"));

    // Rotate: a quarter turn to the right, on screen
    auto *graphicsView = window->findChild<QVGraphicsView *>();
    QCOMPARE(graphicsView->getLoadedPixmap().size(), QSize(64, 48));
    bar->button(Button::Rotate)->click();
    QTRY_COMPARE(graphicsView->getLoadedPixmap().size(), QSize(48, 64));

    // Info: the info panel, on and off, and the button follows it (InfoPanelTests has the rest)
    auto *info = window->findChild<BomInfoPanel *>();
    bar->button(Button::Info)->click();
    QTRY_VERIFY(info->isShown());
    QVERIFY(bar->isInfoOpen());
    bar->button(Button::Info)->click();
    QTRY_VERIFY(!info->isShown());
    QVERIFY(!bar->isInfoOpen());
    window->toggleInfoPanel();
    QTRY_VERIFY(info->isShown());
    QVERIFY(bar->isInfoOpen());
    info->closeButton()->click();
    QTRY_VERIFY(!info->isShown());
    QVERIFY(!bar->isInfoOpen());

    // Delete: the window's delete, which asks first by default, about the photo showing
    bar->button(Button::Delete)->click();
    QMessageBox *question = nullptr;
    QTRY_VERIFY((question = window->findChild<QMessageBox *>()) != nullptr);
    QTRY_VERIFY(question->isVisible());
    QVERIFY2(question->text().contains(QStringLiteral("photo-2.png")),
             qPrintable(question->text()));
    question->reject();
    QVERIFY(QFile::exists(photos.at(1)));

    closeWindow(window);
}

void ControlBarTests::positionFollowsThePhotoShown()
{
    setOption("askdelete", true);
    const QStringList photos = makeFolder("slow", 3);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.first()));
    auto *bar = window->findChild<BomControlBar *>();
    auto *graphicsView = window->findChild<QVGraphicsView *>();
    QTRY_COMPARE(bar->positionText(), QStringLiteral("1 / 3"));

    // Let the reading ahead finish, then change the next photos on disk, larger, so they have to
    // be read again: slow loads
    QTest::qWait(300);
    for (int i : { 1, 2 }) {
        QImage image(2400, 1600, QImage::Format_RGB32);
        image.fill(QColor::fromHsv(40 * i, 90, 200));
        QVERIFY(image.save(photos.at(i)));
    }

    // Next twice while the second photo is still being read: the bar keeps describing the photo
    // showing
    bar->button(Button::Next)->click();
    QVERIFY(graphicsView->isLoading());
    QCOMPARE(bar->positionText(), QStringLiteral("1 / 3"));
    bar->button(Button::Next)->click();
    QVERIFY(graphicsView->isLoading());
    QCOMPARE(bar->positionText(), QStringLiteral("1 / 3"));

    // And acting on it: Delete asks about the photo showing
    bar->button(Button::Delete)->click();
    QMessageBox *question = window->findChild<QMessageBox *>();
    QVERIFY(question);
    QVERIFY2(question->text().contains(QStringLiteral("photo-1.png")),
             qPrintable(question->text()));
    question->reject();

    // The presses added up (#20): the third photo shows, and the bar moves with it
    QTRY_COMPARE_WITH_TIMEOUT(window->getCurrentFileDetails().fileInfo.fileName(),
                              QStringLiteral("photo-3.png"), 10000);
    QCOMPARE(bar->positionText(), QStringLiteral("3 / 3"));
    QVERIFY(QFile::exists(photos.first()));

    closeWindow(window);
}

void ControlBarTests::dropOnBarOpensFile()
{
    const QString photo = makeFolder("dropped", 1).value(0);
    QVERIFY(!photo.isEmpty());
    auto *window = new MainWindow;
    window->resize(780, 560);
    auto *bar = window->findChild<BomControlBar *>();
    QSignalSpy dropped(bar, &BomControlBar::mimeDataDropped);

    QMimeData mimeData;
    mimeData.setUrls({ QUrl::fromLocalFile(photo) });
    const DragPoint place(40, 23);
    QDragEnterEvent enter(place, Qt::CopyAction, &mimeData, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(bar, &enter);
    QVERIFY(enter.isAccepted());
    QDropEvent drop(place, Qt::CopyAction, &mimeData, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(bar, &drop);
    QCOMPARE(dropped.count(), 1);
    QTRY_VERIFY(window->getIsPixmapLoaded());
    QCOMPARE(window->getCurrentFileDetails().fileInfo.absoluteFilePath(),
             QFileInfo(photo).absoluteFilePath());

    closeWindow(window);
}

void ControlBarTests::toastPlacement()
{
    const QStringList photos = makeFolder("toast", 2);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.first()));
    auto *bar = window->findChild<BomControlBar *>();
    auto *toast = window->findChild<BomToast *>();
    auto *graphicsView = window->findChild<QVGraphicsView *>();
    QVERIFY(bar->isHidden());

    // The bar hidden: the note takes its place, on its middle line
    window->showToast(QStringLiteral("Moved to Trash"), QStringLiteral("Undo"), {}, 0);
    QVERIFY(!toast->isHidden());
    QCOMPARE(toast->height(), 34);
    QRect barRect = bar->barRect();
    QCOMPARE(toast->y(), barRect.top() + (46 - 34) / 2);
    const QRect area = graphicsView->contentRect();
    QVERIFY(qAbs(toast->x() - area.left() - (area.right() - toast->geometry().right())) <= 1);

    // The bar up: 10 above it
    QTest::mouseMove(window->windowHandle(), QPoint(200, 200));
    QTest::mouseMove(window->windowHandle(), QPoint(214, 206));
    QVERIFY(bar->isRevealed());
    barRect = bar->barRect();
    QCOMPARE(toast->y() + toast->height(), barRect.top() - 10);

    // One at a time: a new note replaces the old, re-centred
    window->showToast(QStringLiteral("Rotated"), QStringLiteral("Undo"), {}, 0);
    QCOMPARE(window->findChildren<BomToast *>().size(), 1);
    QCOMPARE(toast->text(), QStringLiteral("Rotated"));
    QCOMPARE(toast->y() + toast->height(), barRect.top() - 10);
    QVERIFY(qAbs(toast->x() - area.left() - (area.right() - toast->geometry().right())) <= 1);

    // The bar going: back into its place
    bar->conceal();
    QCOMPARE(toast->y(), barRect.top() + (46 - 34) / 2);

    // Too long for the window: it ends in an ellipsis inside the photo area
    window->showToast(QString(400, QLatin1Char('x')), QStringLiteral("Undo"), {}, 0);
    QVERIFY(toast->width() <= area.width() - 32);
    QVERIFY(toast->x() >= area.left() + 16);

    closeWindow(window);
}

void ControlBarTests::toastAction()
{
    QWidget host;
    host.resize(780, 560);
    auto *toast = new BomToast(&host);
    toast->setFadeDuration(0);
    toast->move(100, 100);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    QWindow *handle = host.windowHandle();

    // A click on the action runs it once and closes the note
    int calls = 0;
    toast->showMessage(
            QStringLiteral("Moved to Trash"), QStringLiteral("Undo"), [&]() { ++calls; }, 0);
    QAbstractButton *action = toast->actionButton();
    QVERIFY(!action->isHidden());
    QCOMPARE(action->text(), QStringLiteral("Undo"));
    QTest::mouseClick(handle, Qt::LeftButton, Qt::NoModifier, centreInWindow(action));
    QCOMPARE(calls, 1);
    QVERIFY(!toast->isShowing());
    QTRY_VERIFY(toast->isHidden());

    // From the keyboard: Tab reaches it on every platform, Return and Space press it
    toast->showMessage(QStringLiteral("Rotated"), QStringLiteral("Undo"), [&]() { ++calls; }, 0);
    QCOMPARE(action->focusPolicy(), Qt::StrongFocus);
    action->setFocus(Qt::TabFocusReason);
    QTest::keyClick(action, Qt::Key_Return);
    QCOMPARE(calls, 2);
    toast->showMessage(QStringLiteral("Rotated"), QStringLiteral("Undo"), [&]() { ++calls; }, 0);
    action->setFocus(Qt::TabFocusReason);
    QTest::keyClick(action, Qt::Key_Space);
    QCOMPARE(calls, 3);
    QTRY_VERIFY(toast->isHidden());
    QVERIFY(!action->hasFocus());

    // Its time up, it goes by itself (the pointer elsewhere); a note without an action has none
    QTest::mouseMove(handle, QPoint(600, 410));
    QTest::mouseMove(handle, QPoint(600, 400));
    toast->showMessage(QStringLiteral("Copied"), QString(), {}, 150);
    QVERIFY(action->isHidden());
    QTRY_VERIFY_WITH_TIMEOUT(toast->isHidden(), 2000);

    // The pointer resting on it holds it
    toast->showMessage(QStringLiteral("Moved to Trash"), QStringLiteral("Undo"), {}, 150);
    toast->move(200, 200);
    QTest::mouseMove(handle, QPoint(205, 217));
    QTest::mouseMove(handle, QPoint(210, 217));
    QVERIFY(toast->underMouse());
    QTest::qWait(500);
    QVERIFY(!toast->isHidden());
    QTest::mouseMove(handle, QPoint(600, 400));
    QTRY_VERIFY_WITH_TIMEOUT(toast->isHidden(), 2000);
}

void ControlBarTests::noteFitsItsWidth()
{
    QWidget host;
    host.resize(780, 560);
    auto *toast = new BomToast(&host);
    toast->setFadeDuration(0);
    toast->showMessage(QStringLiteral("Moved to Trash"), QStringLiteral("Undo"), {}, 0);

    // The parts, measured here: 16 at the ends, the words (13pt/500), 10, the dot, 10, the action
    // (13pt/600)
    const QFontMetricsF words(BomTheme::font(toast, 13, 500));
    const QFontMetricsF action(BomTheme::font(toast, 13, 600, -0.005));
    const int message = qCeil(words.horizontalAdvance(QStringLiteral("Moved to Trash")));
    const int dot = qCeil(words.horizontalAdvance(QString(QChar(0x00B7))));
    const int undo = qCeil(action.horizontalAdvance(QStringLiteral("Undo")));
    const int ellipsis = qCeil(words.horizontalAdvance(QString(QChar(0x2026))));
    const int whole = 2 * 16 + message + 2 * 10 + dot + undo;
    const int besideAction = 2 * 16 + 2 * 10 + dot + undo;

    for (int widest = 400; widest >= 0; --widest) {
        toast->setMaximumNoteWidth(widest);
        const int width = toast->width();
        const QString where = QStringLiteral("widest %1, note %2").arg(widest).arg(width);
        if (widest >= whole) {
            // All of it
            QVERIFY2(toast->fitsWidth() && width == whole, qPrintable(where));
        } else if (widest - besideAction >= 3 * ellipsis) {
            // The words shortened, beside the whole action
            QVERIFY2(toast->fitsWidth(), qPrintable(where));
            QVERIFY2(width <= widest && width > besideAction, qPrintable(where));
        } else if (widest >= 2 * 6 + undo) {
            // The action alone, with 6 to 16 at the ends
            const int padding = qBound(6, (widest - undo) / 2, 16);
            QVERIFY2(toast->fitsWidth() && width == 2 * padding + undo, qPrintable(where));
        } else if (widest >= narrowestNote(toast)) {
            // The action shortened, still more than an ellipsis
            QVERIFY2(toast->fitsWidth() && width <= widest, qPrintable(where));
        } else {
            // No readable action: it doesn't fit, and waits
            QVERIFY2(!toast->fitsWidth(), qPrintable(where));
        }
    }
}

void ControlBarTests::noteTimeCountsOnScreen()
{
    QWidget host;
    host.resize(780, 560);
    auto *toast = new BomToast(&host);
    toast->setFadeDuration(0);
    toast->move(100, 100);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    QTest::mouseMove(host.windowHandle(), QPoint(600, 410));
    QTest::mouseMove(host.windowHandle(), QPoint(600, 400));

    // Time stepped by hand: the note reads this clock, and checkTime() is its timer firing
    qint64 now = 1000;
    toast->setClock([&now]() { return now; });
    QEvent enter(QEvent::Enter);
    QEvent leave(QEvent::Leave);

    // Held back from the start, then let out before its time: its whole time on screen
    toast->setHeldBack(true);
    toast->showMessage(QStringLiteral("Moved to Trash"), QStringLiteral("Undo"), {}, 400);
    now += 250;
    toast->checkTime();
    QVERIFY(toast->isShowing());
    QVERIFY(toast->isHidden());
    toast->setHeldBack(false);
    QVERIFY(!toast->isHidden());
    now += 399;
    toast->checkTime();
    QVERIFY(!toast->isHidden());
    now += 2;
    toast->checkTime();
    QVERIFY(!toast->isShowing());
    QVERIFY(toast->isHidden());

    // Held back past its time: stale, dropped unseen, and gone for good
    toast->setHeldBack(true);
    toast->showMessage(QStringLiteral("Rotated"), QStringLiteral("Undo"), {}, 200);
    now += 201;
    toast->checkTime();
    QVERIFY(!toast->isShowing());
    toast->setHeldBack(false);
    QVERIFY(toast->isHidden());
    QVERIFY(!toast->isPresent());

    // The same when its timer is late (an 80 ms stall on a 30 ms note): let out after its time,
    // it never shows, not even before the events run
    toast->setHeldBack(true);
    toast->showMessage(QStringLiteral("Expired"), QStringLiteral("Undo"), {}, 30);
    now += 80;
    toast->setHeldBack(false);
    QVERIFY(toast->isHidden());
    QVERIFY(!toast->isShowing());
    QCoreApplication::processEvents();
    QVERIFY(toast->isHidden());

    // Held back (no room) when its time on screen ran out unnoticed: out of sight at once, not
    // left to fade over whatever needs the room, and not back once the events run
    toast->setFadeDuration(160);
    toast->showMessage(QStringLiteral("Moved to Trash"), QStringLiteral("Undo"), {}, 30);
    QVERIFY(!toast->isHidden());
    now += 80;
    toast->setHeldBack(true);
    QVERIFY(toast->isHidden());
    QVERIFY(!toast->isShowing());
    QTest::qWait(50);
    QVERIFY(toast->isHidden());
    toast->setHeldBack(false);
    QVERIFY(toast->isHidden());

    // The same when it is already fading out on its own
    toast->showMessage(QStringLiteral("Moved to Trash"), QStringLiteral("Undo"), {}, 30);
    QTest::qWait(250);
    QVERIFY(!toast->isHidden());
    now += 31;
    toast->checkTime();
    QVERIFY(!toast->isShowing());
    QVERIFY(!toast->isHidden());
    toast->setHeldBack(true);
    QVERIFY(toast->isHidden());
    QTest::qWait(50);
    QVERIFY(toast->isHidden());
    toast->setHeldBack(false);
    QVERIFY(toast->isHidden());
    toast->setFadeDuration(0);

    // The pointer or the focus coming in after its time on screen is up doesn't hold it
    toast->showMessage(QStringLiteral("Moved to Trash"), QStringLiteral("Undo"), {}, 100);
    QVERIFY(!toast->isHidden());
    now += 150;
    QCoreApplication::sendEvent(toast, &enter);
    QVERIFY(!toast->isShowing());
    QVERIFY(toast->isHidden());
    QCoreApplication::sendEvent(toast, &leave);
    toast->showMessage(QStringLiteral("Moved to Trash"), QStringLiteral("Undo"), {}, 100);
    now += 150;
    QFocusEvent focusIn(QEvent::FocusIn, Qt::TabFocusReason);
    QCoreApplication::sendEvent(toast->actionButton(), &focusIn);
    QVERIFY(!toast->isShowing());
    QVERIFY(toast->isHidden());

    // While the pointer is on it, its time stands still; leaving gives it its whole time again
    toast->showMessage(QStringLiteral("Moved to Trash"), QStringLiteral("Undo"), {}, 300);
    now += 200;
    QCoreApplication::sendEvent(toast, &enter);
    now += 5000;
    toast->checkTime();
    QVERIFY(!toast->isHidden());
    QCoreApplication::sendEvent(toast, &leave);
    now += 299;
    toast->checkTime();
    QVERIFY(!toast->isHidden());
    now += 2;
    toast->checkTime();
    QVERIFY(toast->isHidden());

    // Held back while the pointer rested on it: no time back for that, and once it has waited
    // its time it is gone, even when there is room again
    toast->showMessage(QStringLiteral("Moved to Trash"), QStringLiteral("Undo"), {}, 300);
    QCoreApplication::sendEvent(toast, &enter);
    now += 1000;
    toast->setHeldBack(true);
    QVERIFY(toast->isHidden());
    QVERIFY(toast->isShowing());
    now += 301;
    toast->setHeldBack(false);
    QVERIFY(toast->isHidden());
    QVERIFY(!toast->isShowing());

    // The real clock and timer too: a note held back for good is dropped after its time
    toast->setClock({});
    toast->setHeldBack(true);
    toast->showMessage(QStringLiteral("Rotated"), QStringLiteral("Undo"), {}, 50);
    QTRY_VERIFY_WITH_TIMEOUT(!toast->isShowing(), 2000);
    toast->setHeldBack(false);
    QVERIFY(toast->isHidden());
}

void ControlBarTests::toastReplacedDuringPress()
{
    QWidget host;
    host.resize(780, 560);
    auto *toast = new BomToast(&host);
    toast->setFadeDuration(0);
    toast->move(100, 100);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));

    // Undo held down on one note when another, with its own Undo in the same place, replaces it:
    // letting go runs neither
    int first = 0;
    int second = 0;
    toast->showMessage(
            QStringLiteral("Moved to Trash"), QStringLiteral("Undo"), [&]() { ++first; }, 0);
    QAbstractButton *action = toast->actionButton();
    const QPoint onAction = centreInWindow(action);
    QTest::mousePress(host.windowHandle(), Qt::LeftButton, Qt::NoModifier, onAction);
    QVERIFY(action->isDown());
    toast->showMessage(
            QStringLiteral("Moved to Trash"), QStringLiteral("Undo"), [&]() { ++second; }, 0);
    QVERIFY(!action->isDown());
    QCOMPARE(centreInWindow(action), onAction);
    QTest::mouseMove(host.windowHandle(), onAction + QPoint(1, 0));
    QTest::mouseRelease(host.windowHandle(), Qt::LeftButton, Qt::NoModifier, onAction);
    QCOMPARE(first, 0);
    QCOMPARE(second, 0);
    QVERIFY(toast->isShowing());

    // The same for Space held on the keyboard
    action->setFocus(Qt::TabFocusReason);
    QTest::keyPress(action, Qt::Key_Space);
    QVERIFY(action->isDown());
    toast->showMessage(QStringLiteral("Rotated"), QStringLiteral("Undo"), [&]() { ++first; }, 0);
    QTest::keyRelease(action, Qt::Key_Space);
    QCOMPARE(first, 0);
    QCOMPARE(second, 0);

    // A whole click on the new note's action runs it
    QTest::mouseClick(host.windowHandle(), Qt::LeftButton, Qt::NoModifier, centreInWindow(action));
    QCOMPARE(first, 1);
}

void ControlBarTests::overlaysNeverOverlap()
{
    const QStringList photos = makeFolder("overlap", 2);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.first()));
    auto *bar = window->findChild<BomControlBar *>();
    auto *toast = window->findChild<BomToast *>();
    auto *graphicsView = window->findChild<QVGraphicsView *>();
    auto *indicator = graphicsView->findChild<QVLoadingIndicator *>();
    indicator->setLoading(true);
    QTRY_VERIFY(indicator->isVisible());
    window->showToast(QStringLiteral("Moved to Trash"), QStringLiteral("Undo"), {}, 0);
    const QSize full = graphicsView->viewport()->size();
    const auto finish = [&]() {
        indicator->setLoading(false);
        closeWindow(window);
    };

    // Every photo area from the window's down to nothing (narrowed by the info panel, or the
    // smallest windows), with the bar hidden, just starting to fade in (it shows, at any opacity)
    // and fully up
    for (int width : { full.width(), 400, 200, 150, 108, 100, 88, 60, 44, 43, 30, 0 }) {
        for (int height = full.height(); height >= 0; height -= 3) {
            graphicsView->setContentInsets(
                    QMargins(0, full.height() - height, full.width() - width, 0));
            for (int state = 0; state < 3; ++state) {
                bar->hide();
                if (state > 0) {
                    bar->setTimings(10000, 10000, state == 1 ? 100000 : 0);
                    bar->reveal();
                }
                checkOverlays(window, QStringLiteral("state %1").arg(state));
                if (QTest::currentTestFailed()) {
                    finish();
                    return;
                }
            }
        }
    }

    // Roomy again: all of them back
    bar->hide();
    graphicsView->setContentInsets(QMargins());
    QVERIFY(!toast->isHidden());
    QVERIFY(indicator->isVisible());
    QVERIFY(indicator->showsText());
    finish();
}

void ControlBarTests::contentInsetsCentreImage()
{
    QWidget host;
    auto *layout = new QVBoxLayout(&host);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *view = new QVGraphicsView(&host);
    layout->addWidget(view);
    host.resize(800, 600);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    QCOMPARE(view->viewport()->size(), QSize(800, 600));

    const QString photo = makeFolder("insets", 1, QSize(1600, 800)).value(0);
    view->loadFile(photo);
    QTRY_VERIFY(view->getCurrentFileDetails().isPixmapLoaded);
    QGraphicsPixmapItem *item = nullptr;
    const auto items = view->scene()->items();
    for (QGraphicsItem *candidate : items) {
        if (auto *pixmapItem = qgraphicsitem_cast<QGraphicsPixmapItem *>(candidate))
            item = pixmapItem;
    }
    QVERIFY(item);
    // Where the photo shows, in the viewport, once the scaled pixmap has come. Its middle may be
    // a pixel off the area's, as without insets (the scroll position is whole pixels).
    const auto shown = [&]() {
        QTest::qWait(120);
        return view->mapFromScene(item->sceneBoundingRect()).boundingRect();
    };
    const auto check = [&](const QRect &area, const QSize &fitted) {
        const QRect rect = shown();
        const QString where = QStringLiteral("%1,%2 %3x%4 in %5,%6 %7x%8")
                                      .arg(rect.x())
                                      .arg(rect.y())
                                      .arg(rect.width())
                                      .arg(rect.height())
                                      .arg(area.x())
                                      .arg(area.y())
                                      .arg(area.width())
                                      .arg(area.height());
        QVERIFY2(qAbs((rect.left() + rect.right()) - (area.left() + area.right())) <= 4,
                 qPrintable(where));
        QVERIFY2(qAbs((rect.top() + rect.bottom()) - (area.top() + area.bottom())) <= 4,
                 qPrintable(where));
        QVERIFY2(qAbs(rect.width() - fitted.width()) <= 2, qPrintable(where));
        QVERIFY2(qAbs(rect.height() - fitted.height()) <= 2, qPrintable(where));
    };

    // Fitted to the whole view (overhanging 2 on each side, as before)
    check(QRect(0, 0, 800, 600), QSize(804, 402));

    // The info panel's 300 on the right: fitted and centred in the rest
    view->setContentInsets(QMargins(0, 0, 300, 0));
    QCOMPARE(view->contentRect(), QRect(0, 0, 500, 600));
    check(QRect(0, 0, 500, 600), QSize(504, 252));

    // On the other sides too
    view->setContentInsets(QMargins(100, 60, 0, 40));
    QCOMPARE(view->contentRect(), QRect(100, 60, 700, 500));
    check(QRect(100, 60, 700, 500), QSize(704, 352));

    // At the original size, centred in the area
    view->setContentInsets(QMargins(0, 0, 300, 0));
    view->originalSize();
    check(QRect(0, 0, 500, 600), QSize(1600, 800));

    // Back to none
    view->resetScale();
    view->setContentInsets(QMargins());
    QCOMPARE(view->contentRect(), QRect(0, 0, 800, 600));
    check(QRect(0, 0, 800, 600), QSize(804, 402));
}

void ControlBarTests::insetsTakingTheWholeView()
{
    QWidget host;
    auto *layout = new QVBoxLayout(&host);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *view = new QVGraphicsView(&host);
    layout->addWidget(view);
    host.resize(178, 320);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));

    const QString photo = makeFolder("whole", 1, QSize(1600, 800)).value(0);
    view->loadFile(photo);
    QTRY_VERIFY(view->getCurrentFileDetails().isPixmapLoaded);
    QTest::qWait(150);
    QGraphicsPixmapItem *item = nullptr;
    const auto items = view->scene()->items();
    for (QGraphicsItem *candidate : items) {
        if (auto *pixmapItem = qgraphicsitem_cast<QGraphicsPixmapItem *>(candidate))
            item = pixmapItem;
    }
    QVERIFY(item);
    const auto shown = [&]() {
        return view->mapFromScene(item->sceneBoundingRect()).boundingRect();
    };
    const QTransform before = view->transform();
    const QRect shownBefore = shown();

    // Insets wider than the view leave no photo area: the view changes nothing, now or later
    view->setContentInsets(QMargins(0, 0, view->viewport()->width() + 10, 0));
    QCOMPARE(view->contentRect().width(), 0);
    QCOMPARE(view->transform(), before);
    QTest::qWait(150);
    QCOMPARE(view->transform(), before);
    QCOMPARE(shown(), shownBefore);

    // Room again: fitted to it
    view->setContentInsets(QMargins(0, 0, 78, 0));
    QCOMPARE(view->contentRect().width(), 100);
    QTest::qWait(150);
    QVERIFY2(qAbs(shown().width() - 104) <= 2, qPrintable(QString::number(shown().width())));
}

void ControlBarTests::loadingPillPlacement()
{
    const QStringList photos = makeFolder("loading", 2);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.first()));
    auto *bar = window->findChild<BomControlBar *>();
    auto *graphicsView = window->findChild<QVGraphicsView *>();
    auto *indicator = graphicsView->findChild<QVLoadingIndicator *>();
    QVERIFY(indicator);

    indicator->setLoading(true);
    QTRY_VERIFY(indicator->isVisible());
    const QRect area = graphicsView->contentRect();

    // The bar hidden: where #20 put it, 24 above the bottom, a 28-high pill, centred
    QRect pill = indicator->pillRect();
    QCOMPARE(pill.height(), 28);
    QCOMPARE(pill.top() + pill.height(), area.top() + area.height() - 24);
    QVERIFY(qAbs(pill.left() - area.left() - (area.right() - pill.right())) <= 1);

    // The bar up: 10 above it
    QTest::mouseMove(window->windowHandle(), QPoint(200, 200));
    QTest::mouseMove(window->windowHandle(), QPoint(214, 206));
    QVERIFY(bar->isRevealed());
    pill = indicator->pillRect();
    QCOMPARE(pill.top() + pill.height(), bar->barRect().top() - 10);

    // A note there too: 10 above the note
    window->showToast(QStringLiteral("Moved to Trash"), QStringLiteral("Undo"), {}, 0);
    auto *toast = window->findChild<BomToast *>();
    QCOMPARE(indicator->pillRect().top() + 28, toast->y() - 10);

    // The bar and the note gone: back to its own place
    toast->dismiss();
    bar->conceal();
    QTRY_VERIFY(toast->isHidden());
    QCOMPARE(indicator->pillRect().top() + 28, area.top() + area.height() - 24);

    indicator->setLoading(false);
    QTRY_VERIFY(!indicator->isVisible());
    closeWindow(window);
}

void ControlBarTests::overlaysClearTheFadingBar()
{
    const QStringList photos = makeFolder("fading", 2);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.first()));
    auto *bar = window->findChild<BomControlBar *>();
    auto *toast = window->findChild<BomToast *>();
    auto *graphicsView = window->findChild<QVGraphicsView *>();
    auto *indicator = graphicsView->findChild<QVLoadingIndicator *>();
    // A slow fade, to look at it part-way
    bar->setTimings(10000, 10000, 400);
    indicator->setLoading(true);
    QTRY_VERIFY(indicator->isVisible());
    const QSize full = graphicsView->viewport()->size();
    const auto finish = [&]() {
        indicator->setLoading(false);
        closeWindow(window);
    };

    // Through the bar's fade in and out, end to end, in the whole window and in the smallest
    // photo area the compact bar fits (108 x 88), with and without the note
    for (const QSize &size : { full, QSize(108, 88) }) {
        graphicsView->setContentInsets(
                QMargins(0, full.height() - size.height(), full.width() - size.width(), 0));
        for (bool withNote : { true, false }) {
            if (withNote)
                window->showToast(QStringLiteral("Moved to Trash"), QStringLiteral("Undo"), {}, 0);
            else
                toast->dismiss();
            int partWay = 0;
            const auto sample = [&](const QString &where) {
                const qreal amount = bar->revealAmount();
                if (amount > 0 && amount < 1)
                    ++partWay;
                checkOverlays(window, where);
            };
            QElapsedTimer clock;
            bar->reveal();
            clock.start();
            while (bar->revealAmount() < 1.0 && clock.elapsed() < 3000) {
                sample(QStringLiteral("fading in"));
                if (QTest::currentTestFailed())
                    return finish();
                QTest::qWait(8);
            }
            QCOMPARE(bar->revealAmount(), 1.0);
            sample(QStringLiteral("up"));
            bar->conceal();
            clock.restart();
            while (!bar->isHidden() && clock.elapsed() < 3000) {
                sample(QStringLiteral("fading out"));
                if (QTest::currentTestFailed())
                    return finish();
                QTest::qWait(8);
            }
            QVERIFY(bar->isHidden());
            sample(QStringLiteral("hidden"));
            if (QTest::currentTestFailed())
                return finish();
            QVERIFY2(partWay >= 4, qPrintable(QString::number(partWay)));
        }
    }
    finish();
}

void ControlBarTests::themeSwitchRepaints()
{
    setOption("appearance", 1);
    BarHost host(QSize(780, 560));
    QVERIFY(QTest::qWaitForWindowExposed(&host.host));
    BomControlBar *bar = host.bar;
    host.wakeUp();
    QVERIFY(bar->isRevealed());

    // Just inside the left end of the bar: its fill
    const QPoint fill = bar->mapTo(&host.host, QPoint(4, 23));
    QImage image = host.host.grab().toImage();
    const qreal ratio = image.devicePixelRatio();
    const auto colorAt = [&](const QImage &from) {
        return from.pixelColor(qFloor(fill.x() * ratio), qFloor(fill.y() * ratio));
    };
    QVERIFY2(colorAt(image).lightness() > 240, qPrintable(colorAt(image).name()));

    // Dark: the bar repaints itself in the dark bar colour, without reopening
    PaintCounter paints;
    bar->button(Button::Next)->installEventFilter(&paints);
    setOption("appearance", 2);
    QTRY_VERIFY(paints.paints > 0);
    image = host.host.grab().toImage();
    QVERIFY2(colorAt(image).lightness() < 60, qPrintable(colorAt(image).name()));
    setOption("appearance", QVariant());
}

void ControlBarTests::shareFallsBackToOpenWith()
{
    const QStringList photos = makeFolder("share", 1);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.first()));
    auto *bar = window->findChild<BomControlBar *>();
    QTest::mouseMove(window->windowHandle(), QPoint(200, 200));
    QTest::mouseMove(window->windowHandle(), QPoint(214, 206));
    QVERIFY(bar->isRevealed());
    QAbstractButton *share = bar->button(Button::Share);
    QVERIFY(share->isEnabled());

    // Without macOS's share menu: the Open With menu, with its "other app" choice
    QSignalSpy shared(bar, &BomControlBar::shareRequested);
    QTest::mouseClick(window->windowHandle(), Qt::LeftButton, Qt::NoModifier,
                      centreInWindow(share));
    QCOMPARE(shared.count(), 1);
    QMenu *menu = nullptr;
    QTRY_VERIFY((menu = visibleMenu()) != nullptr);
    QStringList texts;
    const auto actions = menu->actions();
    for (const QAction *action : actions)
        texts.append(action->text());
    const QString other = qvApp->getActionManager().getAction("openwithother")->text();
    QVERIFY2(texts.contains(other), qPrintable(texts.join(QLatin1String(", "))));
    menu->close();
    QTRY_VERIFY(!visibleMenu());

    closeWindow(window);
}

void ControlBarTests::shareMenuOpensWhatItShows()
{
    const QStringList photos = makeFolder("sharemenu", 2);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    // The second photo first, so it is in the cache and opens at once later
    QVERIFY(openPhoto(window, photos.at(1)));
    QVERIFY(openPhoto(window, photos.first()));
    QTRY_VERIFY(!window->isOpenWithLookupPending());

    // Apps that say which of them opened what: each writes its name and the file it was given
    // (the script gets its name as $0, the marker as $1 and the photo, appended, as $2)
    const QString marker = dataDir.filePath("opened-with.txt");
    const auto app = [&](const QString &name, bool isDefault) {
        OpenWith::OpenWithItem item;
        item.name = name;
        item.exec = QStringLiteral("/bin/sh");
        item.args = QStringList{ QStringLiteral("-c"),
                                 QStringLiteral("printf '%s|%s' \"$0\" \"$2\" > \"$1\""), name,
                                 marker };
        item.isDefault = isDefault;
        return item;
    };
    window->populateOpenWithMenu(
            { app(QStringLiteral("Viewer A"), true), app(QStringLiteral("Editor B"), false) });

    window->sharePhoto();
    // Closing it deletes it
    QPointer<QMenu> menu = visibleMenu();
    QVERIFY(menu);

    // Each app entry shows the app it opens (the one it carries), then "Other..."
    const QString other = qvApp->getActionManager().getAction("openwithother")->text();
    const auto apps = [&]() {
        QStringList names;
        const auto actions = menu->actions();
        for (const QAction *action : actions) {
            if (action->data().userType() != qMetaTypeId<OpenWith::OpenWithItem>())
                continue;
            const auto item = action->data().value<OpenWith::OpenWithItem>();
            names.append(action->text() == item.name
                                 ? item.name
                                 : QStringLiteral("mismatch ") + action->text());
        }
        return names;
    };
    QCOMPARE(apps(), QStringList({ "Viewer A", "Editor B" }));
    QCOMPARE(menu->actions().constLast()->text(), other);

#ifdef Q_OS_UNIX
    // Choosing one opens the photo with that very app
    QAction *editor = nullptr;
    const auto actions = menu->actions();
    for (QAction *action : actions) {
        if (action->text() == QLatin1String("Editor B"))
            editor = action;
    }
    QVERIFY(editor);
    QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(editor).center());
    const auto written = [&]() {
        QFile file(marker);
        return file.open(QIODevice::ReadOnly) ? QString::fromLocal8Bit(file.readAll()) : QString();
    };
    QTRY_COMPARE(written(), QStringLiteral("Editor B|") + QDir::toNativeSeparators(photos.first()));
#endif
    if (menu)
        menu->close();
    QTRY_VERIFY(!visibleMenu());

    // The second photo, shown at once from the cache: while its own lookup is under way the menu
    // offers no apps (the first photo's are not its), and once it is done, only its own
    window->openFile(photos.at(1));
    QCOMPARE(window->getCurrentFileDetails().fileInfo.fileName(), QStringLiteral("photo-2.png"));
    QVERIFY(window->isOpenWithLookupPending());
    window->sharePhoto();
    menu = visibleMenu();
    QVERIFY(menu);
    QCOMPARE(apps(), QStringList());
    QTRY_VERIFY(!window->isOpenWithLookupPending());
    const QStringList found = apps();
    QVERIFY2(!found.contains(QStringLiteral("Viewer A")) && !found.contains("Editor B"),
             qPrintable(found.join(QLatin1String(", "))));
    QVERIFY(!found.join(QString()).contains(QLatin1String("mismatch")));

    // "Other..." under the mouse when apps arrive: the same entry, still selected; no more apps
    // than Open With lists
    const QPointer<QAction> otherEntry = menu->actions().constLast();
    QCOMPARE(otherEntry->text(), other);
    menu->setActiveAction(otherEntry);
    QList<OpenWith::OpenWithItem> many;
    for (int i = 1; i <= 12; ++i)
        many.append(app(QStringLiteral("App %1").arg(i), i == 1));
    window->populateOpenWithMenu(many);
    QVERIFY(otherEntry);
    QCOMPARE(menu->actions().constLast(), otherEntry.data());
    QCOMPARE(menu->activeAction(), otherEntry.data());
    QCOMPARE(apps().size(), 10);
    QCOMPARE(apps().constFirst(), QStringLiteral("App 1"));

    // Another photo showing closes it
    window->openFile(photos.first());
    QTRY_VERIFY(!visibleMenu());

    closeWindow(window);
}

void ControlBarTests::shareMenuStaysOnScreen()
{
    const QStringList photos = makeFolder("shareedges", 1);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.first()));
    QTRY_VERIFY(!window->isOpenWithLookupPending());
    auto *bar = window->findChild<BomControlBar *>();
    QAbstractButton *share = bar->button(Button::Share);
    const QRect screen = window->screen()->availableGeometry();

    // Ten apps with long names, for a menu both tall and wide
    QList<OpenWith::OpenWithItem> apps;
    for (int i = 1; i <= 10; ++i) {
        OpenWith::OpenWithItem item;
        item.name = QStringLiteral("An application with a rather long name, number %1").arg(i);
        item.exec = QStringLiteral("app-%1").arg(i);
        apps.append(item);
    }

    // The Share button near each edge and corner of the screen (the window moved partly off it)
    struct Edge
    {
        const char *name;
        QPoint shareAt;
    };
    const int middleX = screen.center().x();
    const int middleY = screen.center().y();
    const Edge edges[] = {
        { "top", QPoint(middleX, screen.top() + 4) },
        { "bottom", QPoint(middleX, screen.bottom() - 40) },
        { "left", QPoint(screen.left() + 4, middleY) },
        { "right", QPoint(screen.right() - 40, middleY) },
        { "top left", QPoint(screen.left() + 4, screen.top() + 4) },
        { "top right", QPoint(screen.right() - 40, screen.top() + 4) },
        { "bottom left", QPoint(screen.left() + 4, screen.bottom() - 40) },
        { "bottom right", QPoint(screen.right() - 40, screen.bottom() - 40) },
    };
    for (const Edge &edge : edges) {
        const QPoint shift = edge.shareAt - share->mapToGlobal(QPoint(0, 0));
        const QPoint target = window->pos() + shift;
        window->move(target);
        QTRY_COMPARE(window->pos(), target);
        const QRect anchor(share->mapToGlobal(QPoint(0, 0)), share->size());

        // As it opens with "Other..." alone, and once the apps fill it in
        window->populateOpenWithMenu({});
        window->sharePhoto();
        QMenu *menu = visibleMenu();
        QVERIFY(menu);
        for (int step = 0; step < 2; ++step) {
            if (step == 1) {
                menu->setActiveAction(menu->actions().constLast());
                window->populateOpenWithMenu(apps);
            }
            const QRect geometry = menu->geometry();
            const QString where = QStringLiteral("%1, step %2: menu %3,%4 %5x%6, share %7,%8")
                                          .arg(QLatin1String(edge.name))
                                          .arg(step)
                                          .arg(geometry.x())
                                          .arg(geometry.y())
                                          .arg(geometry.width())
                                          .arg(geometry.height())
                                          .arg(anchor.x())
                                          .arg(anchor.y());
            QVERIFY2(screen.contains(geometry), qPrintable(where));
            QVERIFY2(!geometry.intersects(anchor), qPrintable(where));
            if (step == 1)
                QVERIFY2(geometry.height() >= 11 * 10, qPrintable(where));
        }
        menu->close();
        QTRY_VERIFY(!visibleMenu());
    }

    // Too big for every side (long names in a font a sixteenth of this screen's height, so that the
    // eleven rows are taller than half the screen but stay in one column below a button above it,
    // whatever the screen's shape), the button above the screen
    // or in its middle: inside the screen's area, off the button, with "Other..." last and inside
    // it, every name shortened. In the middle neither side has room for every row, so some apps
    // are left out; below a button above the screen the menu has the whole height, where Qt sets
    // rows that are taller than the screen in columns, so all of them can stay.
    const int rowFont = qMax(12, screen.height() / 16);
    QList<OpenWith::OpenWithItem> many;
    for (int i = 1; i <= 30; ++i) {
        OpenWith::OpenWithItem item;
        item.name = QStringLiteral("App %1 ").arg(i) + QString(200, QLatin1Char('W'));
        item.exec = QStringLiteral("app-%1").arg(i);
        many.append(item);
    }
    const QString other = qvApp->getActionManager().getAction("openwithother")->text();
    const QPoint offScreen(screen.center().x(), screen.top() - 80);
    for (const QPoint &shareAt : { offScreen, screen.center() }) {
        const QPoint target = window->pos() + shareAt - share->mapToGlobal(QPoint(0, 0));
        window->move(target);
        QTRY_COMPARE(window->pos(), target);
        const QRect anchor(share->mapToGlobal(QPoint(0, 0)), share->size());
        window->populateOpenWithMenu({});
        window->sharePhoto();
        QPointer<QMenu> menu = visibleMenu();
        QVERIFY(menu);
        QFont large = menu->font();
        large.setPixelSize(rowFont);
        menu->setFont(large);
        window->populateOpenWithMenu(many);
        QVERIFY(menu);
        const QRect geometry = menu->geometry();
        QAction *last = menu->actions().constLast();
        const QString where = QStringLiteral("share at %1,%2: menu %3,%4 %5x%6, Other %7,%8")
                                      .arg(shareAt.x())
                                      .arg(shareAt.y())
                                      .arg(geometry.x())
                                      .arg(geometry.y())
                                      .arg(geometry.width())
                                      .arg(geometry.height())
                                      .arg(menu->actionGeometry(last).x())
                                      .arg(menu->actionGeometry(last).y());
        QVERIFY2(screen.contains(geometry), qPrintable(where));
        QVERIFY2(!geometry.intersects(anchor), qPrintable(where));
        QCOMPARE(last->text(), other);
        QVERIFY2(menu->rect().contains(menu->actionGeometry(last)), qPrintable(where));
        int appEntries = 0;
        int shortened = 0;
        const auto entries = menu->actions();
        for (const QAction *entry : entries) {
            if (entry->data().userType() != qMetaTypeId<OpenWith::OpenWithItem>())
                continue;
            ++appEntries;
            if (entry->text() != entry->data().value<OpenWith::OpenWithItem>().name)
                ++shortened;
        }
        const QString counts =
                QStringLiteral(", %1 apps, %2 shortened").arg(appEntries).arg(shortened);
        QVERIFY2(appEntries >= 1 && shortened == appEntries, qPrintable(where + counts));
        if (shareAt == screen.center())
            QVERIFY2(appEntries < 10, qPrintable(where + counts));
        if (menu)
            menu->close();
        QTRY_VERIFY(!visibleMenu());
    }

    closeWindow(window);
}

void ControlBarTests::noTestPoseInOrdinaryBuilds()
{
    // main() set the test-identity poses' variables; builds without QV_TEST_IDENTITY ignore them
    QVERIFY(qEnvironmentVariableIsSet("BOM_TEST_BAR"));
    const QStringList photos = makeFolder("nopose", 1);
    MainWindow *window = showWindow(QSize(780, 560));
    QVERIFY(window);
    QVERIFY(openPhoto(window, photos.first()));
    QTest::qWait(800);
    QVERIFY(window->findChild<BomControlBar *>()->isHidden());
    QVERIFY(window->findChild<BomToast *>()->isHidden());
    QVERIFY(!window->findChild<QVLoadingIndicator *>()->isVisible());
    closeWindow(window);
}

void ControlBarTests::renderPreviews()
{
    // Off by default: BOM_CONTROLBAR_RENDER_DIR=<folder> writes a photo window with the bar, in
    // light and dark, at the usual and narrow sizes, with hover, a note and the loading pill; in
    // Korean too with BOM_CONTROLBAR_KO_QM=<path of qview_ko.qm>. BOM_CONTROLBAR_PHOTO=<a copy of
    // a photo> shows that photo.
    const QString outputDir = qEnvironmentVariable("BOM_CONTROLBAR_RENDER_DIR");
    if (outputDir.isEmpty())
        QSKIP("Set BOM_CONTROLBAR_RENDER_DIR to write preview images");
    QVERIFY(QDir().mkpath(outputDir));

    // Nine photos, the third shown: "3 / 9"
    const QString folder = dataDir.filePath("previews");
    QDir().mkpath(folder);
    const QString source = qEnvironmentVariable("BOM_CONTROLBAR_PHOTO");
    QImage photo;
    if (!source.isEmpty())
        photo.load(source);
    if (photo.isNull()) {
        photo = QImage(1800, 1200, QImage::Format_RGB32);
        QPainter painter(&photo);
        QLinearGradient gradient(0, 0, 0, 1200);
        gradient.setColorAt(0, QColor("#8FB8DE"));
        gradient.setColorAt(0.6, QColor("#E9D8C4"));
        gradient.setColorAt(1, QColor("#7A8C6E"));
        painter.fillRect(photo.rect(), gradient);
    }
    for (int i = 1; i <= 9; ++i)
        QVERIFY(photo.save(QDir(folder).filePath(
                                   QStringLiteral("IMG_42%1.jpg").arg(i, 2, 10, QLatin1Char('0'))),
                           "JPEG", 90));
    const QString third = QDir(folder).filePath(QStringLiteral("IMG_4203.jpg"));

    const QString koreanCatalog = qEnvironmentVariable("BOM_CONTROLBAR_KO_QM");
    const QList<QPair<QString, QString>> languages = koreanCatalog.isEmpty()
            ? QList<QPair<QString, QString>>{ { "en", QString() } }
            : QList<QPair<QString, QString>>{ { "en", QString() }, { "ko", koreanCatalog } };

    const auto save = [&](QWidget *window, const QString &name) {
        QImage image(window->size() * 2, QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(2);
        image.fill(Qt::transparent);
        window->render(&image);
        return image.save(QDir(outputDir).filePath(name));
    };

    for (const auto &language : languages) {
        QTranslator translator;
        if (!language.second.isEmpty()) {
            QVERIFY(translator.load(language.second));
            QCoreApplication::installTranslator(&translator);
        }
        const bool korean = language.first == QLatin1String("ko");
        const QString noteText =
                korean ? QStringLiteral("휴지통으로 옮겼어요") : QStringLiteral("Moved to Trash");
        const QString noteAction = korean ? QStringLiteral("실행 취소") : QStringLiteral("Undo");

        for (int appearance : { 1, 2 }) {
            setOption("appearance", appearance);
            const QString tone = appearance == 1 ? "light" : "dark";
            for (const QSize &size : { QSize(1440, 900), QSize(760, 540), QSize(600, 460),
                                       QSize(300, 420), QSize(200, 320) }) {
                MainWindow *window = showWindow(size);
                QVERIFY(window);
                QVERIFY(openPhoto(window, third));
                auto *bar = window->findChild<BomControlBar *>();
                const QString stem = QStringLiteral("%1-%2-%3x%4")
                                             .arg(language.first, tone)
                                             .arg(size.width())
                                             .arg(size.height());
                QWindow *handle = window->windowHandle();
                QTest::mouseMove(handle, QPoint(30, 40));
                QTest::mouseMove(handle, QPoint(36, 44));
                QVERIFY(bar->isRevealed() || bar->layoutMode() == Layout::Hidden);
                QVERIFY(save(window, QStringLiteral("bar-%1.png").arg(stem)));

                if (size.width() >= 760) {
                    // The mouse on Rotate
                    const QPoint onRotate = centreInWindow(bar->button(Button::Rotate));
                    QTest::mouseMove(handle, onRotate + QPoint(-2, 0));
                    QTest::mouseMove(handle, onRotate);
                    QVERIFY(save(window, QStringLiteral("hover-%1.png").arg(stem)));

                    // A note above the bar, then the loading pill above both
                    window->showToast(noteText, noteAction, {}, 0);
                    QVERIFY(save(window, QStringLiteral("toast-%1.png").arg(stem)));
                    auto *indicator = window->findChild<QVLoadingIndicator *>();
                    indicator->setLoading(true);
                    QTRY_VERIFY(indicator->isVisible());
                    QTest::qWait(200);
                    QVERIFY(save(window, QStringLiteral("loading-toast-%1.png").arg(stem)));
                    window->findChild<BomToast *>()->dismiss();
                    QVERIFY(save(window, QStringLiteral("loading-bar-%1.png").arg(stem)));
                    bar->conceal();
                    QVERIFY(save(window, QStringLiteral("loading-%1.png").arg(stem)));
                    indicator->setLoading(false);
                } else {
                    // Narrow: the note and the loading pill as they fit
                    window->showToast(noteText, noteAction, {}, 0);
                    QVERIFY(!window->findChild<BomToast *>()->isHidden());
                    auto *indicator = window->findChild<QVLoadingIndicator *>();
                    indicator->setLoading(true);
                    QTRY_VERIFY(indicator->isVisible());
                    QTest::qWait(200);
                    QVERIFY(save(window, QStringLiteral("loading-toast-%1.png").arg(stem)));
                    indicator->setLoading(false);
                }
                closeWindow(window);
            }
        }
        setOption("appearance", QVariant());
        if (!language.second.isEmpty())
            QCoreApplication::removeTranslator(&translator);
    }
}

int main(int argc, char *argv[])
{
    // Settings go to a temporary INI file, never to the app's real settings
    QTemporaryDir settingsDir;
    if (!settingsDir.isValid())
        return 1;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());

    // The poses for screenshots exist only in test-identity builds: with them set, an ordinary
    // build must behave as ever (noTestPoseInOrdinaryBuilds, and every test here)
    qputenv("BOM_TEST_BAR", "pinned");
    qputenv("BOM_TEST_BAR_HOVER", "rotate");
    qputenv("BOM_TEST_TOAST", "Moved to Trash|Undo");
    qputenv("BOM_TEST_LOADING", "1");

    QVApplication app(argc, argv);
    ControlBarTests controlBarTests;
    return QTest::qExec(&controlBarTests, argc, argv);
}

#include "tst_controlbartests.moc"
