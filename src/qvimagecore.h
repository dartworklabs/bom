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
#include <QSet>

#include <functional>
#ifdef Q_OS_UNIX
#  include <sys/stat.h>
#endif
#ifdef QV_BUILDING_TESTS
#  include <QMutex>
#endif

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

    // Which version of a file is meant: a rewrite changes the size or modification time, and
    // replacing the file (even with both kept) changes the inode where there is one
    struct FileVersion
    {
        qint64 size = -1; // negative when unknown: missing, not a regular file, or see below
        // Last modification: ns since 1970 on Unix, FILETIME (100 ns units since 1601) on Windows,
        // ms since 1970 elsewhere
        qint64 modified = 0;
        // Not the status change time: opening a file through Finder or `open` adds an extended
        // attribute (com.apple.lastuseddate#PS) about a second later, which moves it
        // Which file: inode and device, or the 128-bit file ID (ReFS needs all of it) and volume
        // serial number on Windows
        quint64 inode = 0;
        quint64 inodeHigh = 0;
        quint64 device = 0;

        // An unknown version matches nothing, itself included
        bool operator==(const FileVersion &other) const
        {
            if (size < 0 || other.size < 0)
                return false;
            return size == other.size && modified == other.modified && inode == other.inode
                    && inodeHigh == other.inodeHigh && device == other.device;
        }
        bool operator!=(const FileVersion &other) const { return !(*this == other); }

        // Not a real version: the file changed while it was being read, so the pixels may be of
        // either version, or a mix. Equal to no version, itself included.
        static FileVersion changedWhileReading()
        {
            FileVersion version;
            version.size = -2;
            return version;
        }
    };

    // How a read failed, as far as the read itself could tell
    enum class ReadFailure {
        // Nothing more is known than the reader's error
        Unknown,
        // Nothing at the path, nor at the path with an extension added
        NotFound,
        // Something there that couldn't be opened or read: no permission, not a regular file, too
        // many files open, or a cloud file that isn't downloaded
        NotOpened,
        // Opened, but the reader couldn't decode it: errorNum is the reader's error
        NotDecoded,
        // The file changed between being asked for and being opened
        Replaced
    };

    struct ErrorData
    {
        bool hasError = false;
        int errorNum = 0;
        QString errorString;
        ReadFailure failure = ReadFailure::Unknown;
        // The file the read failed on: the path, or the file found by adding an extension to it
        QString sourceFilePath;
        // That file's version when the read failed (unknown where it couldn't be looked at)
        FileVersion version;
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
        // The format the image reader decoded it as ("jpeg", "png"), and whether the photo's own
        // orientation turns it a quarter turn, so it shows baseImageSize transposed
        QByteArray format;
        bool orientationSwapsSize = false;

        void updateLoadedIndexInFolder();
        int indexInFolder(const QFileInfo &file) const;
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
        // The file's version before it was read
        FileVersion fileVersion;
        // The file the pixels came from: absoluteFilePath, or the file Qt found by adding an
        // extension to it
        QString sourceFilePath;
        // The color space of the file's pixels before any conversion
        QColorSpace sourceColorSpace;
        // Drawn from an SVG, which may show other files that can change while it doesn't
        bool isSvg = false;
        // How long the SVG took to render when loaded, or to check and render again, and the
        // version that took it, kept also when a check turns the SVG down
        qint64 svgRenderMilliseconds = 0;
        FileVersion svgRenderVersion;
        // An SVG rendered at one window's raster size, which other windows' loads can't use
        bool isRenderedForWindow = false;
        // What the reader said the file is, and whether its orientation turns it a quarter turn
        QByteArray format;
        bool orientationSwapsSize = false;
        // A preload that decoded nothing, as the image would take more of the cache than a preload
        // may, by the size in its header or else by its file's size. It has no pixels, and so no
        // version.
        bool skippedForSize = false;
    };

    explicit QVImageCore(QObject *parent = nullptr);

    void loadFile(const QString &fileName, bool isReloading = false);
    static ReadData readFile(const QString &fileName, const QColorSpace &targetColorSpace,
                             int svgSize, unsigned reloadCount);
    // Like readFile, but with an expected version it decodes nothing from a file opened at
    // another version (returning an error), and with a maximum cache cost (KiB, not negative)
    // nothing that would cost more: decoded, where its header tells safely, or else by its file's
    // size (returning no image, skippedForSize)
    static ReadData readFileOfVersion(const QString &fileName, const QColorSpace &targetColorSpace,
                                      int svgSize, unsigned reloadCount,
                                      const FileVersion *expectedVersion, qint64 maxCacheCost = -1);
    static ReadData readShownVersion(const QString &fileName, const QString &sourceFilePath,
                                     const FileVersion &shownVersion,
                                     const QColorSpace &targetColorSpace, unsigned reloadCount,
                                     const QSize &svgPixelSize);
    static QColorSpace prepareReadImage(QImage &readImage, const QColorSpace &targetColorSpace);
    void loadPixmap(const ReadData &readData);
    void closeImage();
    QList<CompatibleFile> getCompatibleFiles(const QString &dirPath) const;
    void updateFolderInfo(QString dirPath = QString());
    void requestCaching();
    void requestCaching(const QColorSpace &targetColorSpace);
    void requestCachingFile(const QString &filePath, const QColorSpace &targetColorSpace);
    void addToCache(const ReadData &&readImageAndFileInfo);
    static QString getPixmapCacheKey(const QString &absoluteFilePath,
                                     const FileVersion &fileVersion,
                                     const QColorSpace &targetColorSpace);
    static FileVersion getFileVersion(const QString &filePath);
#ifdef Q_OS_UNIX
    // The version of a file open at that descriptor, and of a file by its status (stat)
    static FileVersion getOpenFileVersion(int fileDescriptor);
    static FileVersion versionOfStatus(const struct stat &status);
#endif
    // Whether nothing is at the path any more (on Unix: not when only the way to it is barred)
    static bool isFileGone(const QString &filePath);
    QColorSpace getTargetColorSpace() const;
    QColorSpace detectDisplayColorSpace() const;

    // Call when the window may now show on a display with another color profile
    void handleDisplayChange();
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0) && QT_VERSION < QT_VERSION_CHECK(6, 7, 2)
    static bool removeTinyDataTagsFromIccProfile(QByteArray &profile);
#endif

    void settingsUpdated();

    void jumpToNextFrame();
    void setPaused(bool desiredState, bool byUser = false);
    void setSpeed(int desiredSpeed);

    // Turns the photo shown by rotation degrees on screen. The turn is the photo's: it goes when
    // another photo, or this one again, is loaded (spec §6.2).
    void rotateImage(int rotation);
    QImage matchCurrentRotation(const QImage &imageToRotate);
    QPixmap matchCurrentRotation(const QPixmap &pixmapToRotate);
    // The pixmap shown for a decoded image turned by rotation degrees
    static QPixmap pixmapForImage(const QImage &image, int rotation);

    QPixmap scaleExpensively(const int desiredWidth, const int desiredHeight);
    QPixmap scaleExpensively(const QSizeF desiredSize);

    // returned const reference is read-only
    const QPixmap &getLoadedPixmap() const { return loadedPixmap; }
    const QMovie &getLoadedMovie() const { return loadedMovie; }
    // The current animation frame, converted like the loaded pixmap
    const QPixmap &getCurrentFramePixmap() const { return currentFramePixmap; }
    const FileDetails &getCurrentFileDetails() const { return currentFileDetails; }
    int getCurrentRotation() const { return currentRotation; }
    // The version of the file the pixels shown were read from (unknown while none show)
    const FileVersion &getLoadedFileVersion() const { return loadedFileVersion; }

    // A file's orientation is being written (spec §6.13): until endFileWrite it isn't preloaded,
    // and the photo shown isn't read again for another display. What is cached of it, or being
    // read, is dropped at both ends, as Reload File drops it.
    static void beginFileWrite(const QString &filePath);
    static void endFileWrite(const QString &filePath);
    static bool isFileBeingWritten(const QString &filePath);
    // Called with the file a load is about to read, in any window: the rotation saver finishes the
    // writes waiting for it, so the load reads the file as they leave it. Called again as the load
    // is done, for turns given to the photo still showing while it was read.
    static void setFileWriteWaiter(std::function<void(const QString &)> waiter);
#ifdef QV_BUILDING_TESTS
    // Called on the reading thread with each file a read is about to open (loads and preloads):
    // a test can hold reads there, to stand for a slow one
    static void setReadStartedForTests(std::function<void(const QString &)> hook);
#endif

    // The file of the photo shown was turned by quarterTurns clockwise while these pixels showed,
    // and is now at version: the photo stays as it is on screen, now showing that version, so
    // those turns are the file's and no longer the screen's own
    void fileTurned(const QString &filePath, int quarterTurns, const FileVersion &version);
    // Turns of the photo shown at filePath couldn't be saved, and the note says they stay on
    // screen only: so they do, also when that same photo is read again (Reload File, or a read
    // after its writes), until another photo shows or it closes (spec §6.2, §6.13)
    void keepTurnsOnScreen(const QString &filePath);
    // The photo whose turns stay on screen was renamed: they stay on it under its new name
    void keptTurnsRenamed(const QString &oldPath, const QString &newPath);

    // True while a requested file is still being read, e.g. while a cloud drive downloads it.
    bool isLoading() const { return waitingOnLoad; }
    // Where navigation continues from: the latest requested file while one is loading, otherwise
    // the file shown.
    QString getNavigationTargetPath() const;
    int getNavigationTargetIndex() const;
    // Where a file that isn't in the folder's list (one that is gone, say) would be in it, by the
    // order the list has and with the keys the list uses: the index of the first file after it,
    // or the list's size. At its start when the list is in random order.
    int getFolderInsertionIndex(const QString &filePath) const;

    // The shown animation is paused only because another file is loading
    bool isPausedForLoad() const { return pausedForLoad; }

    // Whether two absolute paths name the same file, allowing for case and Unicode normalization
    static bool isSameFilePath(const QString &path1, const QString &path2);

signals:
    void animatedFrameChanged(QRect rect);

    void updateLoadedPixmapItem();

    // The loaded pixmap and frame were converted again for another display; view state stays
    void loadedPixmapRecolored();

    void fileChanged();

    // isLoading() or the navigation target changed
    void loadingChanged();

protected:
    void loadEmptyPixmap();
    FileDetails getEmptyFileDetails();

private:
    // Sets the cache's size and looks at what it holds, what is being preloaded and what preloads
    // decoded
    friend class ImageCoreTests;

    // Caches pixels that aren't shown (a preload, a load set aside, a read for another display)
    // only if they take at most maxUnshownCacheCost(), so they don't push out the images around
    // the one shown. What is shown goes in with addToCache.
    void addUnshownToCache(const ReadData &readData);
    // Half the cache, in KiB
    static qint64 maxUnshownCacheCost();

    void finishLoad(const ReadData &readData);
    // Writes the turns given to the file while it was read; whether one of its writes since the
    // read started left it another version than the one read
    bool isOvertakenByWrites(const ReadData &readData);
    // Reads the file being loaded once more, without showing what was read
    void readLoadingFileAgain(const ReadData &readData);
    // The file being read is still to be shown: it wasn't closed, and nothing else (or only it
    // again) was requested meanwhile
    bool isLoadStillWanted() const;
    bool isWindowShowing() const;
    void movieFrameUpdated(const QRect &rect);
    void updateCurrentFramePixmap();
    void refreshDisplayColorSpace();
    void finishDisplayColorSpaceRefresh(const ReadData &readData);
    void applyRecoloredData(const ReadData &readData);
    void recolorShownPixels(const QColorSpace &targetColorSpace);

    QPixmap loadedPixmap;
    QPixmap currentFramePixmap;
    QMovie loadedMovie;

    // The color space the loaded pixmap was converted to, and the version of the file it shows
    QColorSpace loadedColorSpace;
    FileVersion loadedFileVersion;
    // How often the file had been reloaded when the pixels shown were read
    unsigned loadedReloadCount = 0;
    QString loadedSourceFilePath;
    bool loadedIsSvg = false;
    // What the loaded pixels really are in (the target, or the file's own color space when there
    // was no target), and the file's own color space
    QColorSpace loadedPixelColorSpace;
    QColorSpace loadedSourceColorSpace;
    // The pixels first shown, kept only once the file can't be read again, so further display
    // changes convert from them instead of stacking conversions
    QImage unreadableFileImage;
    QColorSpace unreadableFileColorSpace;
    QTimer displayChangeTimer;
    QFutureWatcher<ReadData> recolorFutureWatcher;
    // Counts loaded images, so a recolor read for one that has been replaced is dropped
    unsigned loadGeneration = 0;
    unsigned recolorGeneration = 0;
    // A load already read the file again because it was reloaded meanwhile
    bool isRetryingLoad = false;
    // The color setting changed while a file was being read
    bool colorSpaceConversionChangedDuringLoad = false;

    FileDetails currentFileDetails;
    int currentRotation;
    // The photo whose turns on screen stay through a read of it (keepTurnsOnScreen); empty for none
    QString turnsKeptOnScreenPath;

    QFutureWatcher<ReadData> loadFutureWatcher;

    // Set from the settings in the constructor; -1 until then
    int colorSpaceConversion = -1;

    static QCache<QString, ReadData> imageCache;
#ifdef QV_BUILDING_TESTS
    // The files preloads decoded, which tests can't tell from the cache: their pixels may be
    // dropped after decoding
    static QStringList preloadDecodedFiles;
    static QMutex preloadDecodedFilesMutex;
    static std::function<void(const QString &)> readStartedForTests;
    static QMutex readStartedForTestsMutex;
#endif

    DirInfo lastDirInfo;
    unsigned randomSortSeed = 0;

    QStringList lastFilesPreloaded;
    QColorSpace lastPreloadColorSpace;
    // Preloads under way, by getPreloadKey (file version, display and reload count)
    QStringList preloadFilesInProgress;
    // How often each file was reloaded in any window, so reads that started before a reload
    // don't go into the shared cache
    static QHash<QString, unsigned> fileReloadCounts;
    // Drops what is cached of the file, and what reads of it under way would cache
    static void forgetFileReads(const QString &filePath);
    // Files whose orientation is being written, and what waits for those writes before a load
    static QSet<QString> filesBeingWritten;
    static std::function<void(const QString &)> fileWriteWaiter;
    // The preload the current load waits on, by its key
    QString waitingOnPreloadKey;

    int largestDimension;

    bool waitingOnLoad;
    // The file being read while waitingOnLoad
    QString loadingFilePath;
    // The latest file requested while another was loading; it is loaded next
    QString queuedFilePath;
    bool queuedIsReloading = false;
    // The file being read was closed (e.g. deleted while being reloaded): drop the result
    bool loadingIsClosed = false;
    // The shown animation was paused only because another file started loading
    bool pausedForLoad = false;
};

#endif // QVIMAGECORE_H
