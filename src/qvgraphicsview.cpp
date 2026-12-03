#include "qvgraphicsview.h"
#include "qvapplication.h"
#include "qvinfodialog.h"
#include "qvcocoafunctions.h"
#include "settingsmanager.h"
#include <QRandomGenerator>
#include <QWheelEvent>
#include <QGraphicsPixmapItem>
#include <QGraphicsScene>
#include <QSettings>
#include <QMessageBox>
#include <QMovie>
#include <QtMath>
#include <QGestureEvent>
#include <QScrollBar>

QVGraphicsView::QVGraphicsView(QWidget *parent) : QGraphicsView(parent)
{
    // GraphicsView setup
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setDragMode(QGraphicsView::ScrollHandDrag);
    setFrameShape(QFrame::NoFrame);
    setTransformationAnchor(QGraphicsView::NoAnchor);
    viewport()->setAutoFillBackground(false);

#ifndef Q_OS_MACOS
    // part of a pathetic attempt at gesture support
    grabGesture(Qt::PinchGesture);
#else
    // macOS delivers trackpad pinches and smart zoom as native gesture events, handled in
    // event(). Qt's pinch recognizer would swallow both and turn a smart zoom into a 1.7x zoom.
#endif

    // Scene setup
    auto *scene = new QGraphicsScene(-1000000.0, -1000000.0, 2000000.0, 2000000.0, this);
    setScene(scene);

    // Initialize other variables
    currentScale = 1.0;
    scaledSize = QSize();
    isOriginalSize = false;
    lastZoomEventPos = QPoint(-1, -1);
    lastZoomRoundingError = QPointF();
    lastScrollRoundingError = QPointF();
    swipeState = SwipeState::panning;
    swipeAngleDelta = QPoint();
    swipeBeginPending = false;
    swipeBeginAngleDelta = QPoint();
    swipeBeginPos = QPoint();
    swipeBeginModifiers = Qt::NoModifier;
    swipeBeginScrollPans = true;
    swipeBeginTimestamp = 0;
    mousePressButton = Qt::MouseButton::NoButton;
    mousePressModifiers = Qt::KeyboardModifier::NoModifier;
    mousePressPosition = QPoint();

    zoomBasisScaleFactor = 1.0;

    connect(&imageCore, &QVImageCore::animatedFrameChanged, this,
            &QVGraphicsView::animatedFrameChanged);
    connect(&imageCore, &QVImageCore::fileChanged, this, &QVGraphicsView::postLoad);
    connect(&imageCore, &QVImageCore::updateLoadedPixmapItem, this,
            &QVGraphicsView::updateLoadedPixmapItem);
    connect(&imageCore, &QVImageCore::loadedPixmapRecolored, this,
            &QVGraphicsView::loadedPixmapRecolored);

    loadingIndicator = new QVLoadingIndicator(this);
    connect(&imageCore, &QVImageCore::loadingChanged, this, [this]() {
        loadingIndicator->setLoading(imageCore.isLoading());
        emit navigationTargetChanged();
    });

    // Should replace the other timer eventually
    expensiveScaleTimerNew = new QTimer(this);
    expensiveScaleTimerNew->setSingleShot(true);
    expensiveScaleTimerNew->setInterval(50);
    connect(expensiveScaleTimerNew, &QTimer::timeout, this, [this] { scaleExpensively(); });

    loadedPixmapItem = new QGraphicsPixmapItem();
    scene->addItem(loadedPixmapItem);

    // Connect to settings signal
    connect(&qvApp->getSettingsManager(), &SettingsManager::settingsUpdated, this,
            &QVGraphicsView::settingsUpdated);
    settingsUpdated();
}

// Events

void QVGraphicsView::resizeEvent(QResizeEvent *event)
{
    QGraphicsView::resizeEvent(event);
    if (!isOriginalSize)
        resetScale();
    else
        centerOn(loadedPixmapItem);
    placeLoadingIndicator();
    emit contentRectChanged();
}

void QVGraphicsView::dropEvent(QDropEvent *event)
{
    QGraphicsView::dropEvent(event);
    loadMimeData(event->mimeData());
}

void QVGraphicsView::dragEnterEvent(QDragEnterEvent *event)
{
    QGraphicsView::dragEnterEvent(event);
    if (event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
    }
}

void QVGraphicsView::dragMoveEvent(QDragMoveEvent *event)
{
    QGraphicsView::dragMoveEvent(event);
    event->acceptProposedAction();
}

void QVGraphicsView::dragLeaveEvent(QDragLeaveEvent *event)
{
    QGraphicsView::dragLeaveEvent(event);
    event->accept();
}

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
void QVGraphicsView::enterEvent(QEvent *event)
#else
void QVGraphicsView::enterEvent(QEnterEvent *event)
#endif
{
    QGraphicsView::enterEvent(event);
    viewport()->setCursor(Qt::ArrowCursor);
}

void QVGraphicsView::mousePressEvent(QMouseEvent *event)
{
    const auto startWindowMove = [this, event]() {
#ifdef COCOA_LOADED
        return QVCocoaFunctions::startSystemMove(window());
#else
#  if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
        return window()->windowHandle()->startSystemMove();
#  else
        Q_UNUSED(event)
        return false;
#  endif
#endif
    };

    const auto startFallbackWindowMove = [this, event]() {
        mousePressButton = event->button();
        mousePressModifiers = event->modifiers();
        mousePressPosition = event->pos();
    };

    // Check for Ctrl/Cmd drag
    if (event->button() == Qt::LeftButton && event->modifiers().testFlag(Qt::ControlModifier)
        && qvApp->getSettingsManager().getBool(SettingsManager::Setting::CtrlDragWindow)) {
        const auto windowState = window()->windowState();
        if (!windowState.testFlag(Qt::WindowFullScreen)
            && !windowState.testFlag(Qt::WindowMaximized)) {
            if (!startWindowMove()) {
                startFallbackWindowMove();
            }
            return;
        }
    }

    // Check for titlebar region drag
    if (event->button() == Qt::LeftButton) {
        const auto windowState = window()->windowState();
        if (!windowState.testFlag(Qt::WindowFullScreen)
            && !windowState.testFlag(Qt::WindowMaximized)) {
#ifdef COCOA_LOADED
            // Check if click is in titlebar region
            int titlebarHeight = QVCocoaFunctions::getTitlebarHeight(window()->windowHandle());
            if (event->pos().y() <= titlebarHeight) {
                if (!startWindowMove()) {
                    startFallbackWindowMove();
                }
                return;
            }
#endif
        }
    }

    QGraphicsView::mousePressEvent(event);
}

void QVGraphicsView::mouseMoveEvent(QMouseEvent *event)
{
    if (mousePressButton == Qt::LeftButton) {
        if (mousePressModifiers.testFlag(Qt::ControlModifier)
            && !event->modifiers().testFlag(Qt::ControlModifier)) {
            mousePressButton = Qt::NoButton;
            mousePressModifiers = Qt::NoModifier;
            QGraphicsView::mouseMoveEvent(event);
            return;
        }

        const QPoint delta = event->pos() - mousePressPosition;
        window()->move(window()->pos() + delta);
        return;
    }

    QGraphicsView::mouseMoveEvent(event);
}

void QVGraphicsView::mouseReleaseEvent(QMouseEvent *event)
{
    mousePressButton = Qt::NoButton;
    mousePressModifiers = Qt::NoModifier;
    QGraphicsView::mouseReleaseEvent(event);
    viewport()->setCursor(Qt::ArrowCursor);
}

bool QVGraphicsView::event(QEvent *event)
{
    // this is for touchpad pinch gestures
    if (event->type() == QEvent::Gesture) {
        auto *gestureEvent = static_cast<QGestureEvent *>(event);
        if (QGesture *pinch = gestureEvent->gesture(Qt::PinchGesture)) {
            auto *pinchGesture = static_cast<QPinchGesture *>(pinch);
            QPinchGesture::ChangeFlags changeFlags = pinchGesture->changeFlags();

            if (changeFlags & QPinchGesture::ScaleFactorChanged) {
                const QPoint hotPoint = mapFromGlobal(pinchGesture->hotSpot().toPoint());
                zoom(pinchGesture->scaleFactor(), hotPoint);
            }

            // Fun rotation stuff maybe later
            //            if (changeFlags & QPinchGesture::RotationAngleChanged) {
            //                qreal rotationDelta = pinchGesture->rotationAngle() -
            //                pinchGesture->lastRotationAngle(); rotate(rotationDelta);
            //                centerOn(loadedPixmapItem);
            //            }
            return true;
        }
    } else if (event->type() == QEvent::NativeGesture) {
        auto *nativeEvent = static_cast<QNativeGestureEvent *>(event);
        // Qt hands native gestures on with positions in window coordinates, so map the global one.
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
        const QPoint eventPos = viewport()->mapFromGlobal(nativeEvent->globalPosition()).toPoint();
#else
        const QPoint eventPos = viewport()->mapFromGlobal(nativeEvent->globalPos());
#endif
        if (nativeEvent->gestureType() == Qt::ZoomNativeGesture) {
            zoom(nativeEvent->value() + 1, eventPos);
            return true;
        }
        if (nativeEvent->gestureType() == Qt::SmartZoomNativeGesture) {
            // Two-finger double tap. Qt's value alternates per tap across the whole app, so
            // the view's own state decides the direction.
            smartZoom(eventPos);
            return true;
        }
    }
    return QGraphicsView::event(event);
}

void QVGraphicsView::wheelEvent(QWheelEvent *event)
{
#if (QT_VERSION >= QT_VERSION_CHECK(5, 14, 0))
    const QPoint eventPos = event->position().toPoint();
#else
    const QPoint eventPos = event->pos();
#endif

    const bool modifierPressed = event->modifiers().testFlag(Qt::ControlModifier);
    bool dontZoom = qvGetSettingInt(ScrollZoom) == 2;
    if (modifierPressed) {
        dontZoom = !dontZoom;
    }

    bool touchDeviceDetected = false;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    // Auto-detect touchpad
    touchDeviceDetected = event->device()->type() == QInputDevice::DeviceType::TouchPad
            || event->device()->type() == QInputDevice::DeviceType::TouchScreen;
    // Real touchpads are likely to exhibit these characteristics in empirical testing
    touchDeviceDetected = touchDeviceDetected && event->phase() != Qt::NoScrollPhase;
    if (touchDeviceDetected && qvGetSettingInt(ScrollZoom) == 1) {
        // If this is a touch device, override setting
        dontZoom = !modifierPressed;
    }
#endif

#ifdef Q_OS_MACOS
    // Cocoa begins every trackpad scroll sequence with ScrollBegin, which swipes rely on
    if (touchDeviceDetected && handleTrackpadSwipe(event, dontZoom))
        return;
#endif

    if (dontZoom) {
        scrollByAngleDelta(event->angleDelta(), event->modifiers());
        return;
    }

    zoomByAngleDelta(event->angleDelta().y(), eventPos,
                     qvGetSettingBool(FractionalZoom) || touchDeviceDetected);
}

void QVGraphicsView::zoomByAngleDelta(int yDelta, const QPoint &pos, bool fractional)
{
    const qreal yScale = 120.0;

    if (yDelta == 0)
        return;

    const qreal zoomAmountPerWheelClick = qvGetSettingInt(ScaleFactor) / 100.0;
    qreal zoomFactor = zoomAmountPerWheelClick;
    if (fractional) {
        const qreal fractionalWheelClicks = qFabs(yDelta) / yScale;
        zoomFactor *= fractionalWheelClicks;
    }
    zoomFactor += 1.0;

    if (yDelta < 0)
        zoomFactor = qPow(zoomFactor, -1);

    zoom(zoomFactor, pos);
}

void QVGraphicsView::scrollByAngleDelta(const QPoint &angleDelta, Qt::KeyboardModifiers modifiers)
{
    qreal scrollX = angleDelta.x() * (isRightToLeft() ? 1 : -1) / SCROLL_DIVISOR;
    qreal scrollY = angleDelta.y() * -1 / SCROLL_DIVISOR;

    if (modifiers & Qt::ShiftModifier)
        std::swap(scrollX, scrollY);

    QPointF targetScrollDelta = QPointF(scrollX, scrollY) - lastScrollRoundingError;
    QPoint roundedScrollDelta = targetScrollDelta.toPoint();

    horizontalScrollBar()->setValue(horizontalScrollBar()->value() + roundedScrollDelta.x());
    verticalScrollBar()->setValue(verticalScrollBar()->value() + roundedScrollDelta.y());

    lastScrollRoundingError = roundedScrollDelta - targetScrollDelta;
}

bool QVGraphicsView::handleTrackpadSwipe(const QWheelEvent *event, bool scrollPans)
{
    // A swipe needs plain scrolling that pans. Qt updates the modifiers while the fingers move
    // and keeps the last ones for the momentum.
    const Qt::KeyboardModifiers otherModifiers =
            Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier;
    const Qt::KeyboardModifiers modifiers = event->modifiers() & otherModifiers;
    const bool plainPan = scrollPans && !modifiers;

    // Settles the held begin: momentum continues the current gesture, anything else starts a
    // new one with the begin's keys. Its movement counts toward a swipe in a plain swipe, is
    // dropped in a gesture that is over, and otherwise pans or zooms as its keys asked.
    const auto resolveHeldBegin = [this](bool continuesGesture) {
        swipeBeginPending = false;
        const bool beganPlain = swipeBeginScrollPans && !swipeBeginModifiers;
        if (!continuesGesture) {
            // It can become a swipe only where a sideways pan has nothing to show: the image
            // fits the view horizontally. A zoomed-in image pans as before.
            swipeState = beganPlain && imageFitsViewHorizontally() ? SwipeState::tracking
                                                                   : SwipeState::panning;
            swipeAngleDelta = QPoint();
        }
        if (swipeState == SwipeState::finished)
            return;
        if (swipeState == SwipeState::tracking && beganPlain)
            swipeAngleDelta += swipeBeginAngleDelta;
        else if (swipeBeginScrollPans)
            scrollByAngleDelta(swipeBeginAngleDelta, swipeBeginModifiers);
        else
            zoomByAngleDelta(swipeBeginAngleDelta.y(), swipeBeginPos, true);
    };

    if (event->phase() == Qt::ScrollBegin) {
        // Qt sends a diagonal begin as two events at the same time; any other begin still held
        // is from a sequence that never finished, and becomes a gesture of its own.
        if (swipeBeginPending && event->timestamp() == swipeBeginTimestamp
            && modifiers == swipeBeginModifiers && scrollPans == swipeBeginScrollPans) {
            swipeBeginAngleDelta += event->angleDelta();
            return true;
        }
        if (swipeBeginPending)
            resolveHeldBegin(false);

        // A begin is fingers touching down, or momentum that Qt begins anew when it starts after
        // the fingers' sequence has ended; only the next event tells which. When both would
        // scroll the same ordinary way, scroll now. Otherwise (a swipe or a finished gesture
        // could go on, or a plain touch could start a swipe) hold the begin until then.
        const bool startsSwipe = plainPan && imageFitsViewHorizontally();
        if (swipeState == SwipeState::panning && !startsSwipe)
            return false;
        swipeBeginPending = true;
        swipeBeginAngleDelta = event->angleDelta();
#if (QT_VERSION >= QT_VERSION_CHECK(5, 14, 0))
        swipeBeginPos = event->position().toPoint();
#else
        swipeBeginPos = event->pos();
#endif
        swipeBeginModifiers = modifiers;
        swipeBeginScrollPans = scrollPans;
        swipeBeginTimestamp = event->timestamp();
        return true;
    }

    if (swipeBeginPending && swipeState == SwipeState::finished
        && event->phase() == Qt::ScrollEnd) {
        // Right after a gesture is over, a begin and an end may be its momentum starting late and
        // stopping at once: drop it. (A touch that lifts after one packet barely moved.)
        swipeBeginPending = false;
        return true;
    }
    if (swipeBeginPending)
        resolveHeldBegin(event->phase() == Qt::ScrollMomentum);

    switch (swipeState) {
    case SwipeState::panning:
        return false;
    case SwipeState::finished:
        // The rest of a gesture that is over, momentum included, does nothing.
        return true;
    case SwipeState::tracking:
        break;
    }

    if (!plainPan || !imageFitsViewHorizontally()) {
        // A modifier pressed part-way, or the image zoomed past the view's width meanwhile: the
        // movement held back so far was a plain pan, so pan by it; from here on the scroll does
        // what it did before.
        swipeState = SwipeState::panning;
        scrollByAngleDelta(swipeAngleDelta, Qt::NoModifier);
        return false;
    }

    swipeAngleDelta += event->angleDelta();
    const QPointF distance = QPointF(swipeAngleDelta) / SCROLL_DIVISOR;
    const bool mostlyVertical = qAbs(distance.x()) <= qAbs(distance.y());
    // The direction shows after a few pixels. A scroll that ends sooner and is not sideways is a
    // small pan; a sideways one does nothing, like any swipe too short to move.
    const bool endsUndecided = event->phase() == Qt::ScrollEnd && !swipeAngleDelta.isNull();
    if (distance.manhattanLength() < SWIPE_DIRECTION_DISTANCE && !(endsUndecided && mostlyVertical))
        return true;

    if (mostlyVertical) {
        // Mostly vertical so far: an ordinary pan, including the movement held back so far.
        swipeState = SwipeState::panning;
        scrollByAngleDelta(swipeAngleDelta, event->modifiers());
        return true;
    }

    if (qAbs(distance.x()) < SWIPE_NAVIGATION_DISTANCE)
        return true;

    // Scrolling toward the right reveals what lies to the right of this image: the next one, or
    // the previous one in a right-to-left layout. macOS has already applied the user's scroll
    // direction to the deltas, so a swipe goes the way a pan of a zoomed-in image would.
    const bool towardRight = distance.x() < 0;
    swipeState = SwipeState::finished;
    goToFile(towardRight != isRightToLeft() ? GoToFileMode::next : GoToFileMode::previous);
    return true;
}

bool QVGraphicsView::imageFitsViewHorizontally() const
{
    if (!getCurrentFileDetails().isPixmapLoaded)
        return false;

    const QRectF shownRect = transform().mapRect(loadedPixmapItem->sceneBoundingRect());
    // A fitted image overhangs the photo area by the (negative) margin on each side.
    return shownRect.width() <= contentRect().width() - 2 * MARGIN + 1;
}

void QVGraphicsView::smartZoom(const QPoint &pos)
{
    if (!getCurrentFileDetails().isPixmapLoaded)
        return;

    // Zoomed in or out, or at original size: back to the fitted view.
    if (isOriginalSize || !qFuzzyCompare(currentScale, 1.0)) {
        resetScale();
        return;
    }

    // Fitted: show the original size. Original size swaps in the unscaled pixmap, so remember
    // the tapped spot as a fraction of the image (a tap beside the image takes the nearest edge).
    const QRectF fittedRect = loadedPixmapItem->boundingRect();
    const QPointF tapped = loadedPixmapItem->mapFromScene(mapToScene(pos));
    const QPointF fraction(qBound(0.0, tapped.x() / fittedRect.width(), 1.0),
                           qBound(0.0, tapped.y() / fittedRect.height(), 1.0));

    originalSize();

    if (!qvGetSettingBool(CursorZoom))
        return;

    // Keep that spot under the fingers, as zooming toward the cursor does.
    const QRectF originalRect = loadedPixmapItem->boundingRect();
    const QPointF scenePos = loadedPixmapItem->mapToScene(
            QPointF(fraction.x() * originalRect.width(), fraction.y() * originalRect.height()));
    const QPointF move = mapFromScene(scenePos) - pos;
    horizontalScrollBar()->setValue(horizontalScrollBar()->value()
                                    + (move.x() * (isRightToLeft() ? -1 : 1)));
    verticalScrollBar()->setValue(verticalScrollBar()->value() + move.y());
}

// Functions

QMimeData *QVGraphicsView::getMimeData() const
{
    auto *mimeData = new QMimeData();
    if (!getCurrentFileDetails().isPixmapLoaded)
        return mimeData;

    mimeData->setUrls(
            { QUrl::fromLocalFile(imageCore.getCurrentFileDetails().fileInfo.absoluteFilePath()) });
    mimeData->setImageData(imageCore.getLoadedPixmap().toImage());
    return mimeData;
}

void QVGraphicsView::loadMimeData(const QMimeData *mimeData)
{
    if (mimeData == nullptr)
        return;

    if (!mimeData->hasUrls())
        return;

    const QList<QUrl> urlList = mimeData->urls();

    bool first = true;
    for (const auto &url : urlList) {
        if (first) {
            loadFile(url.toString());
            emit cancelSlideshow();
            first = false;
            continue;
        }
        QVApplication::openFile(url.toString());
    }
}

void QVGraphicsView::loadFile(const QString &fileName)
{
    endTrackpadGesture();
    imageCore.loadFile(fileName);
}

void QVGraphicsView::endTrackpadGesture()
{
    // Opening a file, and the new image appearing (an image not read before loads in the
    // background), end the trackpad gesture under way or whose momentum may still come (a
    // swipe's own move has already ended it): the rest of it does nothing to the new image.
    // The next touch starts afresh.
    swipeState = SwipeState::finished;
    swipeBeginPending = false;
}

void QVGraphicsView::reloadFile()
{
    // The photo shown, or the file that couldn't be opened (it may have been mended since)
    const auto &fileDetails = getCurrentFileDetails();
    if (!fileDetails.isPixmapLoaded
        && !(fileDetails.errorData.hasError && !fileDetails.fileInfo.filePath().isEmpty()))
        return;

    // For the latter, the file its read tried: the path, or the file found by adding an extension
    const QString &triedPath = fileDetails.errorData.sourceFilePath;
    imageCore.loadFile(fileDetails.errorData.hasError && !triedPath.isEmpty()
                               ? triedPath
                               : fileDetails.fileInfo.absoluteFilePath(),
                       true);
}

void QVGraphicsView::postLoad()
{
    endTrackpadGesture();
    updateLoadedPixmapItem();
    qvApp->getActionManager().addFileToRecentsList(getCurrentFileDetails().fileInfo);

    emit fileChanged();
}

void QVGraphicsView::zoomIn(const QPoint &pos)
{
    zoom(qvGetSettingInt(ScaleFactor) / 100.0 + 1, pos);
}

void QVGraphicsView::zoomOut(const QPoint &pos)
{
    zoom(qPow(qvGetSettingInt(ScaleFactor) / 100.0 + 1, -1), pos);
}

void QVGraphicsView::zoom(qreal scaleFactor, const QPoint &pos)
{
    // don't zoom too far out, dude
    currentScale *= scaleFactor;
    if (currentScale >= 500 || currentScale <= 0.01) {
        currentScale *= qPow(scaleFactor, -1);
        return;
    }

    updateFilteringMode();

    if (pos != lastZoomEventPos) {
        lastZoomEventPos = pos;
        lastZoomRoundingError = QPointF();
    }
    const QPointF scenePos = mapToScene(pos) - lastZoomRoundingError;

    zoomBasisScaleFactor *= scaleFactor;
    setTransform(QTransform(zoomBasis).scale(zoomBasisScaleFactor, zoomBasisScaleFactor));
    absoluteTransform.scale(scaleFactor, scaleFactor);

    // If we are zooming in, we have a point to zoom towards, the mouse is on top of the viewport,
    // and cursor zooming is enabled
    if (currentScale > 1.00001 && pos != QPoint(-1, -1) && underMouse()
        && qvGetSettingBool(CursorZoom)) {
        const QPointF p1mouse = mapFromScene(scenePos);
        const QPointF move = p1mouse - pos;
        horizontalScrollBar()->setValue(horizontalScrollBar()->value()
                                        + (move.x() * (isRightToLeft() ? -1 : 1)));
        verticalScrollBar()->setValue(verticalScrollBar()->value() + move.y());
        lastZoomRoundingError = mapToScene(pos) - scenePos;
    } else {
        centerOn(loadedPixmapItem);
    }

    if (qvGetSettingBool(ScalingEnabled) && !isOriginalSize) {
        expensiveScaleTimerNew->start();
    }
}

void QVGraphicsView::scaleExpensively()
{
    // Determine if mirrored or flipped
    bool mirrored = false;
    if (transform().m11() < 0)
        mirrored = true;

    bool flipped = false;
    if (transform().m22() < 0)
        flipped = true;

    // If we are above maximum scaling size
    if ((currentScale >= MAX_EXPENSIVE_SCALING_SIZE)
        || (!qvGetSettingBool(ScalingTwoEnabled) && currentScale > 1.00001)) {
        // Return to original size
        makeUnscaled();
        return;
    }

    // Map size of the original pixmap to the scale acquired in fitting with modification from
    // zooming percentage
    const QRectF mappedRect =
            absoluteTransform.mapRect(QRectF({}, getCurrentFileDetails().loadedPixmapSize));
    const QSizeF mappedPixmapSize = mappedRect.size() * devicePixelRatioF();

    // Undo mirror/flip before new transform
    if (mirrored)
        scale(-1, 1);

    if (flipped)
        scale(1, -1);

    // Set image to scaled version
    loadedPixmapItem->setPixmap(imageCore.scaleExpensively(mappedPixmapSize));

    // Reset transformation
    setTransform(
            QTransform::fromScale(qPow(devicePixelRatioF(), -1), qPow(devicePixelRatioF(), -1)));

    // Redo mirror/flip after new transform
    if (mirrored)
        scale(-1, 1);

    if (flipped)
        scale(1, -1);

    // Set zoombasis
    zoomBasis = transform();
    zoomBasisScaleFactor = 1.0;
}

void QVGraphicsView::makeUnscaled()
{
    // Determine if mirrored or flipped
    bool mirrored = false;
    if (transform().m11() < 0)
        mirrored = true;

    bool flipped = false;
    if (transform().m22() < 0)
        flipped = true;

    // Return to original size
    if (getCurrentFileDetails().isMovieLoaded)
        loadedPixmapItem->setPixmap(
                imageCore.matchCurrentRotation(imageCore.getCurrentFramePixmap()));
    else
        loadedPixmapItem->setPixmap(getLoadedPixmap());

    setTransform(absoluteTransform);

    // Redo mirror/flip after new transform
    if (mirrored)
        scale(-1, 1);

    if (flipped)
        scale(1, -1);

    // Reset transformation
    zoomBasis = transform();
    zoomBasisScaleFactor = 1.0;
}

void QVGraphicsView::updateFilteringMode()
{
    const bool exceededSmoothScaleLimit = currentScale >= MAX_FILTERING_SIZE;
    loadedPixmapItem->setTransformationMode(!exceededSmoothScaleLimit
                                                            && qvGetSettingBool(FilteringEnabled)
                                                    ? Qt::SmoothTransformation
                                                    : Qt::FastTransformation);
}

void QVGraphicsView::animatedFrameChanged(QRect rect)
{
    Q_UNUSED(rect)

    // In Original Size a frame is shown as it is, like the still image
    if (qvGetSettingBool(ScalingEnabled) && !isOriginalSize) {
        scaleExpensively();
    } else {
        loadedPixmapItem->setPixmap(
                imageCore.matchCurrentRotation(imageCore.getCurrentFramePixmap()));
    }
}

void QVGraphicsView::loadedPixmapRecolored()
{
    // A rescale is already pending (zooming or pinching): it will use the converted pixels, and
    // rescaling now would move the image under the fingers
    if (expensiveScaleTimerNew->isActive())
        return;

    // Swap in the converted pixels without touching zoom, scroll position or rotation; an
    // animation takes the same path as its next frame will
    if (getCurrentFileDetails().isMovieLoaded)
        animatedFrameChanged({});
    else if (qvGetSettingBool(ScalingEnabled) && !isOriginalSize)
        scaleExpensively();
    else
        loadedPixmapItem->setPixmap(getLoadedPixmap());
}

void QVGraphicsView::handleDisplayChange()
{
    imageCore.handleDisplayChange();
}

void QVGraphicsView::setContentInsets(const QMargins &newInsets)
{
    if (newInsets == photoInsets)
        return;
    photoInsets = newInsets;

    // Fit the photo to the new area, or keep the original size centred in it
    if (!isOriginalSize)
        resetScale();
    else if (getCurrentFileDetails().isPixmapLoaded)
        centerOn(loadedPixmapItem);
    placeLoadingIndicator();
    emit contentRectChanged();
}

QRect QVGraphicsView::contentRect() const
{
    const QRect area = viewport()->geometry().marginsRemoved(photoInsets);
    return QRect(area.topLeft(), area.size().expandedTo(QSize(0, 0)));
}

void QVGraphicsView::setLoadingIndicatorPlacement(int bottom, bool heldBack)
{
    // Held back first, so it doesn't show for a moment where there is no room
    loadingIndicator->setHeldBack(heldBack);
    if (hasLoadingIndicatorBottom && bottom == loadingIndicatorBottom)
        return;
    hasLoadingIndicatorBottom = true;
    loadingIndicatorBottom = bottom;
    placeLoadingIndicator();
}

bool QVGraphicsView::hasPhotoArea() const
{
#ifdef COCOA_LOADED
    const int obscuredHeight = QVCocoaFunctions::getObscuredHeight(window()->windowHandle());
#else
    const int obscuredHeight = 0;
#endif
    const QRect area = contentRect();
    return area.width() >= 1 && area.height() - obscuredHeight >= 1;
}

void QVGraphicsView::placeLoadingIndicator()
{
    const QRect area = contentRect();
    loadingIndicator->setPlacement(area,
                                   hasLoadingIndicatorBottom ? loadingIndicatorBottom
                                                             : area.top() + area.height()
                                                   - QVLoadingIndicator::BOTTOM_MARGIN);
}

void QVGraphicsView::updateLoadedPixmapItem()
{
    // set pixmap and offset
    loadedPixmapItem->setPixmap(getLoadedPixmap());
    scaledSize = loadedPixmapItem->boundingRect().size().toSize();

    resetScale();

    emit updatedLoadedPixmapItem();
}

void QVGraphicsView::resetScale()
{
    if (!getCurrentFileDetails().isPixmapLoaded || !hasPhotoArea())
        return;

    fitInViewMarginless(loadedPixmapItem);

    if (qvGetSettingBool(ScalingEnabled))
        expensiveScaleTimerNew->start();
}

void QVGraphicsView::originalSize()
{
    // Mirroring and flipping live in the view transform; keep them
    const bool mirrored = transform().m11() < 0;
    const bool flipped = transform().m22() < 0;
    const QTransform orientation = QTransform::fromScale(mirrored ? -1 : 1, flipped ? -1 : 1);

    if (isOriginalSize) {
        // If we are at the actual original size
        if (transform() == orientation) {
            resetScale(); // back to normal mode
            return;
        }
    }
    // A pending rescale for the fitted view would resample the original pixels
    expensiveScaleTimerNew->stop();
    makeUnscaled();

    setTransform(orientation);
    centerOn(loadedPixmapItem);

    zoomBasis = transform();
    zoomBasisScaleFactor = 1.0;
    absoluteTransform = QTransform();

    isOriginalSize = true;
}

void QVGraphicsView::goToFile(const GoToFileMode &mode, int index)
{
    bool shouldRetryFolderInfoUpdate = false;

    // Update folder info only after a little idle time as an optimization for when
    // the user is rapidly navigating through files.
    if (!getCurrentFileDetails().timeSinceLoaded.isValid()
        || getCurrentFileDetails().timeSinceLoaded.hasExpired(3000)) {
        // Make sure the file still exists because if it disappears from the file listing we'll lose
        // track of our index within the folder. Use the static 'exists' method to avoid caching.
        // If we skip updating now, flag it for retry later once we locate a new file.
        if (QFile::exists(getCurrentFileDetails().fileInfo.absoluteFilePath()))
            imageCore.updateFolderInfo();
        else
            shouldRetryFolderInfoUpdate = true;
    }

    const auto &fileList = getCurrentFileDetails().folderFileInfoList;
    if (fileList.isEmpty())
        return;

    // Count from the file still loading, if any, so repeated presses add up to their final
    // position instead of being lost while a slow (e.g. cloud) file loads.
    int newIndex = imageCore.getNavigationTargetIndex();
    // The file on its way isn't in this list: it is from another folder, or is a folder to open,
    // whose files are known once it loads (opening a folder shows its first file), or it left
    // this folder (e.g. renamed) since the list was read. Only moves that don't count from it can
    // go ahead, and only for a file in this folder.
    if (newIndex == -1 && imageCore.isLoading()) {
        const bool countsFromTarget = mode == GoToFileMode::previous || mode == GoToFileMode::next
                || mode == GoToFileMode::random;
        const QFileInfo target(imageCore.getNavigationTargetPath());
        const QString listFolder = QFileInfo(fileList.first().absoluteFilePath).absolutePath();
        if (countsFromTarget || target.isDir()
            || !QVImageCore::isSameFilePath(target.absolutePath(), listFolder))
            return;
    }
    // The file shown isn't in the list (it is gone, or isn't a kind the folder lists): Previous
    // and Next go to the files either side of where it would be in the list's order
    const int insertionIndex = unlistedInsertionIndex();
    const bool isLooping = qvGetSettingBool(LoopFoldersEnabled);
    int searchDirection = 0;

    switch (mode) {
    case GoToFileMode::constant: {
        newIndex = index;
        break;
    }
    case GoToFileMode::first: {
        newIndex = 0;
        searchDirection = 1;
        break;
    }
    case GoToFileMode::previous: {
        if (insertionIndex >= 0) {
            newIndex = insertionIndex - 1;
            if (newIndex < 0 && !isLooping) {
                emit cancelSlideshow();
                return;
            }
            if (newIndex < 0)
                newIndex = fileList.size() - 1;
        } else if (newIndex == 0) {
            if (qvGetSettingBool(LoopFoldersEnabled))
                newIndex = fileList.size() - 1;
            else
                emit cancelSlideshow();
        } else
            newIndex--;
        searchDirection = -1;
        break;
    }
    case GoToFileMode::next: {
        if (insertionIndex >= 0) {
            newIndex = insertionIndex;
            if (newIndex >= fileList.size() && !isLooping) {
                emit cancelSlideshow();
                return;
            }
            if (newIndex >= fileList.size())
                newIndex = 0;
        } else if (fileList.size() - 1 == newIndex) {
            if (qvGetSettingBool(LoopFoldersEnabled))
                newIndex = 0;
            else
                emit cancelSlideshow();
        } else
            newIndex++;
        searchDirection = 1;
        break;
    }
    case GoToFileMode::last: {
        newIndex = fileList.size() - 1;
        searchDirection = -1;
        break;
    }
    case GoToFileMode::random: {
        if (fileList.size() > 1) {
            int randomIndex;
            do {
                randomIndex = QRandomGenerator::global()->bounded(int(fileList.size()));
            } while (randomIndex == newIndex);
            newIndex = randomIndex;
        }
        searchDirection = 1;
        break;
    }
    }

    if (searchDirection != 0) {
        while (searchDirection == 1 && newIndex < fileList.size() - 1
               && !QFile::exists(fileList.value(newIndex).absoluteFilePath))
            newIndex++;
        while (searchDirection == -1 && newIndex > 0
               && !QFile::exists(fileList.value(newIndex).absoluteFilePath))
            newIndex--;
    }

    const QString nextImageFilePath = fileList.value(newIndex).absoluteFilePath;

    if (!QFile::exists(nextImageFilePath)
        || QVImageCore::isSameFilePath(nextImageFilePath, imageCore.getNavigationTargetPath()))
        return;

    if (shouldRetryFolderInfoUpdate) {
        // If the user just deleted a file through Bom, closeImage will have been called which
        // empties currentFileDetails.fileInfo. In this case updateFolderInfo can't infer the
        // directory from fileInfo like it normally does, so we'll explicity pass in the folder
        // here.
        imageCore.updateFolderInfo(QFileInfo(nextImageFilePath).path());
    }

    loadFile(nextImageFilePath);
}

int QVGraphicsView::unlistedInsertionIndex() const
{
    const auto &fileDetails = getCurrentFileDetails();
    if (imageCore.isLoading() || fileDetails.fileInfo.filePath().isEmpty()
        || fileDetails.loadedIndexInFolder != -1 || fileDetails.folderFileInfoList.isEmpty())
        return -1;
    return imageCore.getFolderInsertionIndex(fileDetails.fileInfo.absoluteFilePath());
}

bool QVGraphicsView::canGoToFile(GoToFileMode mode) const
{
    if (getCurrentFileDetails().folderFileInfoList.isEmpty())
        return false;
    // Only a file shown outside the list can have nothing before or after it
    const int insertionIndex = unlistedInsertionIndex();
    if (insertionIndex < 0 || qvGetSettingBool(LoopFoldersEnabled))
        return true;
    if (mode == GoToFileMode::previous)
        return insertionIndex > 0;
    if (mode == GoToFileMode::next)
        return insertionIndex < getCurrentFileDetails().folderFileInfoList.size();
    return true;
}

void QVGraphicsView::fitInViewMarginless(const QRectF &rect)
{
    // Nothing to fit into (the insets take the whole view): change nothing
    if (!hasPhotoArea())
        return;

#ifdef COCOA_LOADED
    int obscuredHeight = QVCocoaFunctions::getObscuredHeight(window()->windowHandle());
#else
    int obscuredHeight = 0;
#endif

    // Set adjusted image size / bounding rect based on
    QSize adjustedImageSize = getCurrentFileDetails().loadedPixmapSize;
    QRectF adjustedBoundingRect = rect;

    switch (qvGetSettingInt(CropMode)) { // should be enum tbh
    case 1: // only take into account height
    {
        adjustedImageSize.setWidth(1);
        adjustedBoundingRect.setWidth(1);
        break;
    }
    case 2: // only take into account width
    {
        adjustedImageSize.setHeight(1);
        adjustedBoundingRect.setHeight(1);
        break;
    }
    }
    adjustedBoundingRect.moveCenter(rect.center());

    if (!scene() || adjustedBoundingRect.isNull())
        return;

    // Reset the view scale to 1:1.
    QRectF unity = transform().mapRect(QRectF(0, 0, 1, 1));
    if (unity.isEmpty())
        return;
    scale(1 / unity.width(), 1 / unity.height());

    // Determine what we are resizing to: the photo area, less the content insets
    const int insetWidth = photoInsets.left() + photoInsets.right();
    const int insetHeight = photoInsets.top() + photoInsets.bottom();
    const int adjWidth = width() - MARGIN - insetWidth;
    const int adjHeight = height() - MARGIN - obscuredHeight - insetHeight;

    QRectF viewRect;
    // Resize to window size unless you are meant to stop at the actual size, basically
    if (qvGetSettingBool(PastActualSizeEnabled)
        || (adjustedImageSize.width() >= adjWidth || adjustedImageSize.height() >= adjHeight)) {
        viewRect = viewport()
                           ->rect()
                           .marginsRemoved(photoInsets)
                           .adjusted(MARGIN, MARGIN, -MARGIN, -MARGIN);
        viewRect.setHeight(viewRect.height() - obscuredHeight);
    } else {
        // stop at actual size
        viewRect = QRect(QPoint(), getCurrentFileDetails().loadedPixmapSize);
        QPoint center = this->rect().center();
        center.setY(center.y() - obscuredHeight);
        viewRect.moveCenter(center);
    }

    if (viewRect.isEmpty())
        return;

    // Find the ideal x / y scaling ratio to fit \a rect in the view.
    QRectF sceneRect = transform().mapRect(adjustedBoundingRect);
    if (sceneRect.isEmpty())
        return;

    qreal xratio = viewRect.width() / sceneRect.width();
    qreal yratio = viewRect.height() / sceneRect.height();

    xratio = yratio = qMin(xratio, yratio);

    // Find and set the transform required to fit the original image
    // Compact version of above code
    QRectF sceneRect2 = transform().mapRect(QRectF({}, adjustedImageSize));
    qreal absoluteRatio =
            qMin(viewRect.width() / sceneRect2.width(), viewRect.height() / sceneRect2.height());

    absoluteTransform = QTransform::fromScale(absoluteRatio, absoluteRatio);

    // Scale and center on the center of \a rect.
    scale(xratio, yratio);
    centerOn(adjustedBoundingRect.center());

    // variables
    zoomBasis = transform();

    isOriginalSize = false;
    currentScale = 1.0;
    updateFilteringMode();
    zoomBasisScaleFactor = 1.0;
}

void QVGraphicsView::fitInViewMarginless(const QGraphicsItem *item)
{
    return fitInViewMarginless(item->sceneBoundingRect());
}

void QVGraphicsView::centerOn(const QPointF &pos)
{
#ifdef COCOA_LOADED
    int obscuredHeight = QVCocoaFunctions::getObscuredHeight(window()->windowHandle());
#else
    int obscuredHeight = 0;
#endif

    // The middle of the photo area: the viewport less the titlebar over its top and the insets
    qreal width = viewport()->width() - photoInsets.left() - photoInsets.right();
    qreal height = viewport()->height() - obscuredHeight - photoInsets.top() - photoInsets.bottom();
    if (width < 1 || height < 1)
        return;
    QPointF viewPoint = transform().map(pos);

    if (isRightToLeft()) {
        qint64 horizontal = 0;
        horizontal += horizontalScrollBar()->minimum();
        horizontal += horizontalScrollBar()->maximum();
        horizontal -= int(viewPoint.x() - photoInsets.left() - width / 2.0);
        horizontalScrollBar()->setValue(horizontal);
    } else {
        horizontalScrollBar()->setValue(int(viewPoint.x() - photoInsets.left() - width / 2.0));
    }

    verticalScrollBar()->setValue(
            int(viewPoint.y() - obscuredHeight - photoInsets.top() - (height / 2.0)));
}

void QVGraphicsView::centerOn(qreal x, qreal y)
{
    centerOn(QPointF(x, y));
}

void QVGraphicsView::centerOn(const QGraphicsItem *item)
{
    centerOn(item->sceneBoundingRect().center());
}

void QVGraphicsView::settingsUpdated()
{
    if (getCurrentFileDetails().isPixmapLoaded)
        resetScale();
}

void QVGraphicsView::closeImage()
{
    imageCore.closeImage();
}

void QVGraphicsView::jumpToNextFrame()
{
    imageCore.jumpToNextFrame();
}

void QVGraphicsView::setPaused(const bool &desiredState)
{
    imageCore.setPaused(desiredState, true);
}

void QVGraphicsView::setSpeed(const int &desiredSpeed)
{
    imageCore.setSpeed(desiredSpeed);
}

void QVGraphicsView::rotateImage(int rotation)
{
    imageCore.rotateImage(rotation);
}
