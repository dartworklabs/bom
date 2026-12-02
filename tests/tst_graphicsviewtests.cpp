#include <QtTest>

#include "mainwindow.h"
#include "qvapplication.h"
#include "qvgraphicsview.h"

#include <QGraphicsPixmapItem>
#include <QPainter>
#include <QPointingDevice>
#include <QScrollBar>
#include <QTemporaryDir>

// Trackpad gestures on the image view, sent as the events Qt makes from macOS trackpad input.
class GraphicsViewTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();
    void cleanupTestCase();

    void swipeLeftShowsNextImage();
    void swipeRightShowsPreviousImage();
    void lateMomentumDoesNotMoveAgain();
    void quickFlickCountsMomentum();
    void lateMomentumCompletesQuickFlick();
    void lateMomentumKeepsPanning();
    void beginWithMovementIsKept();
    void splitBeginCountsBothParts();
    void shortSwipeDoesNothing();
    void verticalScrollStillPans();
    void verticalAfterSidewaysStartPans();
    void zoomedInImagePansSideways();
    void shiftScrollPans();
    void modifierPressedMidSwipeDoesNotNavigate();
    void optionPressedMidSwipePansHeldMovement();
    void shiftReleasedAfterBeginKeepsItsPan();
    void ctrlPressedAfterBeginKeepsItsPan();
    void beginZoomsAsItsOwnStep();
    void smallVerticalPanIsKept();
    void cancelledTouchDoesNotFinishShortSwipe();
    void unfinishedBeginDoesNotJoinNextGesture();
    void openingAnotherFileEndsSwipe();
    void openingAnotherFileBeforeFirstUpdateEndsGesture();
    void openingAnotherFileEndsPan();
    void lateMomentumWithShiftAfterSwipeDoesNothing();
    void openingAnotherFileBeforeLateMomentum();
    void zoomingInDuringSwipeMakesItAPan();
    void lateMomentumBeginThenEndAfterFileOpen();
    void gestureStartedDuringLoadEndsWhenImageAppears();
    void swipeFollowsRightToLeftLayout();
    void mouseWheelStillZooms();
    void scrollZoomSettingKeepsTrackpadZooming();
    void pinchStillZooms();
    void smartZoomTogglesFitAndOriginal();
    void smartZoomKeepsTappedSpot();
    void smartZoomUsesGlobalPosition();
    void smartZoomKeepsMirroring();
    void smartZoomRightAfterFitKeepsOriginalPixels();
    void smartZoomWithoutCursorZoomCenters();
    void smartZoomFromZoomedReturnsToFit();

private:
    void setOption(const QString &key, const QVariant &value);
    void scroll(QPoint pixelDelta, Qt::ScrollPhase phase,
                Qt::KeyboardModifiers modifiers = Qt::NoModifier, bool sameTime = false);
    void swipe(QPoint stepDelta, int steps, int momentumSteps = 0);
    void smartZoomAt(QPointF pos, QPointF windowOffset = QPointF());
    void expectLoads(const QSignalSpy &loads, int count, const QString &file);
    QString shownFile() const;
    QGraphicsPixmapItem *pixmapItem() const;
    qreal shownWidth() const;
    QPointF imageFractionAt(QPointF viewportPos) const;
    bool isFitted() const;
    bool isOriginalSize() const;

    QTemporaryDir dir;
    QPointingDevice *trackpad = nullptr;
    quint64 clock = 1000; // event timestamps, ms
    MainWindow *window = nullptr;
    QVGraphicsView *view = nullptr;
};

void GraphicsViewTests::initTestCase()
{
    QVERIFY(dir.isValid());
    // Five images, so a swipe that moved twice would land on a different one than a single move.
    const QStringList names = { "a", "b", "c", "d", "e" };
    for (const QString &name : names) {
        QImage image(2400, 1600, QImage::Format_RGB32);
        image.fill(QColor(40, 90, 160));
        QPainter painter(&image);
        painter.setPen(Qt::white);
        for (int x = 0; x < image.width(); x += 100)
            painter.drawLine(x, 0, x, image.height());
        painter.end();
        QVERIFY(image.save(dir.filePath(name + ".png")));
    }

    trackpad = new QPointingDevice("test trackpad", 4242, QInputDevice::DeviceType::TouchPad,
                                   QPointingDevice::PointerType::Finger,
                                   QInputDevice::Capability::Position
                                           | QInputDevice::Capability::Scroll
                                           | QInputDevice::Capability::PixelScroll,
                                   2, 0, QString(), QPointingDeviceUniqueId(), this);

    QSettings settings;
    settings.setValue("firstlaunch", true); // no welcome dialog
    setOption("saverecents", false);
}

void GraphicsViewTests::init()
{
    window = new MainWindow();
    window->resize(1000, 700);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    view = window->findChild<QVGraphicsView *>();
    QVERIFY(view);
    QVApplication::openFile(window, dir.filePath("b.png"), false);
    QTRY_COMPARE(shownFile(), QString("b.png"));
    QTRY_VERIFY(isFitted());
}

void GraphicsViewTests::cleanup()
{
    window->close();
    delete window;
    window = nullptr;
    view = nullptr;
    setOption("scrollzoom", 1);
    setOption("cursorzoom", true);
}

void GraphicsViewTests::cleanupTestCase()
{
    QSettings().clear();
}

void GraphicsViewTests::setOption(const QString &key, const QVariant &value)
{
    QSettings settings;
    settings.beginGroup("options");
    settings.setValue(key, value);
    settings.sync();
    qvApp->getSettingsManager().loadSettings();
}

void GraphicsViewTests::scroll(QPoint pixelDelta, Qt::ScrollPhase phase,
                               Qt::KeyboardModifiers modifiers, bool sameTime)
{
    // Qt's macOS backend gives trackpad scrolls as points and as twice that in angle units.
    // Qt sends the two halves of a split diagonal event with the same timestamp.
    const QPointF pos = view->viewport()->rect().center();
    QWheelEvent event(pos, view->viewport()->mapToGlobal(pos), pixelDelta, pixelDelta * 2,
                      Qt::NoButton, modifiers, phase, false, Qt::MouseEventSynthesizedBySystem,
                      trackpad);
    if (!sameTime)
        clock += 8;
    event.setTimestamp(clock);
    QApplication::sendEvent(view->viewport(), &event);
}

void GraphicsViewTests::swipe(QPoint stepDelta, int steps, int momentumSteps)
{
    // The order Qt delivers when it finds the momentum queued as the fingers lift.
    scroll({ }, Qt::ScrollBegin);
    for (int i = 0; i < steps; ++i)
        scroll(stepDelta, Qt::ScrollUpdate);
    for (int i = 0; i < momentumSteps; ++i)
        scroll(stepDelta, Qt::ScrollMomentum);
    scroll({ }, Qt::ScrollEnd);
}

void GraphicsViewTests::smartZoomAt(QPointF pos, QPointF windowOffset)
{
    // Qt forwards native gestures with the position in window coordinates; windowOffset is where
    // the viewport sits in the window.
    const QPointF global = view->viewport()->mapToGlobal(pos);
    QNativeGestureEvent event(Qt::SmartZoomNativeGesture, trackpad, 2, pos + windowOffset,
                              pos + windowOffset, global, 1.0, QPointF());
    QApplication::sendEvent(view->viewport(), &event);
}

void GraphicsViewTests::expectLoads(const QSignalSpy &loads, int count, const QString &file)
{
    QTRY_COMPARE(shownFile(), file);
    // Give a second, unwanted move time to load too
    QTest::qWait(300);
    QCOMPARE(loads.count(), count);
    QCOMPARE(shownFile(), file);
}

QString GraphicsViewTests::shownFile() const
{
    return view->getCurrentFileDetails().fileInfo.fileName();
}

QGraphicsPixmapItem *GraphicsViewTests::pixmapItem() const
{
    for (QGraphicsItem *item : view->scene()->items())
        if (auto *pixmap = qgraphicsitem_cast<QGraphicsPixmapItem *>(item))
            return pixmap;
    return nullptr;
}

qreal GraphicsViewTests::shownWidth() const
{
    return view->transform().mapRect(pixmapItem()->sceneBoundingRect()).width();
}

QPointF GraphicsViewTests::imageFractionAt(QPointF viewportPos) const
{
    const QGraphicsPixmapItem *item = pixmapItem();
    const QPointF itemPos = item->mapFromScene(view->mapToScene(viewportPos.toPoint()));
    return { itemPos.x() / item->boundingRect().width(),
             itemPos.y() / item->boundingRect().height() };
}

bool GraphicsViewTests::isFitted() const
{
    // The fitted image fills the viewport in one direction (plus the 2 px overhang per side)
    const QRectF shown = view->transform().mapRect(pixmapItem()->sceneBoundingRect());
    const QRect viewport = view->viewport()->rect();
    return qAbs(shown.width() - (viewport.width() + 4)) <= 2
            || qAbs(shown.height() - (viewport.height() + 4)) <= 2;
}

bool GraphicsViewTests::isOriginalSize() const
{
    return qAbs(shownWidth() - 2400) < 1;
}

void GraphicsViewTests::swipeLeftShowsNextImage()
{
    // Fingers to the left (natural scrolling): content moves left, the next image comes in.
    QSignalSpy loads(view, &QVGraphicsView::fileChanged);
    swipe({ -12, 1 }, 8, 15);
    expectLoads(loads, 1, "c.png");
    QTRY_VERIFY(isFitted());
}

void GraphicsViewTests::swipeRightShowsPreviousImage()
{
    QSignalSpy loads(view, &QVGraphicsView::fileChanged);
    swipe({ 12, -1 }, 8, 15);
    expectLoads(loads, 1, "a.png");
}

void GraphicsViewTests::lateMomentumDoesNotMoveAgain()
{
    QSignalSpy loads(view, &QVGraphicsView::fileChanged);
    scroll({ }, Qt::ScrollBegin);
    for (int i = 0; i < 8; ++i)
        scroll({ -12, 0 }, Qt::ScrollUpdate);
    scroll({ }, Qt::ScrollEnd);
    expectLoads(loads, 1, "c.png");

    // Momentum that starts after Qt ended the fingers' sequence arrives as a new sequence. It is
    // still the same swipe, so it must not move on from the image it already loaded.
    scroll({ -12, 0 }, Qt::ScrollBegin);
    for (int i = 0; i < 20; ++i)
        scroll({ -12, 0 }, Qt::ScrollMomentum);
    scroll({ }, Qt::ScrollEnd);
    expectLoads(loads, 1, "c.png");

    // Fingers that move again make a new swipe.
    swipe({ -12, 0 }, 8);
    expectLoads(loads, 2, "d.png");
}

void GraphicsViewTests::quickFlickCountsMomentum()
{
    // A short flick whose fingers travel less than the distance still moves once with momentum.
    QSignalSpy loads(view, &QVGraphicsView::fileChanged);
    swipe({ -10, 0 }, 3, 10);
    expectLoads(loads, 1, "c.png");
}

void GraphicsViewTests::lateMomentumCompletesQuickFlick()
{
    // Fingers 35 px, momentum 20 px: the same flick as quickFlickCountsMomentum, but with the
    // momentum starting late, so Qt delivers it as a new sequence.
    QSignalSpy loads(view, &QVGraphicsView::fileChanged);
    scroll({ }, Qt::ScrollBegin);
    for (int i = 0; i < 5; ++i)
        scroll({ -7, 0 }, Qt::ScrollUpdate);
    scroll({ }, Qt::ScrollEnd);
    scroll({ -5, 0 }, Qt::ScrollBegin);
    for (int i = 0; i < 3; ++i)
        scroll({ -5, 0 }, Qt::ScrollMomentum);
    scroll({ }, Qt::ScrollEnd);
    expectLoads(loads, 1, "c.png");
}

void GraphicsViewTests::lateMomentumKeepsPanning()
{
    // A pan stays a pan through late momentum, even if the momentum runs sideways.
    QSignalSpy loads(view, &QVGraphicsView::fileChanged);
    const int scrollY = view->verticalScrollBar()->value();
    swipe({ 0, -12 }, 4);
    scroll({ -12, 0 }, Qt::ScrollBegin);
    for (int i = 0; i < 10; ++i)
        scroll({ -12, 0 }, Qt::ScrollMomentum);
    scroll({ }, Qt::ScrollEnd);
    QTest::qWait(300);
    QCOMPARE(loads.count(), 0);
    QCOMPARE(view->verticalScrollBar()->value(), scrollY + 48);
}

void GraphicsViewTests::beginWithMovementIsKept()
{
    // Fingers that touch down already moving give a begin with movement; after a swipe that
    // movement belongs to the new pan.
    QSignalSpy loads(view, &QVGraphicsView::fileChanged);
    swipe({ -12, 0 }, 8);
    expectLoads(loads, 1, "c.png");
    QTRY_VERIFY(isFitted());
    const int scrollY = view->verticalScrollBar()->value();
    scroll({ 0, -12 }, Qt::ScrollBegin);
    for (int i = 0; i < 3; ++i)
        scroll({ 0, -12 }, Qt::ScrollUpdate);
    scroll({ }, Qt::ScrollEnd);
    QCOMPARE(view->verticalScrollBar()->value(), scrollY + 48);
}

void GraphicsViewTests::splitBeginCountsBothParts()
{
    // Qt sends a diagonal begin as the full event plus an empty one at the same time. After a
    // swipe, the begin belongs to the next one.
    QSignalSpy loads(view, &QVGraphicsView::fileChanged);
    swipe({ -12, 0 }, 8);
    expectLoads(loads, 1, "c.png");
    QTRY_VERIFY(isFitted());
    scroll({ -30, -2 }, Qt::ScrollBegin);
    scroll({ }, Qt::ScrollBegin, Qt::NoModifier, true); // Qt's empty second half
    scroll({ -12, 0 }, Qt::ScrollUpdate); // 42 px: counted once, not yet a move
    QTest::qWait(300);
    QCOMPARE(loads.count(), 1);
    scroll({ -12, 0 }, Qt::ScrollUpdate); // 54 px with the begin, 24 without
    scroll({ }, Qt::ScrollEnd);
    expectLoads(loads, 2, "d.png");
}

void GraphicsViewTests::shortSwipeDoesNothing()
{
    const int scrollX = view->horizontalScrollBar()->value();
    const int scrollY = view->verticalScrollBar()->value();
    swipe({ -5, 0 }, 6); // 30 px
    QTest::qWait(100);
    QCOMPARE(shownFile(), QString("b.png"));
    // Before, a sideways scroll pushed the fitted image off-centre.
    QCOMPARE(view->horizontalScrollBar()->value(), scrollX);
    QCOMPARE(view->verticalScrollBar()->value(), scrollY);
}

void GraphicsViewTests::verticalScrollStillPans()
{
    const int scrollY = view->verticalScrollBar()->value();
    swipe({ 1, -12 }, 8); // 96 px down, as before; the first few px are not lost
    QTest::qWait(100);
    QCOMPARE(shownFile(), QString("b.png"));
    QCOMPARE(view->verticalScrollBar()->value(), scrollY + 96);
}

void GraphicsViewTests::verticalAfterSidewaysStartPans()
{
    // A sideways wobble at the start must not swallow a pan that turns out vertical.
    const int scrollY = view->verticalScrollBar()->value();
    scroll({ }, Qt::ScrollBegin);
    scroll({ -9, 0 }, Qt::ScrollUpdate);
    for (int i = 0; i < 8; ++i)
        scroll({ 0, -12 }, Qt::ScrollUpdate);
    scroll({ }, Qt::ScrollEnd);
    QTest::qWait(100);
    QCOMPARE(shownFile(), QString("b.png"));
    QCOMPARE(view->verticalScrollBar()->value(), scrollY + 96);
}

void GraphicsViewTests::zoomedInImagePansSideways()
{
    view->originalSize();
    QVERIFY(shownWidth() > view->viewport()->width());
    const int scrollX = view->horizontalScrollBar()->value();
    swipe({ -12, 0 }, 8, 10);
    QTest::qWait(100);
    QCOMPARE(shownFile(), QString("b.png"));
    QVERIFY(view->horizontalScrollBar()->value() > scrollX);
}

void GraphicsViewTests::shiftScrollPans()
{
    const int scrollY = view->verticalScrollBar()->value();
    scroll({ }, Qt::ScrollBegin, Qt::ShiftModifier);
    for (int i = 0; i < 8; ++i)
        scroll({ -12, 0 }, Qt::ScrollUpdate, Qt::ShiftModifier);
    scroll({ }, Qt::ScrollEnd, Qt::ShiftModifier);
    QTest::qWait(100);
    QCOMPARE(shownFile(), QString("b.png"));
    QCOMPARE(view->verticalScrollBar()->value(), scrollY + 96); // Shift turns it vertical
}

void GraphicsViewTests::modifierPressedMidSwipeDoesNotNavigate()
{
    // Qt updates the modifiers while the fingers move. Shift pressed part-way pans as Shift does,
    // after the sideways movement held back so far.
    const int scrollX = view->horizontalScrollBar()->value();
    const int scrollY = view->verticalScrollBar()->value();
    scroll({ }, Qt::ScrollBegin);
    scroll({ -12, 0 }, Qt::ScrollUpdate);
    scroll({ -12, 0 }, Qt::ScrollUpdate);
    for (int i = 0; i < 6; ++i)
        scroll({ -12, 0 }, Qt::ScrollUpdate, Qt::ShiftModifier);
    scroll({ }, Qt::ScrollEnd, Qt::ShiftModifier);
    QTest::qWait(100);
    QCOMPARE(shownFile(), QString("b.png"));
    QCOMPARE(view->horizontalScrollBar()->value(), scrollX + 24);
    QCOMPARE(view->verticalScrollBar()->value(), scrollY + 72);

    // Ctrl pressed part-way zooms as before, and the rest of that scroll does not navigate.
    scroll({ }, Qt::ScrollBegin);
    scroll({ -12, 0 }, Qt::ScrollUpdate);
    for (int i = 0; i < 3; ++i)
        scroll({ 0, 12 }, Qt::ScrollUpdate, Qt::ControlModifier);
    QVERIFY(!isFitted());
    for (int i = 0; i < 8; ++i)
        scroll({ -12, 0 }, Qt::ScrollUpdate);
    scroll({ }, Qt::ScrollEnd);
    QTest::qWait(100);
    QCOMPARE(shownFile(), QString("b.png"));
}

void GraphicsViewTests::optionPressedMidSwipePansHeldMovement()
{
    // The held-back movement pans once, as the plain pan it was, before the scroll goes on with
    // the modifier.
    const int scrollX = view->horizontalScrollBar()->value();
    const int scrollY = view->verticalScrollBar()->value();
    scroll({ }, Qt::ScrollBegin);
    scroll({ -12, -4 }, Qt::ScrollUpdate);
    scroll({ -12, -4 }, Qt::ScrollUpdate, Qt::AltModifier);
    scroll({ }, Qt::ScrollEnd, Qt::AltModifier);
    QTest::qWait(100);
    QCOMPARE(shownFile(), QString("b.png"));
    QCOMPARE(view->horizontalScrollBar()->value(), scrollX + 24);
    QCOMPARE(view->verticalScrollBar()->value(), scrollY + 8);
}

void GraphicsViewTests::shiftReleasedAfterBeginKeepsItsPan()
{
    // Movement in a begin made with Shift held is a Shift pan, even if Shift is released before
    // the fingers' next event; it does not count toward a swipe.
    QSignalSpy loads(view, &QVGraphicsView::fileChanged);
    const int scrollY = view->verticalScrollBar()->value();
    scroll({ -30, 0 }, Qt::ScrollBegin, Qt::ShiftModifier);
    scroll({ -12, 0 }, Qt::ScrollUpdate);
    scroll({ -12, 0 }, Qt::ScrollUpdate); // 54 px if the begin counted, 24 without
    scroll({ }, Qt::ScrollEnd);
    QTest::qWait(300);
    QCOMPARE(loads.count(), 0);
    QCOMPARE(view->verticalScrollBar()->value(), scrollY + 30); // Shift turns it vertical
}

void GraphicsViewTests::ctrlPressedAfterBeginKeepsItsPan()
{
    // Movement in a plain begin pans; only the events made with Ctrl held zoom.
    const qreal width = shownWidth();
    scroll({ 0, -12 }, Qt::ScrollBegin);
    for (int i = 0; i < 3; ++i)
        scroll({ 0, 12 }, Qt::ScrollUpdate, Qt::ControlModifier);
    scroll({ }, Qt::ScrollEnd, Qt::ControlModifier);
    // Three zoom steps of 5 % (12 px = 24 angle units = 0.2 of a 25 % wheel step); folding the
    // begin into the first one would cancel that step.
    QTRY_VERIFY2(qAbs(shownWidth() / width - qPow(1.05, 3)) < 0.005,
                 qPrintable(QString::number(shownWidth() / width)));
}

void GraphicsViewTests::beginZoomsAsItsOwnStep()
{
    // With "Scrolling behavior: Zoom" the trackpad zooms one step per event, the begin included,
    // and when it arrives: here a fit (as from the keyboard) comes between the two.
    setOption("scrollzoom", 0);
    swipe({ 0, 12 }, 1); // a first touch; until one, a begin may be the last image's momentum
    view->resetScale();
    QTRY_VERIFY(isFitted());
    const qreal width = shownWidth();
    scroll({ 0, 12 }, Qt::ScrollBegin);
    QTRY_VERIFY(qAbs(shownWidth() / width - 1.05) < 0.0012);
    view->resetScale();
    QTRY_VERIFY(isFitted());
    scroll({ 0, 12 }, Qt::ScrollUpdate);
    scroll({ }, Qt::ScrollEnd);
    QTRY_VERIFY2(qAbs(shownWidth() / width - 1.05) < 0.0012,
                 qPrintable(QString::number(shownWidth() / width, 'f', 5)));
}

void GraphicsViewTests::smallVerticalPanIsKept()
{
    // A pan that ends before its direction is decided still pans.
    const int scrollY = view->verticalScrollBar()->value();
    scroll({ }, Qt::ScrollBegin);
    scroll({ 0, -4 }, Qt::ScrollUpdate);
    scroll({ }, Qt::ScrollEnd);
    swipe({ }, 0); // the next touch
    QCOMPARE(view->verticalScrollBar()->value(), scrollY + 4);
}

void GraphicsViewTests::cancelledTouchDoesNotFinishShortSwipe()
{
    // Qt ends a touch that lifts without moving with ScrollEnd, as it ends momentum. Such a touch
    // after a short swipe is a gesture of its own, not the rest of that swipe.
    QSignalSpy loads(view, &QVGraphicsView::fileChanged);
    const int scrollX = view->horizontalScrollBar()->value();
    const int scrollY = view->verticalScrollBar()->value();
    swipe({ -10, 0 }, 4); // 40 px: not a move yet
    scroll({ -12, 0 }, Qt::ScrollBegin);
    scroll({ }, Qt::ScrollEnd);
    scroll({ }, Qt::ScrollBegin, Qt::ShiftModifier);
    scroll({ }, Qt::ScrollEnd, Qt::ShiftModifier);
    QTest::qWait(300);
    QCOMPARE(loads.count(), 0);
    // Nor does the swipe's held-back movement turn into a pan.
    QCOMPARE(view->horizontalScrollBar()->value(), scrollX);
    QCOMPARE(view->verticalScrollBar()->value(), scrollY);
}

void GraphicsViewTests::unfinishedBeginDoesNotJoinNextGesture()
{
    // A begin whose sequence never finished (its end went to a dialog, say) is not part of the
    // next gesture.
    QSignalSpy loads(view, &QVGraphicsView::fileChanged);
    scroll({ -30, 0 }, Qt::ScrollBegin);
    scroll({ }, Qt::ScrollBegin);
    scroll({ -12, 0 }, Qt::ScrollUpdate);
    scroll({ -12, 0 }, Qt::ScrollUpdate); // 54 px if it joined, 24 without
    scroll({ }, Qt::ScrollEnd);
    QTest::qWait(300);
    QCOMPARE(loads.count(), 0);
}

void GraphicsViewTests::openingAnotherFileEndsSwipe()
{
    // A key press opens the next file part-way through a swipe; the rest of the swipe and its
    // late momentum must not move again from there.
    QSignalSpy loads(view, &QVGraphicsView::fileChanged);
    scroll({ }, Qt::ScrollBegin);
    for (int i = 0; i < 3; ++i)
        scroll({ -12, 0 }, Qt::ScrollUpdate);
    view->goToFile(QVGraphicsView::GoToFileMode::next);
    expectLoads(loads, 1, "c.png");
    scroll({ -12, 0 }, Qt::ScrollUpdate);
    scroll({ }, Qt::ScrollEnd);
    scroll({ -12, 0 }, Qt::ScrollBegin);
    for (int i = 0; i < 8; ++i)
        scroll({ -12, 0 }, Qt::ScrollMomentum);
    scroll({ }, Qt::ScrollEnd);
    expectLoads(loads, 1, "c.png");
}

void GraphicsViewTests::openingAnotherFileBeforeFirstUpdateEndsGesture()
{
    // The key press lands between the fingers touching down and their first movement.
    QSignalSpy loads(view, &QVGraphicsView::fileChanged);
    scroll({ }, Qt::ScrollBegin);
    view->goToFile(QVGraphicsView::GoToFileMode::next);
    expectLoads(loads, 1, "c.png");
    QTRY_VERIFY(isFitted());
    const int scrollX = view->horizontalScrollBar()->value();
    const int scrollY = view->verticalScrollBar()->value();
    for (int i = 0; i < 8; ++i)
        scroll({ -12, -2 }, Qt::ScrollUpdate);
    scroll({ }, Qt::ScrollEnd);
    expectLoads(loads, 1, "c.png");
    QCOMPARE(view->horizontalScrollBar()->value(), scrollX);
    QCOMPARE(view->verticalScrollBar()->value(), scrollY);

    // The next touch works again.
    swipe({ -12, 0 }, 8);
    expectLoads(loads, 2, "d.png");
}

void GraphicsViewTests::openingAnotherFileEndsPan()
{
    // A pan under way does not carry over to the newly opened image either.
    QSignalSpy loads(view, &QVGraphicsView::fileChanged);
    scroll({ }, Qt::ScrollBegin);
    scroll({ 0, -12 }, Qt::ScrollUpdate);
    scroll({ 0, -12 }, Qt::ScrollUpdate);
    view->goToFile(QVGraphicsView::GoToFileMode::next);
    expectLoads(loads, 1, "c.png");
    QTRY_VERIFY(isFitted());
    const int scrollY = view->verticalScrollBar()->value();
    for (int i = 0; i < 4; ++i)
        scroll({ 0, -12 }, Qt::ScrollUpdate);
    scroll({ }, Qt::ScrollEnd);
    QCOMPARE(view->verticalScrollBar()->value(), scrollY);

    // A new pan moves it as usual.
    swipe({ 0, -12 }, 4);
    QCOMPARE(view->verticalScrollBar()->value(), scrollY + 48);
}

void GraphicsViewTests::lateMomentumWithShiftAfterSwipeDoesNothing()
{
    // Shift pressed after the swipe moved, while the fingers are still down: Qt keeps Shift for
    // the momentum, which still belongs to that swipe.
    QSignalSpy loads(view, &QVGraphicsView::fileChanged);
    scroll({ }, Qt::ScrollBegin);
    for (int i = 0; i < 6; ++i)
        scroll({ -12, 0 }, Qt::ScrollUpdate);
    expectLoads(loads, 1, "c.png");
    QTRY_VERIFY(isFitted());
    const int scrollX = view->horizontalScrollBar()->value();
    const int scrollY = view->verticalScrollBar()->value();
    scroll({ 0, -12 }, Qt::ScrollUpdate, Qt::ShiftModifier);
    scroll({ }, Qt::ScrollEnd, Qt::ShiftModifier);
    scroll({ 0, -12 }, Qt::ScrollBegin, Qt::ShiftModifier);
    for (int i = 0; i < 6; ++i)
        scroll({ 0, -12 }, Qt::ScrollMomentum, Qt::ShiftModifier);
    scroll({ }, Qt::ScrollEnd, Qt::ShiftModifier);
    expectLoads(loads, 1, "c.png");
    QCOMPARE(view->horizontalScrollBar()->value(), scrollX);
    QCOMPARE(view->verticalScrollBar()->value(), scrollY);
}

void GraphicsViewTests::openingAnotherFileBeforeLateMomentum()
{
    // A pan ends, a key press opens the next file, then the pan's momentum starts late.
    QSignalSpy loads(view, &QVGraphicsView::fileChanged);
    swipe({ 0, -12 }, 3);
    view->goToFile(QVGraphicsView::GoToFileMode::next);
    expectLoads(loads, 1, "c.png");
    QTRY_VERIFY(isFitted());
    const int scrollY = view->verticalScrollBar()->value();
    scroll({ 0, -12 }, Qt::ScrollBegin);
    for (int i = 0; i < 4; ++i)
        scroll({ 0, -12 }, Qt::ScrollMomentum);
    scroll({ }, Qt::ScrollEnd);
    QCOMPARE(view->verticalScrollBar()->value(), scrollY);
}

void GraphicsViewTests::zoomingInDuringSwipeMakesItAPan()
{
    // Zooming in from the keyboard part-way through a sideways scroll: once the image is wider
    // than the view, the scroll pans it instead of moving to another image.
    QSignalSpy loads(view, &QVGraphicsView::fileChanged);
    scroll({ }, Qt::ScrollBegin);
    scroll({ -15, 0 }, Qt::ScrollUpdate);
    scroll({ -15, 0 }, Qt::ScrollUpdate);
    while (shownWidth() <= view->viewport()->width() + 8)
        view->zoomIn();
    const int scrollX = view->horizontalScrollBar()->value();
    scroll({ -25, 0 }, Qt::ScrollUpdate); // 55 px in all
    scroll({ }, Qt::ScrollEnd);
    QTest::qWait(300);
    QCOMPARE(loads.count(), 0);
    QCOMPARE(view->horizontalScrollBar()->value(), scrollX + 55);
}

void GraphicsViewTests::lateMomentumBeginThenEndAfterFileOpen()
{
    // A pan's momentum starts late, after a key press opened the next file, and stops at once:
    // Qt sends just a begin and an end. Neither a plain one nor one with Ctrl (zoom) touches the
    // new image.
    QSignalSpy loads(view, &QVGraphicsView::fileChanged);
    swipe({ 0, -12 }, 3);
    view->goToFile(QVGraphicsView::GoToFileMode::next);
    expectLoads(loads, 1, "c.png");
    QTRY_VERIFY(isFitted());
    const int scrollY = view->verticalScrollBar()->value();
    const qreal width = shownWidth();
    scroll({ 0, -12 }, Qt::ScrollBegin);
    scroll({ }, Qt::ScrollEnd);
    scroll({ 0, 12 }, Qt::ScrollBegin, Qt::ControlModifier);
    scroll({ }, Qt::ScrollEnd, Qt::ControlModifier);
    QTest::qWait(100);
    QCOMPARE(view->verticalScrollBar()->value(), scrollY);
    QCOMPARE(shownWidth(), width);
}

void GraphicsViewTests::gestureStartedDuringLoadEndsWhenImageAppears()
{
    // An image not read before loads in the background. A swipe that starts meanwhile tracks
    // the image still shown; once the new one appears, that swipe is over.
    // Two images, so a swipe that went on could move from the new one to the other.
    QDir(dir.path()).mkpath("async");
    QImage image(2400, 1600, QImage::Format_RGB32);
    image.fill(QColor(160, 90, 40));
    const QString path = dir.filePath("async/x.png");
    QVERIFY(image.save(path));
    QVERIFY(image.save(dir.filePath("async/y.png")));

    QSignalSpy loads(view, &QVGraphicsView::fileChanged);
    view->loadFile(path);
    QCOMPARE(loads.count(), 0); // still loading
    scroll({ }, Qt::ScrollBegin);
    for (int i = 0; i < 3; ++i)
        scroll({ -12, 0 }, Qt::ScrollUpdate); // 36 px, against the image still shown
    expectLoads(loads, 1, "x.png");
    QTRY_VERIFY(isFitted());
    const int scrollX = view->horizontalScrollBar()->value();
    scroll({ -12, 0 }, Qt::ScrollUpdate);
    scroll({ -12, 0 }, Qt::ScrollUpdate); // 60 px in all
    scroll({ }, Qt::ScrollEnd);
    QTest::qWait(500); // y.png too would load in the background
    expectLoads(loads, 1, "x.png");
    QCOMPARE(view->horizontalScrollBar()->value(), scrollX);
}

void GraphicsViewTests::swipeFollowsRightToLeftLayout()
{
    // In a right-to-left layout the next image lies to the left.
    view->setLayoutDirection(Qt::RightToLeft);
    QSignalSpy loads(view, &QVGraphicsView::fileChanged);
    swipe({ -12, 0 }, 8);
    expectLoads(loads, 1, "a.png");
    swipe({ 12, 0 }, 8);
    expectLoads(loads, 2, "b.png");
}

void GraphicsViewTests::mouseWheelStillZooms()
{
    const qreal width = shownWidth();
    const QPointF pos = view->viewport()->rect().center();
    QWheelEvent event(pos, view->viewport()->mapToGlobal(pos), QPoint(), QPoint(0, 120),
                      Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(view->viewport(), &event);
    QTRY_VERIFY(shownWidth() > width * 1.2);
    QCOMPARE(shownFile(), QString("b.png"));

    // A sideways mouse wheel is not a swipe either.
    QWheelEvent sideways(pos, view->viewport()->mapToGlobal(pos), QPoint(), QPoint(-120, 0),
                         Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(view->viewport(), &sideways);
    QTest::qWait(100);
    QCOMPARE(shownFile(), QString("b.png"));
}

void GraphicsViewTests::scrollZoomSettingKeepsTrackpadZooming()
{
    // "Scrolling behavior: Zoom" makes the trackpad zoom; a sideways swipe does not navigate.
    setOption("scrollzoom", 0);
    QTRY_VERIFY(isFitted());
    swipe({ -12, 0 }, 8, 10);
    QTest::qWait(100);
    QCOMPARE(shownFile(), QString("b.png"));
    QVERIFY(isFitted());

    // "Scrolling behavior: Scroll" pans with the mouse wheel and swipes with the trackpad.
    setOption("scrollzoom", 2);
    QTRY_VERIFY(isFitted());
    QSignalSpy loads(view, &QVGraphicsView::fileChanged);
    swipe({ -12, 0 }, 8, 10);
    expectLoads(loads, 1, "c.png");
}

void GraphicsViewTests::pinchStillZooms()
{
#ifdef Q_OS_MACOS
    const qreal width = shownWidth();
    const QPointF pos = view->viewport()->rect().center();
    const QPointF global = view->viewport()->mapToGlobal(pos);
    QNativeGestureEvent begin(Qt::BeginNativeGesture, trackpad, 2, pos, pos, global, 0, { });
    QApplication::sendEvent(view->viewport(), &begin);
    for (int i = 0; i < 6; ++i) {
        QNativeGestureEvent zoom(Qt::ZoomNativeGesture, trackpad, 2, pos, pos, global, 0.05, { });
        QApplication::sendEvent(view->viewport(), &zoom);
    }
    QNativeGestureEvent end(Qt::EndNativeGesture, trackpad, 2, pos, pos, global, 0, { });
    QApplication::sendEvent(view->viewport(), &end);
    // Six steps of 5 %; Qt's pinch recognizer used to apply the last step once more on release.
    QTRY_VERIFY2(qAbs(shownWidth() / width - qPow(1.05, 6)) < 0.005,
                 qPrintable(QString::number(shownWidth() / width)));
#else
    QSKIP("Native pinch gestures come from the macOS trackpad");
#endif
}

void GraphicsViewTests::smartZoomTogglesFitAndOriginal()
{
    const QPointF centre = view->viewport()->rect().center();
    smartZoomAt(centre);
    QTRY_VERIFY(isOriginalSize());

    smartZoomAt(centre);
    QTRY_VERIFY(isFitted());

    smartZoomAt(centre);
    QTRY_VERIFY(isOriginalSize());
}

void GraphicsViewTests::smartZoomKeepsTappedSpot()
{
    const QPointF tap(view->viewport()->width() * 0.25, view->viewport()->height() * 0.3);
    const QPointF before = imageFractionAt(tap);
    smartZoomAt(tap);
    QTRY_VERIFY(isOriginalSize());
    const QPointF after = imageFractionAt(tap);
    // Within 2 image pixels
    QVERIFY2(qAbs(after.x() - before.x()) * 2400 <= 2 && qAbs(after.y() - before.y()) * 1600 <= 2,
             qPrintable(QString("before %1,%2 after %3,%4")
                                .arg(before.x())
                                .arg(before.y())
                                .arg(after.x())
                                .arg(after.y())));
}

void GraphicsViewTests::smartZoomUsesGlobalPosition()
{
    // In full screen with details shown, a label sits above the view, so window and viewport
    // coordinates differ.
    const QPointF tap(view->viewport()->width() * 0.25, view->viewport()->height() * 0.3);
    const QPointF before = imageFractionAt(tap);
    smartZoomAt(tap, QPointF(0, 40));
    QTRY_VERIFY(isOriginalSize());
    const QPointF after = imageFractionAt(tap);
    QVERIFY(qAbs(after.x() - before.x()) * 2400 <= 2 && qAbs(after.y() - before.y()) * 1600 <= 2);
}

void GraphicsViewTests::smartZoomKeepsMirroring()
{
    // Mirror as MainWindow::mirror does; the tapped spot stays and the image stays mirrored.
    view->scale(-1, 1);
    view->resetScale();
    QTRY_VERIFY(isFitted());
    const QPointF tap(view->viewport()->width() * 0.25, view->viewport()->height() * 0.3);
    const QPointF before = imageFractionAt(tap);
    smartZoomAt(tap);
    QTRY_VERIFY(isOriginalSize());
    QVERIFY(view->transform().m11() < 0);
    const QPointF after = imageFractionAt(tap);
    QVERIFY(qAbs(after.x() - before.x()) * 2400 <= 2 && qAbs(after.y() - before.y()) * 1600 <= 2);

    smartZoomAt(tap);
    QTRY_VERIFY(isFitted());
    QVERIFY(view->transform().m11() < 0);
}

void GraphicsViewTests::smartZoomRightAfterFitKeepsOriginalPixels()
{
    // Fitting starts a short timer that rescales the pixmap for the fitted size. A smart zoom
    // before it fires must still show the original pixels, not a resampled copy.
    view->resetScale();
    smartZoomAt(view->viewport()->rect().center());
    QTRY_VERIFY(isOriginalSize());
    QTest::qWait(200);
    QCOMPARE(pixmapItem()->pixmap().size(), QSize(2400, 1600));
    QVERIFY(isOriginalSize());
}

void GraphicsViewTests::smartZoomWithoutCursorZoomCenters()
{
    setOption("cursorzoom", false);
    QTRY_VERIFY(isFitted());
    const QPointF centre = view->viewport()->rect().center();
    smartZoomAt(QPointF(view->viewport()->width() * 0.25, view->viewport()->height() * 0.3));
    QTRY_VERIFY(isOriginalSize());
    const QPointF middle = imageFractionAt(centre);
    QVERIFY(qAbs(middle.x() - 0.5) * 2400 <= 2);
}

void GraphicsViewTests::smartZoomFromZoomedReturnsToFit()
{
    view->zoomIn();
    view->zoomIn();
    QVERIFY(!isFitted());
    smartZoomAt(view->viewport()->rect().center());
    QTRY_VERIFY(isFitted());
}

int main(int argc, char *argv[])
{
    // Settings of their own, so the tests neither read nor change the user's qView settings
    QCoreApplication::setOrganizationName("qView-tests");
    QCoreApplication::setApplicationName("graphicsviewtests");
    QVApplication app(argc, argv);
    GraphicsViewTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "tst_graphicsviewtests.moc"
