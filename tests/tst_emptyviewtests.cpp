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
    void smallestFullBlock();
    void customBackgroundStaysReadable();
    void recentMenuWithoutRecents();
    void recentMenuListsEight();
    void recentsSkipVanishedFiles();
    void openPillOpensDialog();
    void pillsWorkFromKeyboard();
    void guideLetsClicksThrough();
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

    for (const QSize &size : { QSize(150, 200), QSize(200, 220), QSize(320, 240), QSize(480, 360),
                               QSize(400, 560), QSize(760, 540), QSize(1440, 900) }) {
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

    // Both pills whole, inside the window and below the titlebar, 46 high
    const QRect free(0, topInset, size.width(), size.height() - topInset);
    const QRect open = view->openButton()->geometry();
    const QRect recent = view->recentButton()->geometry();
    QVERIFY2(free.contains(open),
             qPrintable(QStringLiteral("open %1,%2 %3x%4")
                                .arg(open.x())
                                .arg(open.y())
                                .arg(open.width())
                                .arg(open.height())));
    QVERIFY2(free.contains(recent),
             qPrintable(QStringLiteral("recent %1,%2 %3x%4")
                                .arg(recent.x())
                                .arg(recent.y())
                                .arg(recent.width())
                                .arg(recent.height())));
    QCOMPARE(open.height(), 46);
    QCOMPARE(recent.height(), 46);
    QVERIFY(!view->openButton()->isHidden());
    QVERIFY(!view->recentButton()->isHidden());

    // Whatever else shows is inside too, and nothing overlaps
    const QList<QRect> parts = partsInParent(view);
    for (int i = 0; i < parts.size(); ++i) {
        QVERIFY(free.contains(parts.at(i)));
        for (int j = i + 1; j < parts.size(); ++j)
            QVERIFY2(!parts.at(i).intersects(parts.at(j)), qPrintable(QString::number(i * 10 + j)));
    }

    // Parts go in the agreed order: the formats line, the icon, the second line, the first
    const bool formats = !view->formatsRect().isNull();
    const bool icon = !view->iconRect().isNull();
    const int lines = view->sentenceRect().height() / 34;
    if (formats)
        QVERIFY(icon);
    if (icon)
        QCOMPARE(lines, 2);
    QVERIFY(lines >= 0 && lines <= 2);

    if (longWords)
        QCoreApplication::removeTranslator(&translator);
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
}

void EmptyViewTests::customBackgroundStaysReadable()
{
    // A dark colour of the user's own, in the light appearance
    setOption("appearance", 1);
    setOption("bgcolor", "#304050");

    auto *window = new MainWindow;
    layOut(window, QSize(1000, 700));
    auto *emptyView = window->findChild<BomEmptyView *>();
    QWidget *graphicsView = emptyView->parentWidget();
    QWidget *open = emptyView->openButton();
    QWidget *recent = emptyView->recentButton();
    const QPoint canvasPoint = graphicsView->mapTo(window, QPoint(6, graphicsView->height() - 6));
    const QPoint openPoint = open->mapTo(window, QPoint(10, open->height() / 2));
    const QPoint recentPoint = recent->mapTo(window, QPoint(10, recent->height() / 2));
    const QRect firstLine =
            QRect(emptyView->sentenceRect().topLeft(), QSize(emptyView->sentenceRect().width(), 34))
                    .translated(emptyView->mapTo(window, QPoint()));

    // The colour of the line's stems: the pixel least like the background
    const auto inkOf = [&](const QImage &image, const QColor &background) {
        QColor ink = background;
        int best = -1;
        for (int y = firstLine.top(); y <= firstLine.bottom(); ++y) {
            for (int x = firstLine.left(); x <= firstLine.right(); ++x) {
                const QColor color = colorAt(image, QPoint(x, y));
                const int distance = qAbs(color.red() - background.red())
                        + qAbs(color.green() - background.green())
                        + qAbs(color.blue() - background.blue());
                if (distance > best) {
                    best = distance;
                    ink = color;
                }
            }
        }
        return ink;
    };

    // The painted canvas keeps the user's colour; words and pills take the dark palette
    QImage image = window->grab().toImage();
    QCOMPARE(colorAt(image, canvasPoint), QColor("#304050"));
    QCOMPARE(colorAt(image, openPoint), QColor("#F2F2F0"));
    QCOMPARE(colorAt(image, recentPoint), QColor("#232323"));
    QCOMPARE(inkOf(image, QColor("#304050")), QColor("#F2F2F0"));

    // A light colour of the user's own takes the light palette, even in the dark appearance
    setOption("appearance", 2);
    setOption("bgcolor", "#E8E0D0");
    image = window->grab().toImage();
    QCOMPARE(colorAt(image, canvasPoint), QColor("#E8E0D0"));
    QCOMPARE(colorAt(image, openPoint), QColor("#151515"));
    QCOMPARE(colorAt(image, recentPoint), QColor("#F4F4F3"));
    QCOMPARE(inkOf(image, QColor("#E8E0D0")), QColor("#151515"));

    // Without it, the theme's canvas and palette again
    setOption("bgcolorenabled", false);
    image = window->grab().toImage();
    QCOMPARE(colorAt(image, canvasPoint), QColor("#161616"));
    QCOMPARE(colorAt(image, openPoint), QColor("#F2F2F0"));
    QCOMPARE(colorAt(image, recentPoint), QColor("#232323"));

    closeWindow(window);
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

void EmptyViewTests::guideLetsClicksThrough()
{
    // The window's layout: the guide over a graphics view, which fills the window
    QWidget host;
    auto *layout = new QVBoxLayout(&host);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *graphicsView = new QVGraphicsView(&host);
    layout->addWidget(graphicsView);
    auto *view = new BomEmptyView(graphicsView);
    host.resize(800, 600);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    QWindow *window = host.windowHandle();
    ViewportEvents events;
    graphicsView->viewport()->installEventFilter(&events);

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

    // The pills take their own clicks
    QSignalSpy openSpy(view, &BomEmptyView::openRequested);
    const QPoint openPoint = graphicsView->mapTo(&host, open.center());
    QCOMPARE(host.childAt(openPoint), view->openButton());
    QCOMPARE(host.childAt(graphicsView->mapTo(&host, recent.center())), view->recentButton());
    events.types.clear();
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, openPoint);
    QCOMPARE(openSpy.count(), 1);
    QCOMPARE(events.count(QEvent::MouseButtonPress), 0);
}

void EmptyViewTests::dropsReachTheirTargets()
{
    QWidget host;
    auto *layout = new QVBoxLayout(&host);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *graphicsView = new QVGraphicsView(&host);
    layout->addWidget(graphicsView);
    auto *view = new BomEmptyView(graphicsView);
    host.resize(800, 600);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    ViewportEvents events;
    graphicsView->viewport()->installEventFilter(&events);
    int dropCount = 0;
    const QMimeData *droppedData = nullptr;
    connect(view, &BomEmptyView::mimeDataDropped, this, [&](const QMimeData *data) {
        ++dropCount;
        droppedData = data;
    });

    QMimeData mimeData;
    mimeData.setUrls({ QUrl::fromLocalFile(makePhoto("carried.png", Qt::yellow)) });
    // The window gets the drag as the platform hands it over, and picks the widget under it
    const auto send = [&](QEvent::Type type, const QPoint &point) {
        if (type == QEvent::Drop) {
            QDropEvent drop(QPointF(point), Qt::CopyAction, &mimeData, Qt::LeftButton,
                            Qt::NoModifier);
            QCoreApplication::sendEvent(host.windowHandle(), &drop);
            return drop.isAccepted();
        }
        if (type == QEvent::DragEnter) {
            QDragEnterEvent enter(DragPoint(point), Qt::CopyAction, &mimeData, Qt::LeftButton,
                                  Qt::NoModifier);
            QCoreApplication::sendEvent(host.windowHandle(), &enter);
            return enter.isAccepted();
        }
        QDragMoveEvent move(DragPoint(point), Qt::CopyAction, &mimeData, Qt::LeftButton,
                            Qt::NoModifier);
        QCoreApplication::sendEvent(host.windowHandle(), &move);
        return move.isAccepted();
    };
    const QPoint canvas(20, 580);
    const QPoint openPill = view->openButton()->mapTo(&host, view->openButton()->rect().center());
    const QPoint recentPill =
            view->recentButton()->mapTo(&host, view->recentButton()->rect().center());
    const QPoint words = view->mapTo(&host, view->sentenceRect().center());

    // From the canvas onto a pill, dropped there: the guide passes it on
    QVERIFY(send(QEvent::DragEnter, canvas));
    QCOMPARE(events.count(QEvent::DragEnter), 1);
    QVERIFY(send(QEvent::DragMove, openPill));
    QVERIFY(send(QEvent::Drop, openPill));
    QCOMPARE(dropCount, 1);
    QCOMPARE(droppedData, &mimeData);
    QCOMPARE(events.count(QEvent::Drop), 0);

    // From a pill onto the guide's words, dropped there: the canvas takes it
    QVERIFY(send(QEvent::DragEnter, recentPill));
    QVERIFY(send(QEvent::DragMove, words));
    QCOMPARE(events.count(QEvent::DragEnter), 2);
    QVERIFY(send(QEvent::Drop, words));
    QCOMPARE(events.count(QEvent::Drop), 1);
    QCOMPARE(dropCount, 1);
}

void EmptyViewTests::dropOnPillLoadsInWindow()
{
    auto *window = new MainWindow;
    auto *emptyView = window->findChild<BomEmptyView *>();
    QWidget *pill = emptyView->openButton();
    QVERIFY(pill->acceptDrops());
    QVERIFY(emptyView->recentButton()->acceptDrops());

    const QString photo = makePhoto("dropped.png", Qt::blue);
    QMimeData mimeData;
    mimeData.setUrls({ QUrl::fromLocalFile(photo) });
    QDragEnterEvent enter(DragPoint(10, 10), Qt::CopyAction, &mimeData, Qt::LeftButton,
                          Qt::NoModifier);
    QCoreApplication::sendEvent(pill, &enter);
    QVERIFY(enter.isAccepted());
    QDropEvent drop(QPointF(10, 10), Qt::CopyAction, &mimeData, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(pill, &drop);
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
             QStringLiteral("JPEG · HEIC · PNG · GIF · WebP · AVIF "
                            "· RAW"));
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
                                       QSize(320, 240), QSize(200, 220) }) {
                QVERIFY(render(QStringLiteral("empty-%1-%2-%3x%4.png")
                                       .arg(language.first, appearance == 1 ? "light" : "dark")
                                       .arg(size.width())
                                       .arg(size.height()),
                               size));
            }
        }

        // A background colour of the user's own, dark and light
        setOption("appearance", 1);
        for (const char *color : { "#304050", "#E8E0D0" }) {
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
