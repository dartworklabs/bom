#ifndef QVIMAGECORE_H
#define QVIMAGECORE_H

#include <QObject>
#include <QImageReader>
#include <QPixmap>
#include <QMovie>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QTimer>
#include <QCache>
#include <QElapsedTimer>
#include <QHash>

#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
#  include <QColorSpace>
#else
typedef QString QColorSpace;
#endif

class QVImageCore : public QObject
{
    Q_OBJECT

public:
    struct CompatibleFile
    {
        QString absoluteFilePath;
        QString fileName;

        // Only populated if needed for sorting
        qint64 lastModified;
        qint64 lastCreated;
        qint64 size;
        QString mimeType;
    };

    struct ErrorData
    {
        bool hasError = false;
        int errorNum = 0;
        QString errorString;
    };

    struct FileDetails
    {
        QFileInfo fileInfo;
        QList<CompatibleFile> folderFileInfoList;
        int loadedIndexInFolder = -1;
        bool isLoadRequested = false;
        bool isPixmapLoaded = false;
        bool isMovieLoaded = false;
        QSize baseImageSize;
        QSize loadedPixmapSize;
        QElapsedTimer timeSinceLoaded;
        ErrorData errorData;

        void updateLoadedIndexInFolder();
    };

    struct DirInfo
    {
        QString dirPath;
        qsizetype fileCount;
        int sortMode;
        bool sortDescending;

        bool operator!=(const DirInfo &other) const
        {
            return dirPath != other.dirPath || fileCount != other.fileCount
                    || sortMode != other.sortMode || sortDescending != other.sortDescending;
        }
    };

    struct ReadData
    {
        QImage image;
        QString absoluteFilePath;
        qint64 fileSize;
        QSize imageSize;
        QColorSpace targetColorSpace;
        ErrorData errorData;
        // How often the file had been reloaded when this read started
        unsigned reloadCount = 0;
        // The file's modification time before it was read, in ms since the epoch
        qint64 fileModified = 0;
    };

    explicit QVImageCore(QObject *parent = nullptr);

    void loadFile(const QString &fileName, bool isReloading = false);
    static ReadData readFile(const QString &fileName, const QColorSpace &targetColorSpace,
                             int svgSize, unsigned reloadCount);
    void loadPixmap(const ReadData &readData);
    void closeImage();
    QList<CompatibleFile> getCompatibleFiles(const QString &dirPath) const;
    void updateFolderInfo(QString dirPath = QString());
    void requestCaching();
    void requestCachingFile(const QString &filePath, const QColorSpace &targetColorSpace);
    void addToCache(const ReadData &&readImageAndFileInfo);
    static QString getPixmapCacheKey(const QString &absoluteFilePath, const qint64 &fileSize,
                                     const qint64 &fileModified,
                                     const QColorSpace &targetColorSpace);
    QColorSpace getTargetColorSpace() const;
    QColorSpace detectDisplayColorSpace() const;

    // Call when the window may now show on a display with another color profile
    void handleDisplayChange();
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0) && QT_VERSION < QT_VERSION_CHECK(6, 7, 2)
    static bool removeTinyDataTagsFromIccProfile(QByteArray &profile);
#endif

    void settingsUpdated();

    void jumpToNextFrame();
    void setPaused(bool desiredState);
    void setSpeed(int desiredSpeed);

    void rotateImage(int rotation);
    QImage matchCurrentRotation(const QImage &imageToRotate);
    QPixmap matchCurrentRotation(const QPixmap &pixmapToRotate);

    QPixmap scaleExpensively(const int desiredWidth, const int desiredHeight);
    QPixmap scaleExpensively(const QSizeF desiredSize);

    // returned const reference is read-only
    const QPixmap &getLoadedPixmap() const { return loadedPixmap; }
    const QMovie &getLoadedMovie() const { return loadedMovie; }
    // The current animation frame, converted like the loaded pixmap
    const QPixmap &getCurrentFramePixmap() const { return currentFramePixmap; }
    const FileDetails &getCurrentFileDetails() const { return currentFileDetails; }
    int getCurrentRotation() const { return currentRotation; }

signals:
    void animatedFrameChanged(QRect rect);

    void updateLoadedPixmapItem();

    // The loaded pixmap and frame were converted again for another display; view state stays
    void loadedPixmapRecolored();

    void fileChanged();

protected:
    void loadEmptyPixmap();
    FileDetails getEmptyFileDetails();

private:
    bool isWindowShowing() const;
    void movieFrameUpdated(const QRect &rect);
    void updateCurrentFramePixmap();
    void refreshDisplayColorSpace();
    void finishDisplayColorSpaceRefresh(const ReadData &readData);
    void applyRecoloredData(const ReadData &readData);

    QPixmap loadedPixmap;
    QPixmap currentFramePixmap;
    QMovie loadedMovie;

    // The color space the loaded pixmap was converted to, and the version of the file it shows
    QColorSpace loadedColorSpace;
    qint64 loadedFileSize = -1;
    qint64 loadedFileModified = 0;
    QTimer displayChangeTimer;
    QFutureWatcher<ReadData> recolorFutureWatcher;
    // Counts loaded images, so a recolor read for one that has been replaced is dropped
    unsigned loadGeneration = 0;
    unsigned recolorGeneration = 0;
    // A load already read the file again because it was reloaded meanwhile
    bool isRetryingLoad = false;

    FileDetails currentFileDetails;
    int currentRotation;

    QFutureWatcher<ReadData> loadFutureWatcher;

    int colorSpaceConversion;

    static QCache<QString, ReadData> imageCache;

    DirInfo lastDirInfo;
    unsigned randomSortSeed = 0;

    QStringList lastFilesPreloaded;
    QColorSpace lastPreloadColorSpace;
    QStringList preloadFilesInProgress;
    // How often each file was reloaded in any window, so reads that started before a reload
    // don't go into the shared cache
    static QHash<QString, unsigned> fileReloadCounts;
    QString waitingOnPreloadFile;

    int largestDimension;

    bool waitingOnLoad;
};

#endif // QVIMAGECORE_H
