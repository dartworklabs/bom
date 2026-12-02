#include <QtTest>

#include "bomemptyview.h"
#include "bomglyphs.h"
#include "bompillbutton.h"
#include "bomshadow.h"
#include "bomtheme.h"
#include "qvapplication.h"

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
#include <QtMath>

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
    void recentMenuWithoutRecents();
    void recentMenuListsEight();
    void openPillOpensDialog();
    void pillsWorkFromKeyboard();
    void dropsOnPillsReachTheWindow();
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

    // Gone as soon as a photo is on its way, and while it shows
    window->openFile(photo);
    QVERIFY(emptyView->isHidden());
    QTRY_VERIFY(window->getIsPixmapLoaded());
    QVERIFY(emptyView->isHidden());

    // Back when the last photo closes: delete it (a copy in a temporary folder) for good
    window->deleteFile(true);
    QVERIFY(!QFile::exists(photo));
    QTRY_VERIFY(!emptyView->isHidden());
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
    // high and 12 apart. Geometry is in device-independent pixels.
    const QRect icon = view->iconRect();
    QCOMPARE(icon.size(), QSize(104, 104));
    const QRect sentence = view->sentenceRect();
    QCOMPARE(sentence.top() - (icon.top() + icon.height()), 30);
    QCOMPARE(sentence.height(), 2 * 34);

    const QRect open = view->openButton()->geometry();
    const QRect recent = view->recentButton()->geometry();
    QCOMPARE(open.top() - (sentence.top() + sentence.height()), 36);
    QCOMPARE(open.height(), 46);
    QCOMPARE(recent.height(), 46);
    QCOMPARE(recent.top(), open.top());
    QCOMPARE(recent.left() - (open.left() + open.width()), 12);
    QVERIFY(open.width() > 46);
    QVERIFY(recent.width() > 46);

    // One centre line for the icon, the sentence and the pair of pills
    const int iconMiddle2 = 2 * icon.left() + icon.width();
    QVERIFY(qAbs(2 * sentence.left() + sentence.width() - iconMiddle2) <= 1);
    QVERIFY(qAbs(open.left() + recent.left() + recent.width() - iconMiddle2) <= 1);

    // The formats line under the pills
    const QRect formats = view->formatsRect();
    QVERIFY(!formats.isEmpty());
    QCOMPARE(formats.top() - (open.top() + open.height()), 18);
    QVERIFY(qAbs(2 * formats.left() + formats.width() - iconMiddle2) <= 1);

    // All of it inside the view, the view inside the window and centred across it, below the
    // titlebar
    const QRect content = icon.united(sentence).united(open).united(recent).united(formats);
    QVERIFY(view->rect().contains(content));
    QVERIFY(host.rect().contains(view->geometry()));
    QVERIFY(qAbs(2 * view->geometry().left() + view->width() - size.width()) <= 1);
    QVERIFY(view->mapToParent(icon.topLeft()).y() >= topInset + 16);

    // Roughly in the middle of the free height, a little above it
    const int contentMiddle = view->mapToParent(content.center()).y();
    const int freeMiddle = topInset + (size.height() - topInset) / 2;
    QVERIFY2(contentMiddle < freeMiddle && contentMiddle > freeMiddle - 40,
             qPrintable(QStringLiteral("%1 vs %2").arg(contentMiddle).arg(freeMiddle)));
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
        QVERIFY(!pill->acceptDrops());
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

void EmptyViewTests::dropsOnPillsReachTheWindow()
{
    auto *window = new MainWindow;
    auto *emptyView = window->findChild<BomEmptyView *>();

    // Qt gives a drag to the nearest widget under the pointer that takes drops: for the pills,
    // that is the guide
    for (QWidget *pill : { emptyView->openButton(), emptyView->recentButton() }) {
        QWidget *target = pill;
        while (target && !target->acceptDrops())
            target = target->parentWidget();
        QCOMPARE(target, emptyView);
    }

    const QString photo = makePhoto("dropped.png", Qt::blue);
    QMimeData mimeData;
    mimeData.setUrls({ QUrl::fromLocalFile(photo) });
    QWidget *pill = emptyView->openButton();
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    const QPointF enterPoint(10, 10);
#else
    const QPoint enterPoint(10, 10);
#endif
    QDragEnterEvent enter(enterPoint, Qt::CopyAction, &mimeData, Qt::LeftButton, Qt::NoModifier);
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
    QCOMPARE(BomEmptyView::formatsText({ ".png", ".jpg", ".gif" }),
             QStringLiteral("JPEG, PNG, GIF and more"));
    QCOMPARE(BomEmptyView::formatsText(
                     { ".webp", ".heif", ".avif", ".jpeg", ".PNG", ".gif", ".tif", ".bmp" }),
             QStringLiteral("JPEG, PNG, HEIC, GIF, WebP, AVIF and more"));
    QCOMPARE(BomEmptyView::formatsText({ ".bmp", ".xpm" }), QString());

    // Qt reads JPEG and PNG everywhere, so the app's own list starts with them
    QVERIFY(BomEmptyView::formatsText(qvApp->getFileExtensionList())
                    .startsWith(QStringLiteral("JPEG, PNG")));
}

void EmptyViewTests::fontSpacingFollowsDevice()
{
    // Tracking is pixels at the DPI of whatever the text is drawn on. QFont keeps it in 1/64 px.
    QImage image(8, 8, QImage::Format_ARGB32_Premultiplied);
    image.setDotsPerMeterY(qRound(144 / 0.0254));
    QCOMPARE(image.logicalDpiY(), 144);
    const QFont onImage = BomTheme::font(26, 600, -0.024, false, &image);
    QVERIFY2(qAbs(onImage.letterSpacing() - (-0.024 * 26 * 2)) < 0.02,
             qPrintable(QString::number(onImage.letterSpacing())));

    // A widget uses its screen's
    QWidget widget;
    const QFont onWidget = BomTheme::font(14, 600, -0.005, false, &widget);
    QVERIFY(qAbs(onWidget.letterSpacing() - (-0.005 * 14 * widget.logicalDpiY() / 72.0)) < 0.02);
}

void EmptyViewTests::glyphsStayInBox_data()
{
    QTest::addColumn<int>("glyph");
    QTest::addColumn<int>("size");

    const char *names[] = { "Previous", "Next",  "Rotate", "Share",      "Trash",
                            "Info",     "Photo", "Close",  "ChevronDown" };
    for (int glyph = 0; glyph < 9; ++glyph) {
        for (int size : { 18, 30 }) {
            QTest::addRow("%s %d", names[glyph], size) << glyph << size;
        }
    }
}

void EmptyViewTests::glyphsStayInBox()
{
    QFETCH(int, glyph);
    QFETCH(int, size);

    QImage image(64, 64, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    const QRect box(11, 13, size, size);
    {
        QPainter painter(&image);
        drawGlyph(painter, static_cast<BomGlyph>(glyph), QRectF(box), Qt::black);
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
    QVERIFY2(inside > 2 * size, qPrintable(QString::number(inside)));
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
    // at two sizes, and in Korean too with BOM_EMPTYVIEW_KO_QM=<path of qview_ko.qm>
    const QString outputDir = qEnvironmentVariable("BOM_EMPTYVIEW_RENDER_DIR");
    if (outputDir.isEmpty())
        QSKIP("Set BOM_EMPTYVIEW_RENDER_DIR to write preview images");
    QVERIFY(QDir().mkpath(outputDir));

    setRecents({});
    const QString koreanCatalog = qEnvironmentVariable("BOM_EMPTYVIEW_KO_QM");
    const QList<QPair<QString, QString>> languages = koreanCatalog.isEmpty()
            ? QList<QPair<QString, QString>>{ { "en", QString() } }
            : QList<QPair<QString, QString>>{ { "en", QString() }, { "ko", koreanCatalog } };

    for (const auto &language : languages) {
        QTranslator translator;
        if (!language.second.isEmpty()) {
            QVERIFY(translator.load(language.second));
            QCoreApplication::installTranslator(&translator);
        }
        for (int appearance : { 1, 2 }) {
            setOption("appearance", appearance);
            for (const QSize &size : { QSize(1440, 900), QSize(760, 540) }) {
                auto *window = new MainWindow;
                layOut(window, size);
                QImage image(size * 2, QImage::Format_ARGB32_Premultiplied);
                image.setDevicePixelRatio(2);
                image.fill(Qt::transparent);
                window->render(&image);
                const QString path = QDir(outputDir).filePath(
                        QStringLiteral("empty-%1-%2-%3x%4.png")
                                .arg(language.first, appearance == 1 ? "light" : "dark")
                                .arg(size.width())
                                .arg(size.height()));
                QVERIFY(image.save(path));
                closeWindow(window);
            }
        }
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
