#ifndef QVGRAPHICSVIEW_H
#define QVGRAPHICSVIEW_H

#include "qvimagecore.h"
#include "qvloadingindicator.h"
#include <QGraphicsView>
#include <QImageReader>
#include <QMimeData>
#include <QDir>
#include <QTimer>
#include <QFileInfo>

class QVGraphicsView : public QGraphicsView
{
    Q_OBJECT

public:
    QVGraphicsView(QWidget *parent = nullptr);

    enum class ScaleMode { resetScale, zoom };
    Q_ENUM(ScaleMode)

    enum class GoToFileMode { constant, first, previous, next, last, random };
    Q_ENUM(GoToFileMode)

    QMimeData *getMimeData() const;
    void loadMimeData(const QMimeData *mimeData);
    void loadFile(const QString &fileName);

    void reloadFile();

    void zoomIn(const QPoint &pos = QPoint(-1, -1));

    void zoomOut(const QPoint &pos = QPoint(-1, -1));

    void zoom(qreal scaleFactor, const QPoint &pos = QPoint(-1, -1));

    void scaleExpensively();
    void makeUnscaled();

    void resetScale();
    void originalSize();

    void goToFile(const GoToFileMode &mode, int index = 0);

    void settingsUpdated();

    void closeImage();
    void jumpToNextFrame();
    void setPaused(const bool &desiredState);
    void setSpeed(const int &desiredSpeed);
    void rotateImage(int rotation);

    // Call when the window moved to another display or the display's color profile changed
    void handleDisplayChange();

    const QVImageCore::FileDetails &getCurrentFileDetails() const
    {
        return imageCore.getCurrentFileDetails();
    }
    const QPixmap &getLoadedPixmap() const { return imageCore.getLoadedPixmap(); }
    const QMovie &getLoadedMovie() const { return imageCore.getLoadedMovie(); }
    bool isLoading() const { return imageCore.isLoading(); }
    QString getNavigationTargetPath() const { return imageCore.getNavigationTargetPath(); }
    bool isPausedForLoad() const { return imageCore.isPausedForLoad(); }

signals:
    void cancelSlideshow();

    void fileChanged();

    void updatedLoadedPixmapItem();

protected:
    void wheelEvent(QWheelEvent *event) override;

    void resizeEvent(QResizeEvent *event) override;

    void dropEvent(QDropEvent *event) override;

    void dragEnterEvent(QDragEnterEvent *event) override;

    void dragMoveEvent(QDragMoveEvent *event) override;

    void dragLeaveEvent(QDragLeaveEvent *event) override;

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    void enterEvent(QEvent *event) override;
#else
    void enterEvent(QEnterEvent *event) override;
#endif

    void mousePressEvent(QMouseEvent *event) override;

    void mouseMoveEvent(QMouseEvent *event) override;

    void mouseReleaseEvent(QMouseEvent *event) override;

    bool event(QEvent *event) override;

    void fitInViewMarginless(const QRectF &rect);
    void fitInViewMarginless(const QGraphicsItem *item);

    void centerOn(const QPointF &pos);

    void centerOn(qreal x, qreal y);

    void centerOn(const QGraphicsItem *item);

private slots:
    void animatedFrameChanged(QRect rect);

    void postLoad();

    void updateLoadedPixmapItem();

    void loadedPixmapRecolored();

private:
    void updateFilteringMode();

    void scrollByAngleDelta(const QPoint &angleDelta, Qt::KeyboardModifiers modifiers);
    void zoomByAngleDelta(int yDelta, const QPoint &pos, bool fractional);
    bool handleTrackpadSwipe(const QWheelEvent *event, bool scrollPans);
    bool imageFitsViewHorizontally() const;
    void endTrackpadGesture();
    void smartZoom(const QPoint &pos);

    QGraphicsPixmapItem *loadedPixmapItem;

    constexpr static int MARGIN = -2;
    constexpr static qreal MAX_EXPENSIVE_SCALING_SIZE = 3;

    // Set to too high a value to activate for now...
    constexpr static qreal MAX_FILTERING_SIZE = 5000;

    // Wheel angle units per pixel when scrolling (to make scrolling less sensitive)
    constexpr static qreal SCROLL_DIVISOR = 2.0;
    // Trackpad travel, in pixels, that tells a sideways swipe from a pan, and that turns a
    // sideways swipe into a move to the next or previous image
    constexpr static qreal SWIPE_DIRECTION_DISTANCE = 8;
    constexpr static qreal SWIPE_NAVIGATION_DISTANCE = 50;

    qreal currentScale;
    QSize scaledSize;
    bool isOriginalSize;
    QPoint lastZoomEventPos;
    QPointF lastZoomRoundingError;
    QPointF lastScrollRoundingError;

    // The current trackpad scroll gesture, from fingers down to the end of momentum: an ordinary
    // pan, a possible swipe whose movement is held back, or a gesture that is over (a swipe moved
    // to another image, or another file was opened meanwhile)
    enum class SwipeState { panning, tracking, finished };
    SwipeState swipeState;
    QPoint swipeAngleDelta;
    // A scroll begin held until the next event shows whether new fingers or momentum started
    // it, with where and when it happened, the keys held then, and whether scrolling panned (or
    // zoomed) with them
    bool swipeBeginPending;
    QPoint swipeBeginAngleDelta;
    QPoint swipeBeginPos;
    Qt::KeyboardModifiers swipeBeginModifiers;
    bool swipeBeginScrollPans;
    quint64 swipeBeginTimestamp;

    QTransform absoluteTransform;
    QTransform zoomBasis;
    qreal zoomBasisScaleFactor;

    QVImageCore imageCore{ this };

    QVLoadingIndicator *loadingIndicator;

    QTimer *expensiveScaleTimerNew;
    QPointF centerPoint;
    Qt::MouseButton mousePressButton;
    Qt::KeyboardModifiers mousePressModifiers;
    QPoint mousePressPosition;
};
#endif // QVGRAPHICSVIEW_H
