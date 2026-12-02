#include <QtTest>

#include "bomemptyview.h"
#include "bomglyphs.h"
#include "bompillbutton.h"
#include "bomshadow.h"
#include "bomtheme.h"
#include "qvapplication.h"
#include "qvgraphicsview.h"

#include <QAbstractButton>
#include <QDialog>
#include <QFileDialog>
#include <QImage>
#include <QLayout>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QToolTip>
#include <QTranslator>
#include <QVBoxLayout>
#include <QtMath>

#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
// Qt 6.12 moved drag events to QPointF positions
using DragPoint = QPointF;
#else
using DragPoint = QPoint;
#endif

namespace {

// Stands in for a language whose words run long: every guide string three times over
class LongTranslator : public QTranslator
{
public:
    QString translate(const char *context, const char *sourceText, const char *disambiguation,
                      int n) const override
    {
        Q_UNUSED(disambiguation)
        Q_UNUSED(n)
        if (qstrcmp(context, "BomEmptyView") != 0)
            return {};
        const QString text = QString::fromUtf8(sourceText);
        return text + QLatin1Char(' ') + text + QLatin1Char(' ') + text;
    }

    bool isEmpty() const override { return false; }
};

// Lengthens the Open pill's label by some dots, to try both even and odd pill widths
class PaddedTranslator : public QTranslator
{
public:
    int dots = 0;

    QString translate(const char *context, const char *sourceText, const char *disambiguation,
                      int n) const override
    {
        Q_UNUSED(disambiguation)
        Q_UNUSED(n)
        if (qstrcmp(context, "BomEmptyView") != 0 || qstrcmp(sourceText, "Open Photo") != 0)
            return {};
        return QStringLiteral("Open Photo") + QString(dots, QLatin1Char('.'));
    }

    bool isEmpty() const override { return false; }
};

// Records what reaches the graphics view's viewport, and keeps left clicks and drops from going
// further: the graphics view would ask Cocoa about a window the offscreen platform made
class ViewportEvents : public QObject
{
public:
    QList<QEvent::Type> types;
    Qt::KeyboardModifiers pressModifiers;

    int count(QEvent::Type type) const { return static_cast<int>(types.count(type)); }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        Q_UNUSED(watched)
        switch (event->type()) {
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseButtonDblClick: {
            types.append(event->type());
            const auto *mouseEvent = static_cast<QMouseEvent *>(event);
            if (event->type() == QEvent::MouseButtonPress)
                pressModifiers = mouseEvent->modifiers();
            return mouseEvent->button() == Qt::LeftButton;
        }
        case QEvent::ContextMenu:
        case QEvent::DragEnter:
        case QEvent::DragMove:
        case QEvent::DragLeave:
            types.append(event->type());
            return false;
        case QEvent::Drop:
            types.append(event->type());
            static_cast<QDropEvent *>(event)->acceptProposedAction();
            return true;
        default:
            return false;
        }
    }
};

// What the guide shows: the formats line, the icon, how many of the sentence's lines, and how the
// pills sit: 'r' side by side with words, 's' one above the other, 'i' round, icons only
struct GuideState
{
    bool formats;
    bool icon;
    int lines;
    char pills;

    bool operator==(const GuideState &other) const
    {
        return formats == other.formats && icon == other.icon && lines == other.lines
                && pills == other.pills;
    }
};

char *toString(const GuideState &state)
{
    return QTest::toString(QStringLiteral("formats %1, icon %2, lines %3, pills %4")
                                   .arg(state.formats)
                                   .arg(state.icon)
                                   .arg(state.lines)
                                   .arg(QLatin1Char(state.pills)));
}

GuideState stateOf(const BomEmptyView *view)
{
    const auto *open = static_cast<const BomPillButton *>(view->openButton());
    const auto *recent = static_cast<const BomPillButton *>(view->recentButton());
    // '?' if only one of them is round
    const char pills = open->isIconOnly() != recent->isIconOnly() ? '?'
            : open->isIconOnly()                                  ? 'i'
            : recent->geometry().top() > open->geometry().top()   ? 's'
                                                                  : 'r';
    return { !view->formatsRect().isNull(), !view->iconRect().isNull(),
             view->sentenceRect().height() / 34, pills };
}

// The widths and heights the guide's parts need, measured with the guide's own fonts
struct PartSizes
{
    int line1, line2, formats, formatsHeight, open, recent;
};

// The agreed rule, stated on its own: the first of pills side by side, stacked or round that fits
// with 8 px to spare all round; then, with 16 px to spare, leave out the formats line, the icon,
// the second line and the first line, in that order, until the rest fits
GuideState expectedState(int width, int freeHeight, const PartSizes &sizes)
{
    const auto fits = [&](int w, int h, int margin) {
        return w <= width - 2 * margin && h <= freeHeight - 2 * margin;
    };
    GuideState state{ true, true, 2, 'r' };
    int pillsWidth = sizes.open + 12 + sizes.recent;
    int pillsHeight = 46;
    if (!fits(pillsWidth, pillsHeight, 8)) {
        if (fits(qMax(sizes.open, sizes.recent), 104, 8)) {
            state.pills = 's';
            pillsWidth = qMax(sizes.open, sizes.recent);
            pillsHeight = 104;
        } else {
            state.pills = 'i';
            pillsWidth = 104;
        }
    }
    const auto blockFits = [&]() {
        if (!state.formats && !state.icon && state.lines == 0)
            return true;
        int w = pillsWidth;
        int h = pillsHeight;
        if (state.icon) {
            w = qMax(w, 104);
            h += 104 + 30;
        }
        if (state.lines > 0) {
            w = qMax(w, sizes.line1);
            h += state.lines * 34 + 36;
        }
        if (state.lines > 1)
            w = qMax(w, sizes.line2);
        if (state.formats) {
            w = qMax(w, sizes.formats);
            h += 18 + sizes.formatsHeight;
        }
        return fits(w, h, 16);
    };
    if (!blockFits())
        state.formats = false;
    if (!blockFits())
        state.icon = false;
    if (!blockFits())
        state.lines = 1;
    if (!blockFits())
        state.lines = 0;
    return state;
}

// WCAG 2 contrast ratio of two opaque colours
qreal contrast(const QColor &first, const QColor &second)
{
    const auto luminance = [](const QColor &color) {
        const auto linear = [](qreal c) {
            return c <= 0.04045 ? c / 12.92 : qPow((c + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF())
                + 0.0722 * linear(color.blueF());
    };
    const qreal a = luminance(first);
    const qreal b = luminance(second);
    return (qMax(a, b) + 0.05) / (qMin(a, b) + 0.05);
}

// The colour of the text's stems in a rectangle of the image (device pixels): the pixel least like
// the background
QColor stemColor(const QImage &image, const QRect &deviceRect, const QColor &background)
{
    QColor stem = background;
    int best = -1;
    const QRect area = deviceRect.intersected(image.rect());
    for (int y = area.top(); y <= area.bottom(); ++y) {
        for (int x = area.left(); x <= area.right(); ++x) {
            const QColor color = image.pixelColor(x, y);
            const int distance = qAbs(color.red() - background.red())
                    + qAbs(color.green() - background.green())
                    + qAbs(color.blue() - background.blue());
            if (distance > best) {
                best = distance;
                stem = color;
            }
        }
    }
    return stem;
}

} // namespace

// The empty window (spec §6.4): the guide a window without a photo shows instead of the first-run
// welcome dialog, and the glyphs and shadows it shares with later screens
class EmptyViewTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();

    void firstLaunchHasNoWelcomeDialog();
    void emptyViewFollowsFile();
    void layoutMatchesSpec_data();
    void layoutMatchesSpec();
    void smallWindowsKeepThePills_data();
    void smallWindowsKeepThePills();
    void layoutThresholds_data();
    void layoutThresholds();
    void pillsKeepTheirMargins_data();
    void pillsKeepTheirMargins();
    void smallestWindowWithPills();
    void smallestFullBlock();
    void customBackgroundStaysReadable();
    void recentMenuWithoutRecents();
    void recentMenuListsEight();
    void recentsSkipVanishedFiles();
    void openPillOpensDialog();
    void pillsWorkFromKeyboard();
    void guideLetsClicksThrough();
    void pillCornersBelongToTheCanvas_data();
    void pillCornersBelongToTheCanvas();
    void pillEdgesStayWhole_data();
    void pillEdgesStayWhole();
    void hidingDuringPressLeavesPillUp();
    void otherButtonsReachTheCanvas();
    void canvasTrackingIsLeftAlone();
    void canvasDragsStayBalanced();
    void dropsReachTheirTargets();
    void dropOnPillLoadsInWindow();
    void themeSwitchRepaints();
    void formatsLine();
    void fontSpacingFollowsDevice();
    void glyphsStayInBox_data();
    void glyphsStayInBox();
    void shadowIsCached();
    void renderPreviews();

private:
    // Writes (or with an invalid value, removes) one option and reloads the settings
    static void setOption(const QString &key, const QVariant &value);
    // Replaces the recents list with these files
    static void setRecents(const QStringList &paths);
    // What closing does without the Cocoa calls a never-shown window can't take
    static void closeWindow(MainWindow *window);
    // Lays out a window that is never shown (showing it would call into Cocoa)
    static void layOut(MainWindow *window, const QSize &size);
    static QColor colorAt(const QImage &image, const QPoint &point);
    // The guide's parts that show, in its parent's coordinates
    static QList<QRect> partsInParent(const BomEmptyView *view);
    // The smallest parent, with this titlebar inset, that shows the whole block
    static QSize smallestFullSize(int topInset);
    // What the guide's parts need, measured with its fonts (in English)
    static PartSizes measure(BomEmptyView *view);
    // The window drawn at twice its size
    static QImage renderTwice(MainWindow *window);

    // A small PNG in a folder of its own, so no other photo is next to it
    QString makePhoto(const QString &name, const QColor &color);

    QTemporaryDir dataDir;
};

void EmptyViewTests::setOption(const QString &key, const QVariant &value)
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

void EmptyViewTests::setRecents(const QStringList &paths)
{
    // Let the recents list finish saving what earlier tests opened, so it can't overwrite this
    QTest::qWait(600);
    QList<ActionManager::SRecent> recents;
    for (const QString &path : paths)
        recents.append({ QFileInfo(path).fileName(), path });
    {
        QSettings settings;
        settings.beginGroup("recents");
        settings.setValue("recentFiles", ActionManager::recentsListToVariantList(recents));
    }
    qvApp->getActionManager().loadRecentsList();
}

void EmptyViewTests::closeWindow(MainWindow *window)
{
    auto &actionManager = qvApp->getActionManager();
    const auto menus = window->findChildren<QMenu *>();
    for (const QMenu *menu : menus)
        actionManager.untrackClonedActions(menu);
    actionManager.untrackClonedActions(window->menuBar());
    qvApp->deleteFromLastActiveWindows(window);
    delete window;
}

void EmptyViewTests::layOut(MainWindow *window, const QSize &size)
{
    window->resize(size);
    window->layout()->activate();
    window->centralWidget()->layout()->activate();
    // A hidden window's children get their resize events only when shown, so place the guide now
    window->findChild<BomEmptyView *>()->relayout();
}

QColor EmptyViewTests::colorAt(const QImage &image, const QPoint &point)
{
    const qreal ratio = image.devicePixelRatio();
    return image.pixelColor(qFloor(point.x() * ratio), qFloor(point.y() * ratio));
}

QList<QRect> EmptyViewTests::partsInParent(const BomEmptyView *view)
{
    QList<QRect> parts;
    for (const QRect &part : { view->iconRect(), view->sentenceRect(), view->formatsRect() }) {
        if (!part.isNull())
            parts.append(part.translated(view->pos()));
    }
    parts.append(view->openButton()->geometry());
    parts.append(view->recentButton()->geometry());
    return parts;
}

QSize EmptyViewTests::smallestFullSize(int topInset)
{
    QWidget host;
    auto *view = new BomEmptyView(&host);
    view->setTopInset(topInset);
    const auto showsAll = [&](const QSize &size) {
        host.resize(size);
        view->relayout();
        return !view->formatsRect().isNull();
    };
    int width = 100;
    while (width < 2000 && !showsAll(QSize(width, 2000)))
        ++width;
    int height = 100;
    while (height < 2000 && !showsAll(QSize(2000, height)))
        ++height;
    return QSize(width, height);
}

PartSizes EmptyViewTests::measure(BomEmptyView *view)
{
    const QFontMetricsF sentence(BomTheme::font(view, 26, 600, -0.024));
    const QFontMetricsF formats(BomTheme::font(view, 12.5, 400));
    auto *open = static_cast<BomPillButton *>(view->openButton());
    auto *recent = static_cast<BomPillButton *>(view->recentButton());
    return { qCeil(sentence.horizontalAdvance(QStringLiteral("Drag a photo here."))),
             qCeil(sentence.horizontalAdvance(QStringLiteral("Or pick one to open."))),
             qCeil(formats.horizontalAdvance(BomEmptyView::formatsText())),
             qCeil(formats.height()),
             open->labelledSizeHint().width(),
             recent->labelledSizeHint().width() };
}

QImage EmptyViewTests::renderTwice(MainWindow *window)
{
    QImage image(window->size() * 2, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(2);
    image.fill(Qt::transparent);
    window->render(&image);
    return image;
}

QString EmptyViewTests::makePhoto(const QString &name, const QColor &color)
{
    const QString folder = dataDir.filePath(QFileInfo(name).completeBaseName());
    QDir().mkpath(folder);
    QImage image(64, 48, QImage::Format_RGB32);
    image.fill(color);
    const QString path = QDir(folder).filePath(name);
    if (!image.save(path))
        return {};
    return path;
}

void EmptyViewTests::initTestCase()
{
    // main() points QSettings at a temporary INI file before the application reads any settings
    QCOMPARE(QSettings::defaultFormat(), QSettings::IniFormat);
    QSettings settings;
    QCOMPARE(settings.format(), QSettings::IniFormat);
    QVERIFY(!settings.fileName().contains("Library/Preferences"));
    QVERIFY(dataDir.isValid());
}

void EmptyViewTests::init()
{
    {
        QSettings settings;
        settings.remove("options");
    }
    // Windows are never shown, so there is no display to ask for a color space
    setOption("colorspaceconversion", 2);
}

void EmptyViewTests::firstLaunchHasNoWelcomeDialog()
{
    // Fresh settings, as on the first launch
    {
        QSettings settings;
        QVERIFY(!settings.contains("firstlaunch"));
    }

    auto *window = new MainWindow;
    QCoreApplication::processEvents();

    // No dialog of any kind, and nothing written to the old key
    const auto topLevelWidgets = QApplication::topLevelWidgets();
    for (const QWidget *widget : topLevelWidgets) {
        QVERIFY2(!qobject_cast<const QDialog *>(widget) || !widget->isVisible(),
                 widget->metaObject()->className());
    }
    {
        QSettings settings;
        QVERIFY(!settings.contains("firstlaunch"));
    }

    // The Help menu's "Welcome" is gone too
    QVERIFY(!qvApp->getActionManager().getActionLibrary().contains("welcome"));
    const auto actions = ActionManager::getAllNestedActions(window->menuBar()->actions());
    for (const QAction *action : actions)
        QVERIFY(action->data().toStringList().value(0) != QLatin1String("welcome"));

    // The guide is there instead
    auto *emptyView = window->findChild<BomEmptyView *>();
    QVERIFY(emptyView);
    QVERIFY(!emptyView->isHidden());

    closeWindow(window);
}

void EmptyViewTests::emptyViewFollowsFile()
{
    const QString photo = makePhoto("follow.png", Qt::red);
    QVERIFY(!photo.isEmpty());

    auto *window = new MainWindow;
    auto *emptyView = window->findChild<BomEmptyView *>();
    QVERIFY(emptyView);
    QVERIFY(!emptyView->isHidden());
    QVERIFY(!emptyView->openButton()->isHidden());

    // Gone as soon as a photo is on its way, pills too, and while it shows
    window->openFile(photo);
    QVERIFY(emptyView->isHidden());
    QVERIFY(emptyView->openButton()->isHidden());
    QVERIFY(emptyView->recentButton()->isHidden());
    QTRY_VERIFY(window->getIsPixmapLoaded());
    QVERIFY(emptyView->isHidden());

    // Back when the last photo closes: delete it (a copy in a temporary folder) for good
    window->deleteFile(true);
    QVERIFY(!QFile::exists(photo));
    QTRY_VERIFY(!emptyView->isHidden());
    QVERIFY(!emptyView->openButton()->isHidden());
    QVERIFY(!window->getIsPixmapLoaded());

    // Not over a photo that couldn't be opened, where the window shows the error
    const QString broken = dataDir.filePath("broken/broken.png");
    QDir().mkpath(QFileInfo(broken).path());
    {
        QFile file(broken);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("not a png");
    }
    window->openFile(broken);
    QTRY_VERIFY(window->getCurrentFileDetails().errorData.hasError);
    QVERIFY(emptyView->isHidden());

    closeWindow(window);
}

void EmptyViewTests::layoutMatchesSpec_data()
{
    QTest::addColumn<QSize>("size");
    QTest::addColumn<int>("topInset");

    QTest::newRow("1440x900") << QSize(1440, 900) << 0;
    QTest::newRow("760x540") << QSize(760, 540) << 0;
    QTest::newRow("760x540, titlebar over the top") << QSize(760, 540) << 28;
}

void EmptyViewTests::layoutMatchesSpec()
{
    QFETCH(QSize, size);
    QFETCH(int, topInset);

    QWidget host;
    host.resize(size);
    auto *view = new BomEmptyView(&host);
    view->setTopInset(topInset);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));

    // Spec §6.1: icon 104; 30 to the sentence; two lines 34 apart; 36 to the pills; pills 46
    // high and 12 apart. Geometry is in device-independent pixels, in the window's coordinates.
    const QRect icon = view->iconRect().translated(view->pos());
    QCOMPARE(icon.size(), QSize(104, 104));
    const QRect sentence = view->sentenceRect().translated(view->pos());
    QCOMPARE(sentence.top() - (icon.top() + icon.height()), 30);
    QCOMPARE(sentence.height(), 2 * 34);

    const QRect open = view->openButton()->geometry();
    const QRect recent = view->recentButton()->geometry();
    QCOMPARE(view->openButton()->parentWidget(), &host);
    QCOMPARE(open.top() - (sentence.top() + sentence.height()), 36);
    QCOMPARE(open.height(), 46);
    QCOMPARE(recent.height(), 46);
    QCOMPARE(recent.top(), open.top());
    QCOMPARE(recent.left() - (open.left() + open.width()), 12);
    QCOMPARE(open.width(), view->openButton()->sizeHint().width());
    QCOMPARE(recent.width(), view->recentButton()->sizeHint().width());

    // One centre line for the icon, the sentence and the pair of pills
    const int iconMiddle2 = 2 * icon.left() + icon.width();
    QVERIFY(qAbs(2 * sentence.left() + sentence.width() - iconMiddle2) <= 1);
    QVERIFY(qAbs(open.left() + recent.left() + recent.width() - iconMiddle2) <= 1);

    // The formats line under the pills
    const QRect formats = view->formatsRect().translated(view->pos());
    QVERIFY(!formats.isEmpty());
    QCOMPARE(formats.top() - (open.top() + open.height()), 18);
    QVERIFY(qAbs(2 * formats.left() + formats.width() - iconMiddle2) <= 1);

    // All of it inside the window and centred across it, below the titlebar
    const QRect content = icon.united(sentence).united(open).united(recent).united(formats);
    QVERIFY(view->geometry().contains(content));
    QVERIFY(host.rect().contains(content));
    QVERIFY(qAbs(2 * view->geometry().left() + view->width() - size.width()) <= 1);
    QVERIFY(icon.top() >= topInset + 16);

    // Roughly in the middle of the free height, a little above it
    const int contentMiddle = content.center().y();
    const int freeMiddle = topInset + (size.height() - topInset) / 2;
    QVERIFY2(contentMiddle < freeMiddle && contentMiddle > freeMiddle - 40,
             qPrintable(QStringLiteral("%1 vs %2").arg(contentMiddle).arg(freeMiddle)));
}

void EmptyViewTests::smallWindowsKeepThePills_data()
{
    QTest::addColumn<QSize>("size");
    QTest::addColumn<int>("topInset");
    QTest::addColumn<bool>("longWords");

    for (const QSize &size :
         { QSize(88, 88), QSize(119, 61), QSize(120, 62), QSize(150, 200), QSize(200, 88),
           QSize(200, 108), QSize(200, 220), QSize(320, 240), QSize(480, 360), QSize(400, 560),
           QSize(760, 540), QSize(1440, 900) }) {
        for (int topInset : { 0, 28 }) {
            for (bool longWords : { false, true }) {
                QTest::addRow("%dx%d inset %d%s", size.width(), size.height(), topInset,
                              longWords ? " long words" : "")
                        << size << topInset << longWords;
            }
        }
    }
}

void EmptyViewTests::smallWindowsKeepThePills()
{
    QFETCH(QSize, size);
    QFETCH(int, topInset);
    QFETCH(bool, longWords);

    LongTranslator translator;
    if (longWords)
        QCoreApplication::installTranslator(&translator);

    QWidget host;
    host.resize(size);
    auto *view = new BomEmptyView(&host);
    view->setTopInset(topInset);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    QCoreApplication::processEvents();
    if (longWords)
        QVERIFY(view->openButton()->text().size() > QStringLiteral("Open Photo").size());

    const QRect free(0, topInset, size.width(), size.height() - topInset);
    const QRect open = view->openButton()->geometry();
    const QRect recent = view->recentButton()->geometry();
    QCOMPARE(open.height(), 46);
    QCOMPARE(recent.height(), 46);
    QVERIFY(!view->openButton()->isHidden());
    QVERIFY(!view->recentButton()->isHidden());
    QVERIFY(!open.intersects(recent));

    // From 120 x 62 below the titlebar, both whole and inside, 8 px from the edges
    const bool roomForPills = free.width() >= 120 && free.height() >= 62;
    if (roomForPills) {
        const QRect inside = free.adjusted(8, 8, -8, -8);
        QVERIFY2(inside.contains(open),
                 qPrintable(QStringLiteral("open %1,%2 %3x%4")
                                    .arg(open.x())
                                    .arg(open.y())
                                    .arg(open.width())
                                    .arg(open.height())));
        QVERIFY2(inside.contains(recent),
                 qPrintable(QStringLiteral("recent %1,%2 %3x%4")
                                    .arg(recent.x())
                                    .arg(recent.y())
                                    .arg(recent.width())
                                    .arg(recent.height())));
    } else {
        // Smaller: round, side by side and centred, cut off evenly
        QVERIFY(static_cast<BomPillButton *>(view->openButton())->isIconOnly());
        QVERIFY(qAbs(open.left() - (size.width() - recent.right() - 1)) <= 1);
        QVERIFY(qAbs((open.top() - topInset) - (size.height() - open.bottom() - 1)) <= 1);
    }

    // Whatever else shows is inside too, and nothing overlaps
    const QList<QRect> parts = partsInParent(view);
    for (int i = 0; i < parts.size(); ++i) {
        if (roomForPills)
            QVERIFY(free.contains(parts.at(i)));
        for (int j = i + 1; j < parts.size(); ++j)
            QVERIFY2(!parts.at(i).intersects(parts.at(j)), qPrintable(QString::number(i * 10 + j)));
    }

    // And it is what the agreed rule says for this size
    if (!longWords)
        QCOMPARE(stateOf(view),
                 expectedState(size.width(), size.height() - topInset, measure(view)));

    // Round pills keep their words for the tooltip and screen readers
    if (static_cast<BomPillButton *>(view->openButton())->isIconOnly()) {
        QCOMPARE(open.size(), QSize(46, 46));
        QCOMPARE(recent.size(), QSize(46, 46));
        QVERIFY(view->openButton()->accessibleName().startsWith(QStringLiteral("Open Photo")));
        QVERIFY(view->openButton()->toolTip().startsWith(QStringLiteral("Open Photo")));
        QVERIFY(view->recentButton()->accessibleName().startsWith(QStringLiteral("Recent")));
    }

    if (longWords)
        QCoreApplication::removeTranslator(&translator);
}

void EmptyViewTests::layoutThresholds_data()
{
    QTest::addColumn<int>("topInset");
    QTest::newRow("no titlebar") << 0;
    QTest::newRow("titlebar over the top") << 28;
}

void EmptyViewTests::layoutThresholds()
{
    QFETCH(int, topInset);

    QWidget host;
    auto *view = new BomEmptyView(&host);
    view->setTopInset(topInset);
    const auto at = [&](int width, int height) {
        host.resize(width, height);
        view->relayout();
        return stateOf(view);
    };
    const PartSizes sizes = measure(view);
    const int row = sizes.open + 12 + sizes.recent;
    const int column = qMax(sizes.open, sizes.recent);
    const int roomy = 3000;

    // Height, in a wide window: each part goes one pixel below the height it needs (spec §6.1:
    // icon 104, 30, two lines of 34, 36, pills 46, 18, the formats line; 16 px above and below)
    const int full = 104 + 30 + 68 + 36 + 46 + 18 + sizes.formatsHeight + 32 + topInset;
    QCOMPARE(at(roomy, full), (GuideState{ true, true, 2, 'r' }));
    QCOMPARE(at(roomy, full - 1), (GuideState{ false, true, 2, 'r' }));
    const int withIcon = 104 + 30 + 68 + 36 + 46 + 32 + topInset;
    QCOMPARE(at(roomy, withIcon), (GuideState{ false, true, 2, 'r' }));
    QCOMPARE(at(roomy, withIcon - 1), (GuideState{ false, false, 2, 'r' }));
    const int twoLines = 68 + 36 + 46 + 32 + topInset;
    QCOMPARE(at(roomy, twoLines), (GuideState{ false, false, 2, 'r' }));
    QCOMPARE(at(roomy, twoLines - 1), (GuideState{ false, false, 1, 'r' }));
    const int oneLine = 34 + 36 + 46 + 32 + topInset;
    QCOMPARE(at(roomy, oneLine), (GuideState{ false, false, 1, 'r' }));
    QCOMPARE(at(roomy, oneLine - 1), (GuideState{ false, false, 0, 'r' }));
    // The pills alone need 46 and 8 above and below; below that they stay round and centred
    QCOMPARE(at(roomy, 62 + topInset), (GuideState{ false, false, 0, 'r' }));
    QCOMPARE(at(roomy, 61 + topInset), (GuideState{ false, false, 0, 'i' }));

    // Width, in a tall window: the formats line goes one pixel below the widest part's width
    const int widest = qMax(qMax(sizes.formats, qMax(sizes.line1, sizes.line2)), qMax(104, row));
    QCOMPARE(at(widest + 32, roomy), (GuideState{ true, true, 2, 'r' }));
    QVERIFY(!at(widest + 31, roomy).formats);
    // Then the icon (in order, even though it is narrow), then the second line, then the first
    const int withoutFormats = qMax(qMax(sizes.line1, sizes.line2), qMax(104, row));
    if (withoutFormats < widest)
        QCOMPARE(at(withoutFormats + 32, roomy), (GuideState{ false, true, 2, 'r' }));
    const GuideState narrower = at(withoutFormats + 31, roomy);
    QVERIFY(!narrower.formats && !narrower.icon);
    if (sizes.line2 > qMax(sizes.line1, row)) {
        // The second line is the widest: it goes, the first stays
        QCOMPARE(narrower.lines, 1);
        QCOMPARE(at(qMax(sizes.line1, row) + 32, roomy).lines, 1);
        QCOMPARE(at(qMax(sizes.line1, row) + 31, roomy).lines, sizes.line1 > row ? 0 : 1);
    }

    // The pills: side by side down to their width and 8 px each side, then stacked, then round
    // from 120 down; under 120 they are round and centred
    const GuideState sideBySide = at(row + 16, roomy);
    QCOMPARE(sideBySide.pills, 'r');
    QCOMPARE(at(row + 15, roomy).pills, column + 16 <= row + 15 ? 's' : 'i');
    if (column + 16 < row + 16) {
        QCOMPARE(at(column + 16, roomy).pills, 's');
        QCOMPARE(at(column + 15, roomy).pills, 'i');
        // Stacked needs 2 x 46 + 12 and 8 above and below; one pixel less and they go round
        QCOMPARE(at(column + 16, 120 + topInset).pills, 's');
        QCOMPARE(at(column + 16, 119 + topInset).pills, 'i');
    }
    QCOMPARE(at(120, roomy).pills, 'i');
    QCOMPARE(at(119, roomy).pills, 'i');
    QCOMPARE(at(120, 62 + topInset).pills, 'i');

    // Every width and height in between follows the rule
    for (int width = 100; width <= widest + 40; width += 7) {
        for (int height = 50 + topInset; height <= full + 10; height += 9) {
            QCOMPARE(at(width, height), expectedState(width, height - topInset, sizes));
        }
    }
}

void EmptyViewTests::smallestWindowWithPills()
{
    // The window at its smallest, laid out as it would be, with and without the titlebar over it
    auto *window = new MainWindow;
    window->resize(1, 1);
    window->layout()->activate();
    window->centralWidget()->layout()->activate();
    auto *emptyView = window->findChild<BomEmptyView *>();
    QWidget *graphicsView = emptyView->parentWidget();
    const QSize area = graphicsView->size();
    qInfo("Smallest window %dx%d, photo area %dx%d", window->width(), window->height(),
          area.width(), area.height());

    for (int topInset : { 0, 28 }) {
        emptyView->setTopInset(topInset);
        emptyView->relayout();
        const QRect open = emptyView->openButton()->geometry();
        const QRect recent = emptyView->recentButton()->geometry();
        const QRect free(0, topInset, area.width(), area.height() - topInset);
        QVERIFY(!open.intersects(recent));
        if (free.width() >= 120 && free.height() >= 62) {
            QVERIFY(free.adjusted(8, 8, -8, -8).contains(open));
            QVERIFY(free.adjusted(8, 8, -8, -8).contains(recent));
        } else {
            // Too small for the guarantee: round and centred
            QVERIFY(static_cast<BomPillButton *>(emptyView->openButton())->isIconOnly());
            QVERIFY(qAbs(open.left() - (area.width() - recent.right() - 1)) <= 1);
        }
    }

    // A window 200 wide at its smallest height
    window->resize(200, 1);
    window->layout()->invalidate();
    window->layout()->activate();
    window->centralWidget()->layout()->invalidate();
    window->centralWidget()->layout()->activate();
    emptyView->setTopInset(0);
    emptyView->relayout();
    const QSize narrow = graphicsView->size();
    qInfo("200 wide at its smallest: photo area %dx%d", narrow.width(), narrow.height());
    if (narrow.height() >= 62) {
        const QRect inside = QRect(QPoint(), narrow).adjusted(8, 8, -8, -8);
        QVERIFY(inside.contains(emptyView->openButton()->geometry()));
        QVERIFY(inside.contains(emptyView->recentButton()->geometry()));
    }

    closeWindow(window);
}

void EmptyViewTests::smallestFullBlock()
{
    // The whole block shows from these sizes (with the offscreen platform's font DPI; run with
    // QT_FONT_DPI=72 for macOS's)
    const QSize plain = smallestFullSize(0);
    const QSize underTitlebar = smallestFullSize(28);
    qInfo("Whole block from %dx%d, or %dx%d with a 28-px titlebar over the top", plain.width(),
          plain.height(), underTitlebar.width(), underTitlebar.height());
    QCOMPARE(underTitlebar.width(), plain.width());
    QCOMPARE(underTitlebar.height(), plain.height() + 28);
    QVERIFY(plain.width() <= 760 && underTitlebar.height() <= 540);

    // That pair shows all of it; a pixel less either way doesn't
    QWidget host;
    auto *view = new BomEmptyView(&host);
    const auto at = [&](const QSize &size) {
        host.resize(size);
        view->relayout();
        return stateOf(view);
    };
    QCOMPARE(at(plain), (GuideState{ true, true, 2, 'r' }));
    QVERIFY(!at(plain - QSize(1, 0)).formats);
    QVERIFY(!at(plain - QSize(0, 1)).formats);
}

void EmptyViewTests::customBackgroundStaysReadable()
{
    auto *window = new MainWindow;
    layOut(window, QSize(1000, 700));
    auto *emptyView = window->findChild<BomEmptyView *>();
    QWidget *graphicsView = emptyView->parentWidget();
    QWidget *open = emptyView->openButton();
    QWidget *recent = emptyView->recentButton();
    const QPoint canvasPoint = graphicsView->mapTo(window, QPoint(6, graphicsView->height() - 6));
    const QPoint openPoint = open->mapTo(window, QPoint(10, open->height() / 2));
    const QPoint recentPoint = recent->mapTo(window, QPoint(10, recent->height() / 2));
    // In device pixels of a 2x drawing: the first line's row, the middle of the second line's row
    // (clear of the first line's descenders) and the formats line
    const QPoint guideOrigin = emptyView->mapTo(window, QPoint());
    const QRect sentence = emptyView->sentenceRect().translated(guideOrigin);
    const QRect firstRow(sentence.left() * 2, sentence.top() * 2, sentence.width() * 2, 68);
    const QRect secondRow(sentence.left() * 2, (sentence.top() + 34 + 11) * 2, sentence.width() * 2,
                          24);
    const QRect formatsLine(emptyView->formatsRect().translated(guideOrigin).topLeft() * 2,
                            emptyView->formatsRect().size() * 2);

    struct Case
    {
        const char *background;
        int appearance;
        const char *ink, *secondLine, *formats, *openFill, *recentFill;
    };
    // The palette follows the colour's brightness, whatever the appearance. The second line takes
    // faint, else muted, else ink, and the formats line muted, else ink: the first that stands out
    // from the colour at least 3:1.
    const Case cases[] = {
        // Saturated green, a hair below middle brightness: the dark palette's ink is 1.75:1, so
        // the light palette (ink 9.32:1); its faint and muted don't reach 3:1 either
        { "#00D700", 1, "#151515", "#151515", "#151515", "#151515", "#F4F4F3" },
        // Middle grey: the dark palette's ink reaches 3.57:1, so it stays; both quieter lines ink
        { "#7F7F7F", 1, "#F2F2F0", "#F2F2F0", "#F2F2F0", "#F2F2F0", "#232323" },
        // Dark: faint is 1.99:1, muted 3.77:1
        { "#304050", 1, "#F2F2F0", "#9A9A96", "#9A9A96", "#F2F2F0", "#232323" },
        // Near black: faint already reads
        { "#101010", 1, "#F2F2F0", "#6B6B68", "#9A9A96", "#F2F2F0", "#232323" },
        // Light: faint 1.86:1, muted 2.82:1, so both take ink
        { "#E8E0D0", 2, "#151515", "#151515", "#151515", "#151515", "#F4F4F3" },
        // Near white: muted reads
        { "#FAF8F0", 2, "#151515", "#858582", "#858582", "#151515", "#F4F4F3" },
    };
    for (const Case &c : cases) {
        setOption("appearance", c.appearance);
        setOption("bgcolor", c.background);
        const QColor background(c.background);
        const QImage image = renderTwice(window);
        // The painted canvas keeps the user's colour
        QCOMPARE(colorAt(image, canvasPoint), background);
        QCOMPARE(colorAt(image, openPoint), QColor(c.openFill));
        QCOMPARE(colorAt(image, recentPoint), QColor(c.recentFill));
        const QColor first = stemColor(image, firstRow, background);
        QCOMPARE(first, QColor(c.ink));
        QVERIFY2(contrast(first, background) >= 3.0, c.background);
        const QColor second = stemColor(image, secondRow, background);
        QCOMPARE(second, QColor(c.secondLine));
        QVERIFY2(contrast(second, background) >= 3.0, c.background);
        const QColor formats = stemColor(image, formatsLine, background);
        QCOMPARE(formats, QColor(c.formats));
        QVERIFY2(contrast(formats, background) >= 3.0, c.background);
    }

    // Without it, the theme's canvas and colours, as designed
    setOption("bgcolorenabled", false);
    setOption("appearance", 2);
    QImage image = renderTwice(window);
    const QColor canvas("#161616");
    QCOMPARE(colorAt(image, canvasPoint), canvas);
    QCOMPARE(colorAt(image, openPoint), QColor("#F2F2F0"));
    QCOMPARE(colorAt(image, recentPoint), QColor("#232323"));
    QCOMPARE(stemColor(image, secondRow, canvas), QColor("#6B6B68"));
    QCOMPARE(stemColor(image, formatsLine, canvas), QColor("#9A9A96"));
    setOption("appearance", 1);
    image = renderTwice(window);
    QCOMPARE(stemColor(image, secondRow, QColor("#FFFFFF")), QColor("#A6A6A3"));

    closeWindow(window);
}

void EmptyViewTests::pillsKeepTheirMargins_data()
{
    QTest::addColumn<int>("topInset");
    QTest::newRow("no titlebar") << 0;
    QTest::newRow("titlebar over the top") << 28;
}

void EmptyViewTests::pillsKeepTheirMargins()
{
    QFETCH(int, topInset);

    // At the width (or height) where a layout just fits, and a pixel more, both pills keep 8 px on
    // every side, for even and odd pill widths
    PaddedTranslator translator;
    QCoreApplication::installTranslator(&translator);
    bool sawOddRow = false;
    bool sawOddColumn = false;
    for (int dots = 0; dots < 4; ++dots) {
        translator.dots = dots;
        QWidget host;
        auto *view = new BomEmptyView(&host);
        view->setTopInset(topInset);
        const PartSizes sizes = measure(view);
        QCOMPARE(view->openButton()->text().size(), 10 + dots);
        const int row = sizes.open + 12 + sizes.recent;
        const int column = qMax(sizes.open, sizes.recent);
        sawOddRow = sawOddRow || row % 2 == 1;
        sawOddColumn = sawOddColumn || column % 2 == 1;

        // What is wrong with the pills at this size, or nothing
        const auto problemAt = [&](int width, int height, char pills) {
            host.resize(width, height);
            view->relayout();
            const QRect open = view->openButton()->geometry();
            const QRect recent = view->recentButton()->geometry();
            const QRect both = open.united(recent);
            const int left = both.left();
            const int right = width - (both.right() + 1);
            const int top = both.top() - topInset;
            const int bottom = height - (both.bottom() + 1);
            const bool good = stateOf(view).pills == pills && left >= 8 && right >= 8 && top >= 8
                    && bottom >= 8 && qAbs(left - right) <= 1;
            return good ? QString()
                        : QStringLiteral("%1x%2 want %3 got %4: left %5 right %6 top %7 bottom %8")
                                  .arg(width)
                                  .arg(height)
                                  .arg(QLatin1Char(pills))
                                  .arg(QLatin1Char(stateOf(view).pills))
                                  .arg(left)
                                  .arg(right)
                                  .arg(top)
                                  .arg(bottom);
        };

        // Each layout at its own threshold and a pixel past it: a. side by side with words, in a
        // tall and a low window; b. stacked, where the row doesn't fit; c. round, from 120 x 62
        for (int extra : { 16, 17 }) {
            for (int height : { 2000, 62 + topInset, 63 + topInset }) {
                const QString problem = problemAt(row + extra, height, 'r');
                QVERIFY2(problem.isEmpty(), qPrintable(problem));
            }
            if (column + 17 < row + 16) {
                for (int height : { 2000, 120 + topInset, 121 + topInset }) {
                    const QString problem = problemAt(column + extra, height, 's');
                    QVERIFY2(problem.isEmpty(), qPrintable(problem));
                }
            }
        }
        for (int width : { 120, 121 }) {
            for (int height : { 62 + topInset, 63 + topInset }) {
                const QString problem = problemAt(width, height, 'i');
                QVERIFY2(problem.isEmpty(), qPrintable(problem));
            }
        }
    }
    QCoreApplication::removeTranslator(&translator);
    QVERIFY(sawOddRow);
    QVERIFY(sawOddColumn);
}

void EmptyViewTests::recentMenuWithoutRecents()
{
    setRecents({});

    QWidget host;
    auto *view = new BomEmptyView(&host);
    view->fillRecentMenu();
    const auto actions = view->recentMenu()->actions();
    QCOMPARE(actions.size(), 1);
    QCOMPARE(actions.first()->text(), QStringLiteral("No recent photos"));
    QVERIFY(!actions.first()->isEnabled());
}

void EmptyViewTests::recentMenuListsEight()
{
    QStringList paths;
    for (int i = 0; i < 10; ++i)
        paths << makePhoto(QStringLiteral("recent%1.png").arg(i), Qt::green);
    // A file name with an ampersand shows as it is
    paths[1] = makePhoto(QStringLiteral("this & that.png"), Qt::green);
    setRecents(paths);
    QCOMPARE(qvApp->getActionManager().getRecentsList().size(), 10);

    QWidget host;
    auto *view = new BomEmptyView(&host);
    view->fillRecentMenu();
    const auto actions = view->recentMenu()->actions();
    QCOMPARE(actions.size(), 8);
    for (int i = 0; i < actions.size(); ++i) {
        QVERIFY(actions.at(i)->isEnabled());
        QCOMPARE(actions.at(i)->data().toString(), paths.at(i));
    }
    QCOMPARE(actions.at(0)->text(), QStringLiteral("recent0.png"));
    QCOMPARE(actions.at(1)->text(), QStringLiteral("this && that.png"));

    // Picking one asks for that file
    QSignalSpy spy(view, &BomEmptyView::recentRequested);
    actions.at(2)->trigger();
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.first().first().toString(), paths.at(2));

    // Filling it again doesn't add to it
    view->fillRecentMenu();
    QCOMPARE(view->recentMenu()->actions().size(), 8);

    // In a window, a recent photo opens there
    auto *window = new MainWindow;
    auto *emptyView = window->findChild<BomEmptyView *>();
    emptyView->fillRecentMenu();
    emptyView->recentMenu()->actions().at(3)->trigger();
    QVERIFY(emptyView->isHidden());
    QTRY_VERIFY(window->getIsPixmapLoaded());
    QCOMPARE(window->getCurrentFileDetails().fileInfo.absoluteFilePath(),
             QFileInfo(paths.at(3)).absoluteFilePath());
    closeWindow(window);
}

void EmptyViewTests::recentsSkipVanishedFiles()
{
    // Two gone files next to each other, and repeats of one entry
    const QString first = makePhoto(QStringLiteral("kept1.png"), Qt::blue);
    const QString gone1 = makePhoto(QStringLiteral("gone1.png"), Qt::blue);
    const QString gone2 = makePhoto(QStringLiteral("gone2.png"), Qt::blue);
    const QString last = makePhoto(QStringLiteral("kept2.png"), Qt::blue);
    setRecents({ first, gone1, gone2, first, first, last });
    QVERIFY(QFile::remove(gone1));
    QVERIFY(QFile::remove(gone2));

    auto &actionManager = qvApp->getActionManager();
    actionManager.loadRecentsList();
    QStringList listed;
    for (const auto &recent : actionManager.getRecentsList())
        listed << recent.filePath;
    QCOMPARE(listed, QStringList({ first, last }));

    // The menu lists only what is still there, even while a save is pending
    const QString opened = makePhoto(QStringLiteral("opened.png"), Qt::blue);
    auto *window = new MainWindow;
    window->openFile(opened);
    QTRY_VERIFY(window->getIsPixmapLoaded());
    QVERIFY(QFile::remove(last));
    auto *emptyView = window->findChild<BomEmptyView *>();
    emptyView->fillRecentMenu();
    for (const QAction *action : emptyView->recentMenu()->actions())
        QVERIFY(action->data().toString() != last);
    closeWindow(window);

    // All gone: the disabled placeholder
    QVERIFY(QFile::remove(first));
    QVERIFY(QFile::remove(opened));
    QWidget host;
    auto *view = new BomEmptyView(&host);
    view->fillRecentMenu();
    QCOMPARE(view->recentMenu()->actions().size(), 1);
    QVERIFY(!view->recentMenu()->actions().first()->isEnabled());
}

void EmptyViewTests::openPillOpensDialog()
{
    // Keep the dialog in a temporary folder
    {
        QSettings settings;
        settings.setValue("recents/lastFileDialogDir", dataDir.path());
    }

    auto *window = new MainWindow;
    auto *emptyView = window->findChild<BomEmptyView *>();
    QSignalSpy spy(emptyView, &BomEmptyView::openRequested);

    // The tooltip names the pill and the Open shortcut
    QAbstractButton *open = emptyView->openButton();
    QVERIFY(open->toolTip().startsWith(QStringLiteral("Open Photo")));
    const QKeySequence shortcut = qvApp->getActionManager().getAction("open")->shortcut();
    if (!shortcut.isEmpty())
        QVERIFY(open->toolTip().contains(shortcut.toString(QKeySequence::NativeText)));

    open->click();
    QCOMPARE(spy.count(), 1);
    auto *dialog = window->findChild<QFileDialog *>();
    QVERIFY(dialog);
    QVERIFY(dialog->isVisible());
    QCOMPARE(QFileInfo(dialog->directory().absolutePath()).canonicalFilePath(),
             QFileInfo(dataDir.path()).canonicalFilePath());
    dialog->reject();
    delete dialog;

    closeWindow(window);
}

void EmptyViewTests::pillsWorkFromKeyboard()
{
    QWidget host;
    host.resize(800, 600);
    auto *view = new BomEmptyView(&host);
    host.show();
    host.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&host));

    auto *open = static_cast<BomPillButton *>(view->openButton());
    auto *recent = static_cast<BomPillButton *>(view->recentButton());
    for (BomPillButton *pill : { open, recent }) {
        QVERIFY(pill->focusPolicy() & Qt::TabFocus);
        QVERIFY(!pill->toolTip().isEmpty());
        QVERIFY(!pill->accessibleName().isEmpty());
    }
    QCOMPARE(open->accessibleName(), QStringLiteral("Open Photo"));
    QCOMPARE(recent->accessibleName(), QStringLiteral("Recent"));
    QVERIFY(!view->accessibleName().isEmpty());

    // Tab moves between the pills and shows the focus ring; a click doesn't
    open->setFocus(Qt::MouseFocusReason);
    QVERIFY(open->hasFocus());
    QVERIFY(!open->showsFocusRing());
    QTest::keyClick(open, Qt::Key_Tab);
    QVERIFY(recent->hasFocus());
    QVERIFY(recent->showsFocusRing());
    QTest::keyClick(recent, Qt::Key_Backtab, Qt::ShiftModifier);
    QVERIFY(open->hasFocus());
    QVERIFY(open->showsFocusRing());
    QVERIFY(!recent->showsFocusRing());

    // Space, Return, Enter and a click each press it
    QSignalSpy spy(view, &BomEmptyView::openRequested);
    open->setFocus(Qt::TabFocusReason);
    QTest::keyClick(open, Qt::Key_Space);
    QCOMPARE(spy.count(), 1);
    QTest::keyClick(open, Qt::Key_Return);
    QCOMPARE(spy.count(), 2);
    QTest::keyClick(open, Qt::Key_Enter, Qt::KeypadModifier);
    QCOMPARE(spy.count(), 3);
    QTest::mouseClick(open, Qt::LeftButton);
    QCOMPARE(spy.count(), 4);

    // The Recent pill opens its menu from the keyboard too
    QTest::keyClick(recent, Qt::Key_Return);
    QTRY_VERIFY(view->recentMenu()->isVisible());
    view->recentMenu()->close();
}

// A window laid out like MainWindow, shown: the guide over a graphics view that fills it. The
// viewport's events are recorded (and left clicks and drops stopped there, see ViewportEvents)
// before the guide takes the pills' share of them.
struct CanvasWindow
{
    QWidget host;
    QVGraphicsView *graphicsView;
    BomEmptyView *view;
    ViewportEvents events;

    explicit CanvasWindow(const QSize &size)
    {
        auto *layout = new QVBoxLayout(&host);
        layout->setContentsMargins(0, 0, 0, 0);
        graphicsView = new QVGraphicsView(&host);
        layout->addWidget(graphicsView);
        view = new BomEmptyView(graphicsView);
        graphicsView->viewport()->installEventFilter(&events);
        view->setCanvas(graphicsView->viewport());
        host.resize(size);
        host.show();
    }

    QWindow *window() const { return host.windowHandle(); }
};

void EmptyViewTests::guideLetsClicksThrough()
{
    CanvasWindow canvas(QSize(800, 600));
    QVERIFY(QTest::qWaitForWindowExposed(&canvas.host));
    QWidget &host = canvas.host;
    QVGraphicsView *graphicsView = canvas.graphicsView;
    BomEmptyView *view = canvas.view;
    ViewportEvents &events = canvas.events;
    QWindow *window = canvas.window();

    // Blank parts of the guide: between the icon and the sentence, on the words, on the formats
    // line, between the pills and in the shadow margin
    const QRect icon = view->iconRect();
    const QRect open = view->openButton()->geometry();
    const QRect recent = view->recentButton()->geometry();
    const QList<QPoint> blankPoints = {
        view->mapTo(&host, QPoint(icon.center().x(), icon.bottom() + 15)),
        view->mapTo(&host, view->sentenceRect().center()),
        view->mapTo(&host, view->formatsRect().center()),
        graphicsView->mapTo(&host, QPoint(open.right() + 6, open.center().y())),
        view->mapTo(&host, QPoint(4, 4)),
    };
    for (const QPoint &point : blankPoints) {
        QVERIFY(view->rect().contains(view->mapFrom(&host, point)));
        // What Qt picks as the receiver: the canvas, as if the guide weren't there
        QCOMPARE(host.childAt(point), graphicsView->viewport());

        // The window-move gesture starts there: a Command/Ctrl press reaches the graphics view
        events.types.clear();
        QTest::mousePress(window, Qt::LeftButton, Qt::ControlModifier, point);
        QCOMPARE(events.count(QEvent::MouseButtonPress), 1);
        QVERIFY(events.pressModifiers.testFlag(Qt::ControlModifier));
        QTest::mouseRelease(window, Qt::LeftButton, Qt::ControlModifier, point);
        QCOMPARE(events.count(QEvent::MouseButtonRelease), 1);

        // So do double clicks and the context menu
        QTest::mouseDClick(window, Qt::LeftButton, Qt::NoModifier, point);
        QVERIFY(events.count(QEvent::MouseButtonDblClick) >= 1);
        QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, point);
        QCOMPARE(events.count(QEvent::ContextMenu), 1);
    }

    // The pills take their own clicks: Qt hands them to the canvas, and the guide passes those on
    // the pills' shapes to the pill
    QSignalSpy openSpy(view, &BomEmptyView::openRequested);
    const QPoint openPoint = graphicsView->mapTo(&host, open.center());
    QCOMPARE(host.childAt(openPoint), graphicsView->viewport());
    events.types.clear();
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, openPoint);
    QCOMPARE(openSpy.count(), 1);
    QCOMPARE(events.count(QEvent::MouseButtonPress), 0);
    QCOMPARE(events.count(QEvent::MouseButtonRelease), 0);
}

void EmptyViewTests::pillCornersBelongToTheCanvas_data()
{
    QTest::addColumn<QSize>("size");
    QTest::addColumn<bool>("round");
    QTest::newRow("round") << QSize(200, 88) << true;
    QTest::newRow("with words") << QSize(800, 600) << false;
}

void EmptyViewTests::pillCornersBelongToTheCanvas()
{
    QFETCH(QSize, size);
    QFETCH(bool, round);

    CanvasWindow canvas(size);
    QVERIFY(QTest::qWaitForWindowExposed(&canvas.host));
    QWindow *window = canvas.window();
    ViewportEvents &events = canvas.events;
    QSignalSpy opened(canvas.view, &BomEmptyView::openRequested);

    auto *open = static_cast<BomPillButton *>(canvas.view->openButton());
    QCOMPARE(open->isIconOnly(), round);
    const QPoint corner = open->mapTo(&canvas.host, QPoint(1, 1));
    const QPoint centre = open->mapTo(&canvas.host, open->rect().center());
    QVERIFY(!open->shapeContains(QPointF(1, 1)));
    QVERIFY(open->shapeContains(open->rect().center()));

    // A click in a corner is the canvas's, with its keys: the window-move gesture starts there
    events.types.clear();
    QTest::mousePress(window, Qt::LeftButton, Qt::ControlModifier, corner);
    QCOMPARE(events.count(QEvent::MouseButtonPress), 1);
    QVERIFY(events.pressModifiers.testFlag(Qt::ControlModifier));
    QVERIFY(!open->isDown());
    QTest::mouseRelease(window, Qt::LeftButton, Qt::ControlModifier, corner);
    QCOMPARE(events.count(QEvent::MouseButtonRelease), 1);
    QCOMPARE(opened.count(), 0);

    // A click in the middle is the pill's
    events.types.clear();
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centre);
    QCOMPARE(events.count(QEvent::MouseButtonPress), 0);
    QCOMPARE(opened.count(), 1);

    // Pressed in the middle and let go in a corner, it doesn't count, like a press dragged off
    events.types.clear();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, centre);
    QVERIFY(open->isDown());
    QTest::mouseMove(window, corner);
    QVERIFY(!open->isDown());
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, corner);
    QCOMPARE(opened.count(), 1);
    QCOMPARE(events.count(QEvent::MouseButtonPress), 0);
    QCOMPARE(events.count(QEvent::MouseButtonRelease), 0);

    // The mouse is over the pill only on its shape, and its tooltip shows only there
    QTest::mouseMove(window, centre);
    QTRY_VERIFY(open->isHovered());
    QTest::mouseMove(window, corner);
    QTRY_VERIFY(!open->isHovered());
    // The pointer back on the pill, where its tooltip shows (Qt sends the canvas a ToolTip event)
    QTest::mouseMove(window, centre);
    QTRY_VERIFY(open->isHovered());
    QHelpEvent tipOnPill(QEvent::ToolTip,
                         canvas.graphicsView->viewport()->mapFrom(&canvas.host, centre),
                         canvas.host.mapToGlobal(centre));
    QCoreApplication::sendEvent(canvas.graphicsView->viewport(), &tipOnPill);
    QCOMPARE(QToolTip::text(), open->toolTip());
    QVERIFY(QToolTip::isVisible());
    // Off the shape, over the canvas, the guide asks Qt to hide it, which takes Qt 300 ms. Left to
    // itself the tooltip would stay about 1 s (offscreen on macOS) or 10 s (xcb), so the short
    // wait checks that the guide asked. The pointer has to really move: Qt drops a move to where
    // it already is, which is how this once passed on macOS only by that expiry and failed on
    // Linux.
    QTest::mouseMove(window, corner);
    QTRY_VERIFY_WITH_TIMEOUT(!QToolTip::isVisible(), 700);

    // Drops: in a corner the canvas takes it, in the middle the pill, each checked as it lands
    int pillDrops = 0;
    connect(canvas.view, &BomEmptyView::mimeDataDropped, this,
            [&](const QMimeData *) { ++pillDrops; });
    QMimeData mimeData;
    mimeData.setUrls({ QUrl::fromLocalFile(makePhoto("corner.png", Qt::cyan)) });
    const auto dropAt = [&](const QPoint &point) {
        QDragEnterEvent enter(DragPoint(point), Qt::CopyAction, &mimeData, Qt::LeftButton,
                              Qt::NoModifier);
        QCoreApplication::sendEvent(window, &enter);
        QDropEvent drop(QPointF(point), Qt::CopyAction, &mimeData, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &drop);
        return enter.isAccepted() && drop.isAccepted();
    };
    events.types.clear();
    QVERIFY(dropAt(corner));
    QCOMPARE(events.count(QEvent::Drop), 1);
    QCOMPARE(pillDrops, 0);
    QVERIFY(dropAt(centre));
    QCOMPARE(events.count(QEvent::Drop), 1);
    QCOMPARE(pillDrops, 1);
}

void EmptyViewTests::pillEdgesStayWhole_data()
{
    QTest::addColumn<qreal>("ratio");
    QTest::addColumn<bool>("round");
    for (qreal ratio : { 1.0, 1.5, 2.0 }) {
        QTest::addRow("round at %.1fx", ratio) << ratio << true;
        QTest::addRow("with words at %.1fx", ratio) << ratio << false;
    }
}

void EmptyViewTests::pillEdgesStayWhole()
{
    QFETCH(qreal, ratio);
    QFETCH(bool, round);

    // Nothing clips the pills: no mask, so the antialiased edge (and the focus ring inside it) is
    // painted whole at any scale
    CanvasWindow canvas(round ? QSize(200, 88) : QSize(800, 600));
    auto *open = static_cast<BomPillButton *>(canvas.view->openButton());
    QCOMPARE(open->isIconOnly(), round);
    QVERIFY(open->mask().isEmpty());
    QVERIFY(canvas.view->recentButton()->mask().isEmpty());

    // Painted at this ratio, its alpha is exactly that of the same rounded shape painted alone
    const QSize pixels(qCeil(open->width() * ratio), qCeil(open->height() * ratio));
    QImage painted(pixels, QImage::Format_ARGB32_Premultiplied);
    painted.setDevicePixelRatio(ratio);
    painted.fill(Qt::transparent);
    open->render(&painted, QPoint(), QRegion(), QWidget::RenderFlags());
    QImage reference(pixels, QImage::Format_ARGB32_Premultiplied);
    reference.setDevicePixelRatio(ratio);
    reference.fill(Qt::transparent);
    {
        QPainter painter(&reference);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(Qt::black);
        const qreal radius = open->height() / 2.0;
        painter.drawRoundedRect(QRectF(open->rect()), radius, radius);
    }
    int edgePixels = 0;
    for (int y = 0; y < pixels.height(); ++y) {
        for (int x = 0; x < pixels.width(); ++x) {
            const int expected = qAlpha(reference.pixel(x, y));
            QCOMPARE(qAlpha(painted.pixel(x, y)), expected);
            if (expected > 0 && expected < 255)
                ++edgePixels;
        }
    }
    QVERIFY(edgePixels > 20);
}

void EmptyViewTests::hidingDuringPressLeavesPillUp()
{
    CanvasWindow canvas(QSize(800, 600));
    QVERIFY(QTest::qWaitForWindowExposed(&canvas.host));
    QWindow *window = canvas.window();
    auto *open = static_cast<BomPillButton *>(canvas.view->openButton());
    QSignalSpy opened(canvas.view, &BomEmptyView::openRequested);
    const QPoint centre = open->mapTo(&canvas.host, open->rect().center());

    // Pressed, then the guide goes (a photo arrived) before the button comes up
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, centre);
    QVERIFY(open->isDown());
    canvas.view->setVisible(false);
    QVERIFY(!open->isDown());
    QVERIFY(!open->isHovered());
    canvas.events.types.clear();
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, centre);
    QCOMPARE(opened.count(), 0);
    QCOMPARE(canvas.events.count(QEvent::MouseButtonRelease), 1);

    // Back again: up, and it clicks as usual
    canvas.view->setVisible(true);
    QVERIFY(!open->isDown());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centre);
    QCOMPARE(opened.count(), 1);

    // A release that never arrives: the next move with no button down ends the press
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, centre);
    QVERIFY(open->isDown());
    QMouseEvent move(QEvent::MouseMove, QPointF(centre), QPointF(centre),
                     QPointF(canvas.host.mapToGlobal(centre)), Qt::NoButton, Qt::NoButton,
                     Qt::NoModifier);
    QCoreApplication::sendEvent(window, &move);
    QVERIFY(!open->isDown());
    QCOMPARE(opened.count(), 1);
    // Tidy up the test's own button state
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, centre);
    QCOMPARE(opened.count(), 1);

    // Only the pill hidden mid-press (a relayout), then shown again before the release: no click
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, centre);
    QVERIFY(open->isDown());
    open->hide();
    QVERIFY(!open->isDown());
    QVERIFY(!open->isHovered());
    open->show();
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, centre);
    QCOMPARE(opened.count(), 1);
    QVERIFY(!open->isDown());
}

void EmptyViewTests::otherButtonsReachTheCanvas()
{
    CanvasWindow canvas(QSize(800, 600));
    QVERIFY(QTest::qWaitForWindowExposed(&canvas.host));
    QWindow *window = canvas.window();
    ViewportEvents &events = canvas.events;
    auto *open = static_cast<BomPillButton *>(canvas.view->openButton());
    QSignalSpy opened(canvas.view, &BomEmptyView::openRequested);
    const QPoint centre = open->mapTo(&canvas.host, open->rect().center());
    const QPoint blank(20, 580);

    // A left click on the pill, then a right click on the canvas: the canvas gets the right one
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centre);
    QCOMPARE(opened.count(), 1);
    events.types.clear();
    QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, blank);
    QCOMPARE(events.count(QEvent::MouseButtonPress), 1);
    QCOMPARE(events.count(QEvent::MouseButtonRelease), 1);

    // A right press and release while the left button holds the pill: the canvas's, and the
    // left release still clicks the pill
    events.types.clear();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, centre);
    QVERIFY(open->isDown());
    QTest::mousePress(window, Qt::RightButton, Qt::NoModifier, centre);
    QCOMPARE(events.count(QEvent::MouseButtonPress), 1);
    QTest::mouseRelease(window, Qt::RightButton, Qt::NoModifier, centre);
    QCOMPARE(events.count(QEvent::MouseButtonRelease), 1);
    QVERIFY(open->isDown());
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, centre);
    QCOMPARE(opened.count(), 2);
    QCOMPARE(events.count(QEvent::MouseButtonRelease), 1);

    // Left released first, then the right: the right release is the canvas's
    events.types.clear();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, centre);
    QTest::mousePress(window, Qt::RightButton, Qt::NoModifier, centre);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, centre);
    QCOMPARE(opened.count(), 3);
    QVERIFY(!open->isDown());
    QTest::mouseRelease(window, Qt::RightButton, Qt::NoModifier, centre);
    QCOMPARE(events.count(QEvent::MouseButtonPress), 1);
    QCOMPARE(events.count(QEvent::MouseButtonRelease), 1);
    QCOMPARE(opened.count(), 3);
}

void EmptyViewTests::canvasTrackingIsLeftAlone()
{
    // The guide follows the mouse from the window, so it never changes whether the graphics
    // view's viewport tracks the mouse: what the view (or anything else) sets stays
    CanvasWindow canvas(QSize(800, 600));
    QVERIFY(QTest::qWaitForWindowExposed(&canvas.host));
    QWidget *viewport = canvas.graphicsView->viewport();
    const bool atStart = viewport->hasMouseTracking();
    canvas.view->setVisible(false);
    QCOMPARE(viewport->hasMouseTracking(), atStart);
    canvas.view->setVisible(true);
    QCOMPARE(viewport->hasMouseTracking(), atStart);

    // Turned on by someone else while the guide shows: still on when it hides
    viewport->setMouseTracking(true);
    canvas.view->setVisible(false);
    QVERIFY(viewport->hasMouseTracking());
    // Turned off while it is hidden: still off when it shows, and the pills still light up
    viewport->setMouseTracking(false);
    canvas.view->setVisible(true);
    QVERIFY(!viewport->hasMouseTracking());
    auto *open = static_cast<BomPillButton *>(canvas.view->openButton());
    // (From somewhere else first: Qt drops a move to where the pointer already is)
    QTest::mouseMove(canvas.window(), QPoint(20, 580));
    QTest::mouseMove(canvas.window(), open->mapTo(&canvas.host, open->rect().center()));
    QTRY_VERIFY(open->isHovered());
    QTest::mouseMove(canvas.window(), QPoint(20, 580));
    QTRY_VERIFY(!open->isHovered());
    QVERIFY(!viewport->hasMouseTracking());
}

namespace {
int dragWarnings = 0;
QtMessageHandler previousHandler = nullptr;

void countDragWarnings(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    if (message.contains(QStringLiteral("drag leave received before drag enter")))
        ++dragWarnings;
    if (previousHandler)
        previousHandler(type, context, message);
}
} // namespace

void EmptyViewTests::canvasDragsStayBalanced()
{
    CanvasWindow canvas(QSize(800, 600));
    QVERIFY(QTest::qWaitForWindowExposed(&canvas.host));
    ViewportEvents &events = canvas.events;
    QWidget &host = canvas.host;
    int pillDrops = 0;
    connect(canvas.view, &BomEmptyView::mimeDataDropped, this,
            [&](const QMimeData *) { ++pillDrops; });

    QMimeData mimeData;
    mimeData.setUrls({ QUrl::fromLocalFile(makePhoto("balanced.png", Qt::magenta)) });
    const auto send = [&](QEvent::Type type, const QPoint &point) {
        if (type == QEvent::DragLeave) {
            QDragLeaveEvent leave;
            QCoreApplication::sendEvent(canvas.window(), &leave);
            return true;
        }
        if (type == QEvent::Drop) {
            QDropEvent drop(QPointF(point), Qt::CopyAction, &mimeData, Qt::LeftButton,
                            Qt::NoModifier);
            QCoreApplication::sendEvent(canvas.window(), &drop);
            return drop.isAccepted();
        }
        if (type == QEvent::DragEnter) {
            QDragEnterEvent enter(DragPoint(point), Qt::CopyAction, &mimeData, Qt::LeftButton,
                                  Qt::NoModifier);
            QCoreApplication::sendEvent(canvas.window(), &enter);
            return enter.isAccepted();
        }
        QDragMoveEvent move(DragPoint(point), Qt::CopyAction, &mimeData, Qt::LeftButton,
                            Qt::NoModifier);
        QCoreApplication::sendEvent(canvas.window(), &move);
        return move.isAccepted();
    };
    // The canvas only ever sees a drag that comes in, moves, and goes or drops, in that order
    const auto balanced = [&]() {
        bool open = false;
        const QList<QEvent::Type> recorded = events.types;
        for (QEvent::Type type : recorded) {
            if (type == QEvent::DragEnter) {
                if (open)
                    return false;
                open = true;
            } else if (type == QEvent::DragMove) {
                if (!open)
                    return false;
            } else if (type == QEvent::DragLeave || type == QEvent::Drop) {
                if (!open)
                    return false;
                open = false;
            }
        }
        return !open;
    };
    const QPoint blank(20, 580);
    const QPoint pill =
            canvas.view->openButton()->mapTo(&host, canvas.view->openButton()->rect().center());

    dragWarnings = 0;
    previousHandler = qInstallMessageHandler(countDragWarnings);

    // Only on a pill, then away out of the window: the canvas hears nothing
    events.types.clear();
    QVERIFY(send(QEvent::DragEnter, pill));
    QVERIFY(send(QEvent::DragMove, pill));
    QVERIFY(send(QEvent::DragLeave, pill));
    QVERIFY(events.types.isEmpty());

    // From a pill onto the canvas, dropped there: the canvas gets an enter before the move
    QVERIFY(send(QEvent::DragEnter, pill));
    QVERIFY(send(QEvent::DragMove, blank));
    QVERIFY(send(QEvent::Drop, blank));
    QVERIFY(balanced());
    QCOMPARE(events.count(QEvent::Drop), 1);
    QCOMPARE(pillDrops, 0);

    // From the canvas onto a pill, dropped there: the pill takes it, the canvas gets a leave
    events.types.clear();
    QVERIFY(send(QEvent::DragEnter, blank));
    QVERIFY(send(QEvent::DragMove, pill));
    QVERIFY(send(QEvent::Drop, pill));
    QCOMPARE(pillDrops, 1);
    QCOMPARE(events.count(QEvent::Drop), 0);
    QCOMPARE(events.count(QEvent::DragLeave), 1);
    QVERIFY(balanced());

    // Across and back, then out of the window
    events.types.clear();
    QVERIFY(send(QEvent::DragEnter, blank));
    QVERIFY(send(QEvent::DragMove, pill));
    QVERIFY(send(QEvent::DragMove, blank));
    QVERIFY(send(QEvent::DragLeave, blank));
    QVERIFY(balanced());

    qInstallMessageHandler(previousHandler);
    QCOMPARE(dragWarnings, 0);
}

void EmptyViewTests::dropsReachTheirTargets()
{
    CanvasWindow canvas(QSize(800, 600));
    QVERIFY(QTest::qWaitForWindowExposed(&canvas.host));
    QWidget &host = canvas.host;
    BomEmptyView *view = canvas.view;
    ViewportEvents &events = canvas.events;
    int pillDrops = 0;
    const QMimeData *droppedData = nullptr;
    connect(view, &BomEmptyView::mimeDataDropped, this, [&](const QMimeData *data) {
        ++pillDrops;
        droppedData = data;
    });

    QMimeData mimeData;
    mimeData.setUrls({ QUrl::fromLocalFile(makePhoto("carried.png", Qt::yellow)) });
    // The window gets the drag as the platform hands it over, and picks the widget under it
    const auto send = [&](QEvent::Type type, const QPoint &point) {
        if (type == QEvent::Drop) {
            QDropEvent drop(QPointF(point), Qt::CopyAction, &mimeData, Qt::LeftButton,
                            Qt::NoModifier);
            QCoreApplication::sendEvent(canvas.window(), &drop);
            return drop.isAccepted();
        }
        if (type == QEvent::DragEnter) {
            QDragEnterEvent enter(DragPoint(point), Qt::CopyAction, &mimeData, Qt::LeftButton,
                                  Qt::NoModifier);
            QCoreApplication::sendEvent(canvas.window(), &enter);
            return enter.isAccepted();
        }
        QDragMoveEvent move(DragPoint(point), Qt::CopyAction, &mimeData, Qt::LeftButton,
                            Qt::NoModifier);
        QCoreApplication::sendEvent(canvas.window(), &move);
        return move.isAccepted();
    };
    const QPoint canvasPoint(20, 580);
    const QPoint openPill = view->openButton()->mapTo(&host, view->openButton()->rect().center());
    const QPoint recentPill =
            view->recentButton()->mapTo(&host, view->recentButton()->rect().center());
    const QPoint words = view->mapTo(&host, view->sentenceRect().center());

    // From the canvas onto a pill, dropped there: the guide passes it on, the canvas gets nothing
    QVERIFY(send(QEvent::DragEnter, canvasPoint));
    QCOMPARE(events.count(QEvent::DragEnter), 1);
    QVERIFY(send(QEvent::DragMove, openPill));
    QVERIFY(send(QEvent::Drop, openPill));
    QCOMPARE(pillDrops, 1);
    QCOMPARE(droppedData, &mimeData);
    QCOMPARE(events.count(QEvent::Drop), 0);

    // From a pill onto the guide's words, dropped there: the canvas takes it, the guide doesn't
    QVERIFY(send(QEvent::DragEnter, recentPill));
    QVERIFY(send(QEvent::DragMove, words));
    QVERIFY(send(QEvent::Drop, words));
    QCOMPARE(events.count(QEvent::Drop), 1);
    QCOMPARE(pillDrops, 1);

    // Straight onto the other pill: the guide again
    QVERIFY(send(QEvent::DragEnter, recentPill));
    QVERIFY(send(QEvent::Drop, recentPill));
    QCOMPARE(pillDrops, 2);
    QCOMPARE(events.count(QEvent::Drop), 1);
}

void EmptyViewTests::dropOnPillLoadsInWindow()
{
    auto *window = new MainWindow;
    layOut(window, QSize(1000, 700));
    auto *emptyView = window->findChild<BomEmptyView *>();
    QWidget *viewport = window->findChild<QVGraphicsView *>()->viewport();
    QWidget *pill = emptyView->openButton();
    // Qt hands what is over a pill to the canvas, which the guide watches
    QVERIFY(pill->testAttribute(Qt::WA_TransparentForMouseEvents));
    const QPointF onPill = viewport->mapFromGlobal(pill->mapToGlobal(pill->rect().center()));

    const QString photo = makePhoto("dropped.png", Qt::blue);
    QMimeData mimeData;
    mimeData.setUrls({ QUrl::fromLocalFile(photo) });
    QDragEnterEvent enter(DragPoint(onPill.toPoint()), Qt::CopyAction, &mimeData, Qt::LeftButton,
                          Qt::NoModifier);
    QCoreApplication::sendEvent(viewport, &enter);
    QVERIFY(enter.isAccepted());
    QDropEvent drop(onPill, Qt::CopyAction, &mimeData, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(viewport, &drop);
    QVERIFY(drop.isAccepted());

    QVERIFY(emptyView->isHidden());
    QTRY_VERIFY(window->getIsPixmapLoaded());
    QCOMPARE(window->getCurrentFileDetails().fileInfo.absoluteFilePath(),
             QFileInfo(photo).absoluteFilePath());

    closeWindow(window);
}

void EmptyViewTests::themeSwitchRepaints()
{
    setOption("appearance", 1);

    auto *window = new MainWindow;
    layOut(window, QSize(1000, 700));
    auto *emptyView = window->findChild<BomEmptyView *>();
    QWidget *graphicsView = emptyView->parentWidget();
    QWidget *open = emptyView->openButton();

    // Canvas: a corner of the photo area. Ink: the black pill left of its glyph.
    const QPoint canvasPoint = graphicsView->mapTo(window, QPoint(6, graphicsView->height() - 6));
    const QPoint pillPoint = open->mapTo(window, QPoint(10, open->height() / 2));

    QImage image = window->grab().toImage();
    QCOMPARE(colorAt(image, canvasPoint), QColor("#FFFFFF"));
    QCOMPARE(colorAt(image, pillPoint), QColor("#151515"));

    // The guide and its pills repaint on their own when the appearance changes
    QWidget host;
    host.resize(600, 500);
    auto *shownView = new BomEmptyView(&host);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    QCoreApplication::processEvents();
    struct PaintCounter : QObject
    {
        int paints = 0;
        bool eventFilter(QObject *, QEvent *event) override
        {
            if (event->type() == QEvent::Paint)
                ++paints;
            return false;
        }
    } viewPaints, pillPaints;
    shownView->installEventFilter(&viewPaints);
    shownView->openButton()->installEventFilter(&pillPaints);

    setOption("appearance", 2);
    QTRY_VERIFY(viewPaints.paints > 0);
    QTRY_VERIFY(pillPaints.paints > 0);

    image = window->grab().toImage();
    QCOMPARE(colorAt(image, canvasPoint), QColor("#161616"));
    QCOMPARE(colorAt(image, pillPoint), QColor("#F2F2F0"));

    closeWindow(window);
}

void EmptyViewTests::formatsLine()
{
    // The owner-approved copy, the same in every language
    QCOMPARE(BomEmptyView::formatsText(),
             QStringLiteral("JPEG \u00B7 HEIC \u00B7 PNG \u00B7 GIF \u00B7 WebP \u00B7 AVIF "
                            "\u00B7 RAW"));
    QWidget host;
    auto *view = new BomEmptyView(&host);
    QCOMPARE(view->accessibleDescription(), BomEmptyView::formatsText());
}

void EmptyViewTests::fontSpacingFollowsDevice()
{
    // PR 2's declared signature stays as it is
    using DeclaredFont = QFont (*)(qreal, int, qreal, bool);
    const DeclaredFont declared = static_cast<DeclaredFont>(&BomTheme::font);
    const QFont fromDeclared = declared(13, 600, -0.005, false);
    QCOMPARE(fromDeclared.pointSizeF(), 13.0);

    // Tracking is pixels at the DPI of whatever the text is drawn on. QFont keeps it in 1/64 px.
    QImage image(8, 8, QImage::Format_ARGB32_Premultiplied);
    image.setDotsPerMeterY(qRound(144 / 0.0254));
    QCOMPARE(image.logicalDpiY(), 144);
    const QFont onImage = BomTheme::font(&image, 26, 600, -0.024);
    QVERIFY2(qAbs(onImage.letterSpacing() - (-0.024 * 26 * 2)) < 0.02,
             qPrintable(QString::number(onImage.letterSpacing())));
    QCOMPARE(onImage.pointSizeF(), 26.0);
    QCOMPARE(onImage.weight(), BomTheme::font(26, 600).weight());

    // A widget uses its screen's
    QWidget widget;
    const QFont onWidget = BomTheme::font(&widget, 14, 600, -0.005);
    QVERIFY(qAbs(onWidget.letterSpacing() - (-0.005 * 14 * widget.logicalDpiY() / 72.0)) < 0.02);

    // No device: the same as the declared function
    QCOMPARE(BomTheme::font(nullptr, 14, 600, -0.005), BomTheme::font(14, 600, -0.005));
}

void EmptyViewTests::glyphsStayInBox_data()
{
    QTest::addColumn<int>("glyph");
    QTest::addColumn<int>("size");
    QTest::addColumn<qreal>("pen");

    const char *names[] = { "Previous", "Next",  "Rotate", "Share",      "Trash",
                            "Info",     "Photo", "Close",  "ChevronDown" };
    struct Case
    {
        int size;
        qreal pen;
    };
    for (int glyph = 0; glyph < 9; ++glyph) {
        for (const Case &c : { Case{ 18, 1.6 }, Case{ 30, 1.6 }, Case{ 10, 1.6 }, Case{ 18, 4 } }) {
            QTest::addRow("%s %d pen %.1f", names[glyph], c.size, c.pen)
                    << glyph << c.size << c.pen;
        }
    }
}

void EmptyViewTests::glyphsStayInBox()
{
    QFETCH(int, glyph);
    QFETCH(int, size);
    QFETCH(qreal, pen);

    QImage image(64, 64, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    const QRect box(11, 13, size, size);
    {
        QPainter painter(&image);
        drawGlyph(painter, static_cast<BomGlyph>(glyph), QRectF(box), Qt::black, pen);
    }

    int inside = 0;
    int outside = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (qAlpha(image.pixel(x, y)) == 0)
                continue;
            if (box.contains(x, y))
                ++inside;
            else
                ++outside;
        }
    }
    QVERIFY2(inside > size, qPrintable(QString::number(inside)));
    QCOMPARE(outside, 0);
}

void EmptyViewTests::shadowIsCached()
{
    // The same shape gets the same image, not a new blur
    const QImage first = softShadowImage(QSizeF(120, 46), 23, 72, 12, 2);
    const QImage again = softShadowImage(QSizeF(120, 46), 23, 72, 12, 2);
    QVERIFY(!first.isNull());
    QCOMPARE(again.cacheKey(), first.cacheKey());
    QCOMPARE(first.devicePixelRatio(), 2.0);
    QVERIFY(softShadowImage(QSizeF(120, 46), 23, 140, 12, 2).cacheKey() != first.cacheKey());
    QVERIFY(softShadowImage(QSizeF(120, 46), 23, 72, 12, 1).cacheKey() != first.cacheKey());

    // Nearby pixel ratios each get their own image, at their own ratio
    const QImage near1 = softShadowImage(QSizeF(120, 46), 23, 72, 12, 1.2501);
    const QImage near2 = softShadowImage(QSizeF(120, 46), 23, 72, 12, 1.2504);
    QVERIFY(near1.cacheKey() != near2.cacheKey());
    QCOMPARE(near1.devicePixelRatio(), 1.2501);
    QCOMPARE(near2.devicePixelRatio(), 1.2504);

    // Painted: dark under the shape, moved down, soft at the edges, nothing far away
    QImage canvas(300, 200, QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::transparent);
    {
        QPainter painter(&canvas);
        drawSoftShadow(painter, QRectF(90, 70, 120, 46), 23, 72, 12, 6);
    }
    const int middle = qAlpha(canvas.pixel(150, 93 + 6));
    QVERIFY2(middle > 60 && middle <= 72, qPrintable(QString::number(middle)));
    const int above = qAlpha(canvas.pixel(150, 70 - 4));
    const int below = qAlpha(canvas.pixel(150, 116 + 4));
    QVERIFY2(below > above, qPrintable(QStringLiteral("%1 %2").arg(above).arg(below)));
    QCOMPARE(qAlpha(canvas.pixel(0, 0)), 0);
    QCOMPARE(qAlpha(canvas.pixel(299, 199)), 0);
}

void EmptyViewTests::renderPreviews()
{
    // Off by default: BOM_EMPTYVIEW_RENDER_DIR=<folder> writes the empty window in light and dark
    // at the usual and the compact sizes, and in Korean too with BOM_EMPTYVIEW_KO_QM=<path of
    // qview_ko.qm>
    const QString outputDir = qEnvironmentVariable("BOM_EMPTYVIEW_RENDER_DIR");
    if (outputDir.isEmpty())
        QSKIP("Set BOM_EMPTYVIEW_RENDER_DIR to write preview images");
    QVERIFY(QDir().mkpath(outputDir));

    setRecents({});
    const QString koreanCatalog = qEnvironmentVariable("BOM_EMPTYVIEW_KO_QM");
    const QList<QPair<QString, QString>> languages = koreanCatalog.isEmpty()
            ? QList<QPair<QString, QString>>{ { "en", QString() } }
            : QList<QPair<QString, QString>>{ { "en", QString() }, { "ko", koreanCatalog } };

    const auto render = [&](const QString &name, const QSize &size) {
        auto *window = new MainWindow;
        layOut(window, size);
        QImage image(size * 2, QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(2);
        image.fill(Qt::transparent);
        window->render(&image);
        const bool saved = image.save(QDir(outputDir).filePath(name));
        closeWindow(window);
        return saved;
    };

    for (const auto &language : languages) {
        QTranslator translator;
        if (!language.second.isEmpty()) {
            QVERIFY(translator.load(language.second));
            QCoreApplication::installTranslator(&translator);
        }
        const QSize plain = smallestFullSize(0);
        qInfo("%s: whole block from %dx%d (%dx%d with a 28-px titlebar)",
              qPrintable(language.first), plain.width(), plain.height(), plain.width(),
              plain.height() + 28);

        for (int appearance : { 1, 2 }) {
            setOption("appearance", appearance);
            for (const QSize &size : { QSize(1440, 900), QSize(760, 540), QSize(480, 360),
                                       QSize(320, 240), QSize(200, 220), QSize(200, 108) }) {
                QVERIFY(render(QStringLiteral("empty-%1-%2-%3x%4.png")
                                       .arg(language.first, appearance == 1 ? "light" : "dark")
                                       .arg(size.width())
                                       .arg(size.height()),
                               size));
            }

            // The guide alone in photo areas smaller than a window can be here (offscreen windows
            // carry a menu bar): the smallest with the guarantee, and below it
            for (const QSize &size : { QSize(120, 62), QSize(200, 88), QSize(88, 88) }) {
                QWidget host;
                QPalette canvas = host.palette();
                canvas.setColor(QPalette::Window, BomTheme::palette().canvas);
                host.setPalette(canvas);
                host.setAutoFillBackground(true);
                host.resize(size);
                auto *view = new BomEmptyView(&host);
                view->relayout();
                QImage image(size * 2, QImage::Format_ARGB32_Premultiplied);
                image.setDevicePixelRatio(2);
                image.fill(Qt::transparent);
                host.render(&image);
                QVERIFY(image.save(QDir(outputDir).filePath(
                        QStringLiteral("guide-%1-%2-%3x%4.png")
                                .arg(language.first, appearance == 1 ? "light" : "dark")
                                .arg(size.width())
                                .arg(size.height()))));
            }
        }

        // A background colour of the user's own, dark and light
        setOption("appearance", 1);
        for (const char *color : { "#304050", "#E8E0D0", "#00D700", "#7F7F7F" }) {
            setOption("bgcolor", color);
            QVERIFY(render(QStringLiteral("empty-%1-custom%2-760x540.png")
                                   .arg(language.first, QString::fromLatin1(color + 1)),
                           QSize(760, 540)));
        }
        setOption("bgcolor", QVariant());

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

    QVApplication app(argc, argv);
    EmptyViewTests emptyViewTests;
    return QTest::qExec(&emptyViewTests, argc, argv);
}

#include "tst_emptyviewtests.moc"
