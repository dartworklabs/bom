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

    // Lists the folder's files again (after some were renamed), in the order the settings say
    void refreshFolder() { imageCore.updateFolderInfo(); }

    void zoomIn(const QPoint &pos = QPoint(-1, -1));

    void zoomOut(const QPoint &pos = QPoint(-1, -1));

    void zoom(qreal scaleFactor, const QPoint &pos = QPoint(-1, -1));

    void scaleExpensively();
    void makeUnscaled();

    void resetScale();
    void originalSize();

    void goToFile(const GoToFileMode &mode, int index = 0);
    // Whether goToFile has a file to go to that way. Only a file shown that isn't in the folder's
    // list (one that is gone, say) can be without one: before or after where it would be.
    bool canGoToFile(GoToFileMode mode) const;

    void settingsUpdated();

    void closeImage();
    void jumpToNextFrame();
    void setPaused(const bool &desiredState);
    void setSpeed(const int &desiredSpeed);
    void rotateImage(int rotation);

    // The version of the file the photo showing was read from, and its file turned while it showed
    // (see QVImageCore::fileTurned)
    const QVImageCore::FileVersion &getLoadedFileVersion() const
    {
        return imageCore.getLoadedFileVersion();
    }
    void fileTurned(const QString &filePath, int quarterTurns,
                    const QVImageCore::FileVersion &version)
    {
        imageCore.fileTurned(filePath, quarterTurns, version);
    }

    // Call when the window moved to another display or the display's color profile changed
    void handleDisplayChange();

    // Margins inside the view that the photo keeps clear of, such as the info panel's: the photo
    // fits and centres in what is left. Things floating over the photo, like the bar, don't count.
    void setContentInsets(const QMargins &insets);
    QMargins contentInsets() const { return photoInsets; }

    // The view less its content insets, in the view's coordinates: the photo area
    QRect contentRect() const;

    // Where the bottom edge of the "Loading…" pill goes, in the view's coordinates (above the bar
    // while it shows), and whether the window holds it back for want of room; until set, 24 above
    // the bottom of the photo area
    void setLoadingIndicatorPlacement(int bottom, bool heldBack);

    const QVImageCore::FileDetails &getCurrentFileDetails() const
    {
        return imageCore.getCurrentFileDetails();
    }
    const QPixmap &getLoadedPixmap() const { return imageCore.getLoadedPixmap(); }
    // The turn of the pixels shown from the file as read (0, 90, 180 or 270 clockwise)
    int getCurrentRotation() const { return imageCore.getCurrentRotation(); }
    // See QVImageCore::keepTurnsOnScreen and keptTurnsRenamed
    void keepTurnsOnScreen(const QString &filePath) { imageCore.keepTurnsOnScreen(filePath); }
    void keptTurnsRenamed(const QString &oldPath, const QString &newPath)
    {
        imageCore.keptTurnsRenamed(oldPath, newPath);
    }
    const QMovie &getLoadedMovie() const { return imageCore.getLoadedMovie(); }
    bool isLoading() const { return imageCore.isLoading(); }
    QString getNavigationTargetPath() const { return imageCore.getNavigationTargetPath(); }
    bool isPausedForLoad() const { return imageCore.isPausedForLoad(); }

signals:
    void cancelSlideshow();

    void fileChanged();

    void updatedLoadedPixmapItem();

    // The photo area moved or changed size: the view was resized or its insets changed
    void contentRectChanged();

    // A file started or stopped loading, or the file navigation continues from changed
    void navigationTargetChanged();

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
    void placeLoadingIndicator();
    // Where the file shown would be in the folder's list when it isn't in it (and nothing else is
    // loading), else -1
    int unlistedInsertionIndex() const;
    // Whether the photo area, less the titlebar over its top, has room to fit the photo in (at
    // least a pixel each way). Without it the view leaves its scale and scroll as they are and
    // fits again once there is room.
    bool hasPhotoArea() const;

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
    bool hasLoadingIndicatorBottom = false;
    int loadingIndicatorBottom = 0;

    QMargins photoInsets;

    QTimer *expensiveScaleTimerNew;
    QPointF centerPoint;
    Qt::MouseButton mousePressButton;
    Qt::KeyboardModifiers mousePressModifiers;
    QPoint mousePressPosition;
};
#endif // QVGRAPHICSVIEW_H
