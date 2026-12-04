#include "qvimagecore.h"
#include "qvapplication.h"
#include "qvwin32functions.h"
#include "qvcocoafunctions.h"
#include "qvlinuxx11functions.h"
#include <algorithm>
#include <cstring>
#include <cerrno>
#include <functional>
#include <limits>
#include <random>
#include <QMessageBox>
#include <QMimeDatabase>
#include <QDir>
#include <QUrl>
#include <QSettings>
#include <QCollator>
#include <QtConcurrent/QtConcurrentRun>
#include <QIcon>
#include <QGuiApplication>
#include <QScreen>
#include <QWindow>
#include <QLoggingCategory>
#include <QBuffer>
#include <QXmlStreamReader>

#ifdef Q_OS_WIN
#  include <qt_windows.h>
#  include <io.h>
#endif
#ifdef Q_OS_UNIX
#  include <sys/stat.h>
#  include <fcntl.h>
#  include <unistd.h>
#endif

// QT_LOGGING_RULES="qview.colorspace.debug=true" logs display color space checks
Q_LOGGING_CATEGORY(lcColorSpace, "qview.colorspace", QtWarningMsg)

QCache<QString, QVImageCore::ReadData> QVImageCore::imageCache;

namespace {

// The order of a folder's files by sort mode 0 to 4: by name (numbers by value), date modified
// (newest first), date created (newest first), size (largest first) or type; each the other way
// round when descending
class FolderOrder
{
public:
    FolderOrder(int sortMode, bool descending) : sortMode(sortMode), descending(descending)
    {
        naturalCollator.setNumericMode(true);
    }

    bool operator()(const QVImageCore::CompatibleFile &file1,
                    const QVImageCore::CompatibleFile &file2) const
    {
        switch (sortMode) {
        case 0: {
            const int compared = naturalCollator.compare(file1.fileName, file2.fileName);
            return descending ? compared > 0 : compared < 0;
        }
        case 1:
            return descending ? file1.lastModified < file2.lastModified
                              : file1.lastModified > file2.lastModified;
        case 2:
            return descending ? file1.lastCreated < file2.lastCreated
                              : file1.lastCreated > file2.lastCreated;
        case 3:
            return descending ? file1.size < file2.size : file1.size > file2.size;
        case 4: {
            const int compared = typeCollator.compare(file1.mimeType, file2.mimeType);
            return descending ? compared > 0 : compared < 0;
        }
        default:
            return false;
        }
    }

private:
    int sortMode;
    bool descending;
    QCollator naturalCollator;
    QCollator typeCollator;
};

// How the folder's list tells a file's type: by its contents too, where the setting allows
QMimeDatabase::MatchMode folderMimeMatchMode()
{
    return qvGetSettingBool(AllowMimeContentDetection) ? QMimeDatabase::MatchDefault
                                                       : QMimeDatabase::MatchExtension;
}

// A file as the folder's list holds it: its path and name, and the key the sort mode orders by
// (the type is the one the list worked out)
QVImageCore::CompatibleFile listedFile(const QFileInfo &fileInfo, int sortMode,
                                       const QString &mimeType)
{
    return { fileInfo.absoluteFilePath(),
             fileInfo.fileName(),
             sortMode == 1 ? fileInfo.lastModified().toMSecsSinceEpoch() : 0,
#if QT_VERSION >= QT_VERSION_CHECK(5, 12, 0)
             sortMode == 2 ? fileInfo.birthTime().toMSecsSinceEpoch() : 0,
#else
             sortMode == 2 ? fileInfo.created().toMSecsSinceEpoch() : 0,
#endif
             sortMode == 3 ? fileInfo.size() : 0,
             sortMode == 4 ? mimeType : QString() };
}

} // namespace
#ifdef QV_BUILDING_TESTS
QStringList QVImageCore::preloadDecodedFiles;
QMutex QVImageCore::preloadDecodedFilesMutex;
std::function<void(const QString &)> QVImageCore::readStartedForTests;
QMutex QVImageCore::readStartedForTestsMutex;

void QVImageCore::setReadStartedForTests(std::function<void(const QString &)> hook)
{
    QMutexLocker locker(&readStartedForTestsMutex);
    readStartedForTests = std::move(hook);
}
#endif

#ifdef Q_OS_UNIX
static QVImageCore::FileVersion versionFromStat(const struct stat &st)
{
    QVImageCore::FileVersion version;
    if (!S_ISREG(st.st_mode))
        return version;
    version.size = st.st_size;
    version.inode = st.st_ino;
    version.device = static_cast<quint64>(st.st_dev);
#  ifdef Q_OS_DARWIN
    version.modified = qint64(st.st_mtimespec.tv_sec) * 1000000000 + st.st_mtimespec.tv_nsec;
#  else
    version.modified = qint64(st.st_mtim.tv_sec) * 1000000000 + st.st_mtim.tv_nsec;
#  endif
    return version;
}
#endif

#ifdef Q_OS_WIN
// The identity, size and last write time of an open file; unknown for a directory
static QVImageCore::FileVersion versionFromHandle(HANDLE handle)
{
    QVImageCore::FileVersion version;
    BY_HANDLE_FILE_INFORMATION info;
    if (handle == INVALID_HANDLE_VALUE || !::GetFileInformationByHandle(handle, &info)
        || (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        return version;
    version.size = (static_cast<qint64>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    version.modified = (static_cast<qint64>(info.ftLastWriteTime.dwHighDateTime) << 32)
            | info.ftLastWriteTime.dwLowDateTime;
    version.inode = (static_cast<quint64>(info.nFileIndexHigh) << 32) | info.nFileIndexLow;
    version.device = info.dwVolumeSerialNumber;
    // ReFS file IDs are 128 bits; the 64-bit index above can collide there. The call is looked up
    // at run time with its documented layout, so builds that target older Windows versions still
    // use it where the system has it (Windows 8 and later).
    struct FileIdInfo
    {
        ULONGLONG volumeSerialNumber;
        BYTE identifier[16];
    } idInfo;
    using GetFileInformationByHandleExFunction = BOOL(WINAPI *)(HANDLE, int, LPVOID, DWORD);
    static const auto getFileInformationByHandleEx =
            reinterpret_cast<GetFileInformationByHandleExFunction>(
                    reinterpret_cast<void *>(::GetProcAddress(::GetModuleHandleW(L"kernel32.dll"),
                                                              "GetFileInformationByHandleEx")));
    const int fileIdInfoClass = 18; // FileIdInfo in FILE_INFO_BY_HANDLE_CLASS
    if (getFileInformationByHandleEx
        && getFileInformationByHandleEx(handle, fileIdInfoClass, &idInfo, sizeof(idInfo))) {
        std::memcpy(&version.inode, idInfo.identifier, sizeof(quint64));
        std::memcpy(&version.inodeHigh, idInfo.identifier + sizeof(quint64), sizeof(quint64));
        version.device = idInfo.volumeSerialNumber;
    }
    return version;
}
#endif

#ifdef Q_OS_UNIX
// A QFile that adopted a descriptor reports no file name, which QImageReader uses for the format
// hint and for "@2x" names. QFileDevice::fileName() is virtual, so report the path it came from.
class NamedDescriptorFile : public QFile
{
public:
    void setReportedFileName(const QString &fileName) { reportedFileName = fileName; }
    QString fileName() const override { return reportedFileName; }

private:
    QString reportedFileName;
};

// Whether Qt draws this SVG from its own bytes alone. A file it links (an <image>, a style sheet,
// an external entity) can change while the SVG doesn't, so anything that may load another file
// counts as linked, and so does a document that doesn't parse. Qt reads an <image> from a file
// even when it looks inline (a data: URL that doesn't decode, an embedded SVG that links a file),
// so any <image> counts as linked.
static bool isSelfContainedSvg(const QByteArray &svgData)
{
    // Every url(…) in attributes and style sheets must point into the document. Scanned in place,
    // as a style sheet can hold many of them.
    const auto linksFile = [](const QString &text) {
        if (text.contains(QLatin1String("@import"), Qt::CaseInsensitive))
            return true;
        const QLatin1String url("url(");
        for (auto i = text.indexOf(url, 0, Qt::CaseInsensitive); i >= 0;
             i = text.indexOf(url, i + url.size(), Qt::CaseInsensitive)) {
            auto at = i + url.size();
            while (at < text.size() && text.at(at).isSpace())
                ++at;
            if (at < text.size()
                && (text.at(at) == QLatin1Char('"') || text.at(at) == QLatin1Char('\'')))
                ++at;
            while (at < text.size() && text.at(at).isSpace())
                ++at;
            if (at >= text.size() || text.at(at) != QLatin1Char('#'))
                return true;
        }
        return false;
    };

    // Read as Qt's SVG handler does, which also detects UTF-16 and expands internal entities
    QXmlStreamReader xml(svgData);
    xml.setNamespaceProcessing(false);
    while (!xml.atEnd()) {
        switch (xml.readNext()) {
        case QXmlStreamReader::DTD:
            for (const QXmlStreamEntityDeclaration &entity : xml.entityDeclarations()) {
                if (!entity.systemId().isEmpty() || !entity.publicId().isEmpty())
                    return false;
            }
            break;
        case QXmlStreamReader::EntityReference:
        case QXmlStreamReader::ProcessingInstruction:
            return false;
        case QXmlStreamReader::StartElement: {
            const QString element = xml.qualifiedName().toString();
            if (element == QLatin1String("image") || element.endsWith(QLatin1String(":image")))
                return false;
            const QXmlStreamAttributes attributes = xml.attributes();
            for (const QXmlStreamAttribute &attribute : attributes) {
                const QString name = attribute.qualifiedName().toString();
                const QString value = attribute.value().toString();
                if ((name == QLatin1String("href") || name.endsWith(QLatin1String(":href")))
                    && !value.trimmed().startsWith(QLatin1Char('#')))
                    return false;
                if (linksFile(value))
                    return false;
            }
            break;
        }
        case QXmlStreamReader::Characters:
            if (linksFile(xml.text().toString()))
                return false;
            break;
        default:
            break;
        }
    }
    return !xml.hasError();
}
#endif

QHash<QString, unsigned> QVImageCore::fileReloadCounts;
QSet<QString> QVImageCore::filesBeingWritten;
std::function<void(const QString &)> QVImageCore::fileWriteWaiter;

namespace {
// An SVG that took longer than this to render, loaded or rendered again (a complex drawing, or one
// made slow on purpose), would hold up later display changes as long, so they convert what is
// shown instead
constexpr qint64 maxSvgRenderMilliseconds = 1000;

// The slowest render of each SVG version that was too slow, in any window, by path and then
// version. A load from the cache doesn't render, so it can't tell by itself.
QHash<QString, QHash<QString, qint64>> slowSvgRenders;

QString getSvgVersionKey(const QVImageCore::FileVersion &fileVersion)
{
    return QString::number(fileVersion.size) + "\n" + QString::number(fileVersion.modified) + "\n"
            + QString::number(fileVersion.inode) + "\n" + QString::number(fileVersion.inodeHigh)
            + "\n" + QString::number(fileVersion.device);
}

void noteSvgRender(const QString &absoluteFilePath, const QVImageCore::FileVersion &fileVersion,
                   qint64 milliseconds)
{
    // A version that can't be told apart from others (unknown, or changed while read) isn't kept
    if (milliseconds <= maxSvgRenderMilliseconds || fileVersion.size < 0)
        return;
    qint64 &slowest = slowSvgRenders[absoluteFilePath][getSvgVersionKey(fileVersion)];
    slowest = qMax(slowest, milliseconds);
}

qint64 getSlowSvgRenderMilliseconds(const QString &absoluteFilePath,
                                    const QVImageCore::FileVersion &fileVersion)
{
    if (fileVersion.size < 0)
        return 0;
    return slowSvgRenders.value(absoluteFilePath).value(getSvgVersionKey(fileVersion));
}

// Display profiles often share a description such as "Display", so add a hash of the profile
QString describeColorSpace(const QColorSpace &colorSpace)
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    if (!colorSpace.isValid())
        return QStringLiteral("none");
    QString hash = QString::fromLatin1(
            QCryptographicHash::hash(colorSpace.iccProfile(), QCryptographicHash::Md5)
                    .toHex()
                    .left(8));
#  if QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
    return QStringLiteral("%1 [%2]").arg(colorSpace.description(), hash);
#  else
    return hash;
#  endif
#else
    Q_UNUSED(colorSpace)
    return QString();
#endif
}

// Tells preloads apart: the file version seen when it was asked for and the display it converts
// for (the cache key), and the reloads it follows. A preload doesn't decode a file replaced before
// it starts, so a load of the new version reads it itself rather than waiting on it.
QString getPreloadKey(const QString &cacheKey, unsigned reloadCount)
{
    return cacheKey + "\n" + QString::number(reloadCount);
}

// What pixels of this size and depth (bits) cost in the cache: KiB, at least 1
qint64 getCacheCost(qint64 width, qint64 height, int depth)
{
    return qMax(width * height * depth / 8 / 1024, qint64(1));
}

qint64 getCacheCost(const QImage &image)
{
    return getCacheCost(image.width(), image.height(), image.depth());
}

// The size of the first image the reader will decode, from the file's header and without decoding
// any pixels, for the formats whose Qt handler is known to answer that way; empty for any other.
// From the handlers' sources in Qt 6.8:
//  - png: the chunks before the pixels (png_read_info); an APNG's default image
//  - jpeg: jpeg_read_header; the size before the EXIF orientation turns it
//  - bmp: the info header, whose height is negative for rows stored top-down
//  - tiff: the first directory's tags
//  - pbm, pgm, ppm: the text header
//  - gif: a scan of the blocks that skips the compressed pixels. It can give the frames' size
//    while the decoder starts from a canvas of the logical screen (bytes 6 to 9), so the larger
//    of the two counts.
//  - webp: WebPGetFeatures on the first bytes. An extended file (VP8X) has its canvas there, read
//    here directly, as Qt's handler allocates an animation's canvas to answer.
// Other formats aren't asked, so asking can't decode them: an SVG is rendered at the screen's
// size; ico and cur give at most 256 a side in their directory while the image read can be larger;
// and any other plugin (KDE's heif, avif, jxl, raw, exr…, ImageIO's on macOS, unknown ones) may
// decode the image to answer, as KDE's HEIF does. The file has to start like its format too, so a
// misnamed file that another plugin reads isn't asked either.
QSize getHeaderImageSize(QImageReader &imageReader)
{
    const QByteArray format = imageReader.format();
    // The reader is still at the start of the file once it has picked a handler
    QIODevice *device = imageReader.device();
    const QByteArray start = device && device->isOpen() ? device->peek(30) : QByteArray();
    const auto startsWith = [&start](const QByteArray &magic, int at = 0) {
        return start.mid(at, magic.size()) == magic;
    };
    const auto littleEndian = [&start](int at, int bytes) {
        quint32 value = 0;
        for (int i = bytes - 1; i >= 0; --i)
            value = value << 8 | quint8(start.at(at + i));
        return int(value);
    };

    if (format == "png" && startsWith(QByteArrayLiteral("\x89PNG\r\n\x1a\n")))
        return imageReader.size();
    if ((format == "jpg" || format == "jpeg" || format == "jfif")
        && startsWith(QByteArrayLiteral("\xff\xd8\xff")))
        return imageReader.size();
    // Classic TIFF (42) or BigTIFF (43), little- or big-endian
    const auto isTiffVersion = [](char byte) { return byte == 0x2a || byte == 0x2b; };
    if ((format == "tif" || format == "tiff") && start.size() >= 4
        && ((startsWith("II") && isTiffVersion(start.at(2)) && start.at(3) == 0)
            || (startsWith("MM") && start.at(2) == 0 && isTiffVersion(start.at(3)))))
        return imageReader.size();
    if ((format == "pbm" || format == "pgm" || format == "ppm") && start.size() >= 2
        && start.at(0) == 'P' && start.at(1) >= '1' && start.at(1) <= '6')
        return imageReader.size();
    if ((format == "bmp" || format == "dib") && startsWith("BM")) {
        const QSize size = imageReader.size();
        return size == QSize() ? size : QSize(qAbs(size.width()), qAbs(size.height()));
    }
    if (format == "gif" && (startsWith("GIF87a") || startsWith("GIF89a")) && start.size() >= 10) {
        const QSize screen(littleEndian(6, 2), littleEndian(8, 2));
        const QSize size = imageReader.size();
        return size.isValid() ? size.expandedTo(screen) : screen;
    }
    if (format == "webp" && startsWith("RIFF") && startsWith("WEBP", 8)) {
        if (startsWith("VP8X", 12))
            return start.size() >= 30 ? QSize(littleEndian(24, 3) + 1, littleEndian(27, 3) + 1)
                                      : QSize();
        return imageReader.size();
    }
    return QSize();
}

// Converts an animation frame the same way readFile converts still images
QImage convertFrameToColorSpace(QImage frame, const QColorSpace &targetColorSpace)
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    if (frame.isNull() || !targetColorSpace.isValid())
        return frame;

    // Indexed and grayscale frames can't take an RGB color space directly
    if (frame.pixelFormat().colorModel() != QPixelFormat::RGB)
        frame = frame.convertToFormat(QImage::Format_ARGB32_Premultiplied);

    if (!frame.colorSpace().isValid())
        frame.setColorSpace(QColorSpace::SRgb);
    if (frame.colorSpace() != targetColorSpace)
        frame.convertToColorSpace(targetColorSpace);
#else
    Q_UNUSED(targetColorSpace)
#endif
    return frame;
}
} // namespace

QVImageCore::QVImageCore(QObject *parent) : QObject(parent)
{
// Set allocation limit to 8 GiB on Qt6
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QImageReader::setAllocationLimit(8192);
#endif

    currentRotation = 0;

    connect(&loadedMovie, &QMovie::updated, this, &QVImageCore::movieFrameUpdated);

    connect(&loadFutureWatcher, &QFutureWatcher<ReadData>::finished, this, [this]() {
        const ReadData readData = loadFutureWatcher.result();
        // The file was reloaded, maybe in another window, after this read started. Read it once
        // more; if it keeps being reloaded, show what the second read got. Not when the result
        // won't be shown anyway because another file was requested or this one was closed.
        if (readData.reloadCount != fileReloadCounts.value(readData.absoluteFilePath)
            && !isRetryingLoad && isLoadStillWanted()) {
            isRetryingLoad = true;
            // Not from inside this watcher's own signal
            QTimer::singleShot(0, this, [this, readData]() {
                // Input handled in between may have requested another file or closed this one
                if (!isLoadStillWanted()) {
                    isRetryingLoad = false;
                    finishLoad(readData);
                    return;
                }
                const QString path = readData.absoluteFilePath;
                loadFutureWatcher.setFuture(
                        QtConcurrent::run(&QVImageCore::readFile, path, readData.targetColorSpace,
                                          largestDimension, fileReloadCounts.value(path)));
            });
            return;
        }
        isRetryingLoad = false;
        finishLoad(readData);
    });

    // Moving the window across displays can report several changes in a row
    displayChangeTimer.setSingleShot(true);
    displayChangeTimer.setInterval(100);
    connect(&displayChangeTimer, &QTimer::timeout, this, &QVImageCore::refreshDisplayColorSpace);

    connect(&recolorFutureWatcher, &QFutureWatcher<ReadData>::finished, this,
            [this]() { finishDisplayColorSpaceRefresh(recolorFutureWatcher.result()); });

    largestDimension = 0;
    const auto screenList = QGuiApplication::screens();
    for (auto const &screen : screenList) {
        int largerDimension;
        if (screen->size().height() > screen->size().width()) {
            largerDimension = screen->size().height();
        } else {
            largerDimension = screen->size().width();
        }

        if (largerDimension > largestDimension) {
            largestDimension = largerDimension;
        }
    }

    waitingOnLoad = false;

    // Connect to settings signal
    connect(&qvApp->getSettingsManager(), &SettingsManager::settingsUpdated, this,
            &QVImageCore::settingsUpdated);
    settingsUpdated();
}

void QVImageCore::loadFile(const QString &fileName, bool isReloading)
{
    QString sanitaryFileName = fileName;

    // sanitize file name if necessary
    QUrl sanitaryUrl = QUrl(fileName);
    if (sanitaryUrl.isLocalFile())
        sanitaryFileName = sanitaryUrl.toLocalFile();

    QFileInfo fileInfo(sanitaryFileName);
    sanitaryFileName = fileInfo.absoluteFilePath();

    if (waitingOnLoad) {
        // Reading can take seconds when a cloud drive has to download the file first. Rather than
        // dropping requests made meanwhile, keep the latest one and load it once this one is done.
        // A request for the file being read waits too: finishLoad tells whether this read serves
        // it.
        queuedFilePath = sanitaryFileName;
        queuedIsReloading = isReloading;
        emit loadingChanged();
        return;
    }

    if (fileInfo.isDir()) {
        updateFolderInfo(sanitaryFileName);
        if (currentFileDetails.folderFileInfoList.isEmpty())
            closeImage();
        else
            loadFile(currentFileDetails.folderFileInfoList.at(0).absoluteFilePath);
        return;
    }

    // Turns of this photo still to be written to it, or being written, are done first, so it is
    // read as they leave it (spec §6.13). Nothing waits when there are none.
    if (fileWriteWaiter)
        fileWriteWaiter(sanitaryFileName);

    // Pause playing movie because it feels better that way (and remember to resume it if the user
    // comes back to it before anything else shows)
    if (currentFileDetails.isMovieLoaded && loadedMovie.state() == QMovie::Running)
        pausedForLoad = true;
    setPaused(true);

    currentFileDetails.isLoadRequested = true;
    waitingOnLoad = true;
    loadingFilePath = sanitaryFileName;
    loadingIsClosed = false;

    QColorSpace targetColorSpace = getTargetColorSpace();
    QString cacheKey =
            getPixmapCacheKey(sanitaryFileName, getFileVersion(sanitaryFileName), targetColorSpace);

    // A reload reads the file again, so what is cached or being read for any display, in any
    // window, may show the file as it was. Reads that started before this aren't cached.
    if (isReloading) {
        forgetFileReads(sanitaryFileName);
        // Measured again by this load
        slowSvgRenders.remove(sanitaryFileName);
    }

    // check if cached already before loading the long way
    auto *cachedData = isReloading ? nullptr : QVImageCore::imageCache.take(cacheKey);
    if (cachedData != nullptr) {
        ReadData readData = *cachedData;
        delete cachedData;
        loadPixmap(readData);
        return;
    }

    // or see if the preloader is already reading this version for this display (a reload reads
    // the file again)
    const QString preloadKey = getPreloadKey(cacheKey, fileReloadCounts.value(sanitaryFileName));
    if (!isReloading && preloadFilesInProgress.contains(preloadKey)) {
        waitingOnPreloadKey = preloadKey;
    } else {
        loadFutureWatcher.setFuture(QtConcurrent::run(&QVImageCore::readFile, sanitaryFileName,
                                                      targetColorSpace, largestDimension,
                                                      fileReloadCounts.value(sanitaryFileName)));
    }
    emit loadingChanged();
}

bool QVImageCore::isLoadStillWanted() const
{
    return !loadingIsClosed
            && (queuedFilePath.isEmpty()
                || (!queuedIsReloading && isSameFilePath(queuedFilePath, loadingFilePath)));
}

void QVImageCore::finishLoad(const ReadData &readData)
{
    // The file being read was requested again meanwhile (e.g. next, then previous, then next).
    // This read serves that request if it is the version on disk now and no Reload File, here or
    // in another window, came after it started; otherwise the file is read again below.
    if (!queuedFilePath.isEmpty() && !queuedIsReloading && !loadingIsClosed
        && isSameFilePath(queuedFilePath, loadingFilePath)
        && readData.fileVersion == getFileVersion(loadingFilePath)
        && readData.reloadCount == fileReloadCounts.value(readData.absoluteFilePath))
        queuedFilePath.clear();

    if (queuedFilePath.isEmpty() && !loadingIsClosed) {
        if (isOvertakenByWrites(readData)) {
            readLoadingFileAgain(readData);
            return;
        }
        loadPixmap(readData);
        return;
    }

    // Another file was requested while this one loaded, or the file was closed (e.g. deleted while
    // it was being reloaded). Don't show this one, but keep it cached in case the user comes back
    // to it, unless it was closed or is too large for pixels not shown.
    const QString nextFilePath = queuedFilePath;
    const bool nextIsReloading = queuedIsReloading;
    queuedFilePath.clear();
    waitingOnLoad = false;
    loadingFilePath.clear();
    if (!loadingIsClosed)
        addUnshownToCache(readData);
    emit loadingChanged();

    // A closed file was all that was loading: the window is empty now
    if (nextFilePath.isEmpty()) {
        currentFileDetails.isLoadRequested = currentFileDetails.isPixmapLoaded;
        colorSpaceConversionChangedDuringLoad = false;
        return;
    }

    // The user went back to the image that is still shown, the file is still the version shown
    // and it wasn't reloaded since (here or in another window): carry on where it was. Otherwise it
    // is opened as any other file would be, which takes a reload's result from the cache. The
    // color setting or the display may have changed during the load, which skips those checks,
    // so check now; this converts the shown version without resetting the view.
    if (!nextIsReloading && currentFileDetails.isPixmapLoaded
        && isSameFilePath(nextFilePath, currentFileDetails.fileInfo.absoluteFilePath())
        && getFileVersion(nextFilePath) == loadedFileVersion
        && fileReloadCounts.value(currentFileDetails.fileInfo.absoluteFilePath())
                == loadedReloadCount) {
        if (pausedForLoad)
            setPaused(false);
        pausedForLoad = false;
        colorSpaceConversionChangedDuringLoad = false;
        displayChangeTimer.start();
        return;
    }

    loadFile(nextFilePath, nextIsReloading);
}

bool QVImageCore::isOvertakenByWrites(const ReadData &readData)
{
    // Turns given while the file was read went to the photo still showing, which may be this one
    // (read again by Reload File, say): they are written now, before the read shows, as a load's
    // start writes those given before it. The screen keeps them until then (fileTurned).
    const QString &filePath = readData.absoluteFilePath;
    if (fileWriteWaiter)
        fileWriteWaiter(filePath);
    // Something of the file was written since the read started (every write counts as a reload of
    // it), and the file is no longer the version read: what was read is the file as it was. A
    // write that was refused, or turns that came to nothing, left it as read.
    return readData.reloadCount != fileReloadCounts.value(filePath)
            && getFileVersion(filePath) != readData.fileVersion;
}

void QVImageCore::readLoadingFileAgain(const ReadData &readData)
{
    // Still loading, the photo before still showing (as its writes left it); not from inside the
    // read's own signal
    QTimer::singleShot(0, this, [this, readData]() {
        // Input handled in between may have requested another file or closed this one: this read
        // goes where any other would then
        if (!isLoadStillWanted()) {
            finishLoad(readData);
            return;
        }
        const QString path = readData.absoluteFilePath;
        loadFutureWatcher.setFuture(QtConcurrent::run(&QVImageCore::readFile, path,
                                                      readData.targetColorSpace, largestDimension,
                                                      fileReloadCounts.value(path)));
    });
}

QString QVImageCore::getNavigationTargetPath() const
{
    if (!queuedFilePath.isEmpty())
        return queuedFilePath;
    if (waitingOnLoad)
        return loadingFilePath;
    return currentFileDetails.fileInfo.absoluteFilePath();
}

int QVImageCore::getNavigationTargetIndex() const
{
    if (!waitingOnLoad)
        return currentFileDetails.loadedIndexInFolder;

    // -1 if the file on its way isn't in this folder, e.g. one opened from another folder
    return currentFileDetails.indexInFolder(QFileInfo(getNavigationTargetPath()));
}

int QVImageCore::getFolderInsertionIndex(const QString &filePath) const
{
    const auto &files = currentFileDetails.folderFileInfoList;
    // The list's order is the one it was sorted in; a random one has no place for the file
    if (files.isEmpty() || lastDirInfo.sortMode < 0 || lastDirInfo.sortMode > 4)
        return 0;

    // The file as the folder's list would hold it, with the list's own keys: its type told the way
    // the list tells it (by its contents too, where the setting allows), but only by its name
    // where its contents can't be read, being gone or barred
    const int sortMode = lastDirInfo.sortMode;
    const QFileInfo fileInfo(filePath);
    const bool contentsReadable = !isFileGone(filePath) && fileInfo.isReadable();
    QString mimeType;
    if (sortMode == 4) {
        mimeType = QMimeDatabase()
                           .mimeTypeForFile(fileInfo.absoluteFilePath(),
                                            contentsReadable ? folderMimeMatchMode()
                                                             : QMimeDatabase::MatchExtension)
                           .name();
    }
    CompatibleFile file = listedFile(fileInfo, sortMode, mimeType);
    // Without a date or size to go by (it is gone, say), it counts as the oldest and smallest
    if (!fileInfo.exists()) {
        file.lastModified = std::numeric_limits<qint64>::min();
        file.lastCreated = std::numeric_limits<qint64>::min();
        file.size = std::numeric_limits<qint64>::min();
    }

    const FolderOrder order(sortMode, lastDirInfo.sortDescending);
    return static_cast<int>(std::lower_bound(files.begin(), files.end(), file, std::cref(order))
                            - files.begin());
}

bool QVImageCore::isSameFilePath(const QString &path1, const QString &path2)
{
    if (path1.isEmpty() || path2.isEmpty())
        return path1 == path2;

    // Compare the strings first because it's way faster, but double-check with
    // QFileInfo::operator== because it respects file system case sensitivity rules
    return path1.normalized(QString::NormalizationForm_D)
                    .compare(path2.normalized(QString::NormalizationForm_D), Qt::CaseInsensitive)
            == 0
            && QFileInfo(path1) == QFileInfo(path2);
}

QVImageCore::ReadData QVImageCore::readFile(const QString &fileName,
                                            const QColorSpace &targetColorSpace, int svgSize,
                                            unsigned reloadCount)
{
    return readFileOfVersion(fileName, targetColorSpace, svgSize, reloadCount, nullptr);
}

QVImageCore::ReadData QVImageCore::readFileOfVersion(const QString &fileName,
                                                     const QColorSpace &targetColorSpace,
                                                     int svgSize, unsigned reloadCount,
                                                     const FileVersion *expectedVersion,
                                                     qint64 maxCacheCost)
{
    QFileInfo fileInfo(fileName);
#ifdef QV_BUILDING_TESTS
    std::function<void(const QString &)> readStarted;
    {
        QMutexLocker locker(&readStartedForTestsMutex);
        readStarted = readStartedForTests;
    }
    if (readStarted)
        readStarted(fileInfo.absoluteFilePath());
#endif
    // Taken before reading, so a file that changes meanwhile isn't cached as the newer version
    FileVersion fileVersion = getFileVersion(fileName);
    // The file the pixels come from: the path, or the file found by adding an extension to it
    QString sourceFileName = fileName;

    // Declared before the reader, which may use it until it is destroyed
#ifdef Q_OS_UNIX
    NamedDescriptorFile file;
#else
    QFile file;
#endif
    QImageReader imageReader;
    imageReader.setAutoTransform(true);
    // What went wrong when the file isn't open by the time it is decoded (the reader then opens
    // the path itself), and the file that was tried
    ReadFailure openFailure = ReadFailure::Unknown;
    QString failedFileName = fileName;

#ifdef Q_OS_UNIX
    // Qt resource paths (":/…") only exist for Qt; they can't be a named pipe
    if (fileName.startsWith(QLatin1Char(':'))) {
        imageReader.setFileName(fileName);
    } else {
        // Opening a named pipe for reading waits for a writer forever. Open the file without
        // blocking, check that it is a regular file, and decode from that descriptor, so the path
        // is never opened a second time. The QFile keeps the name, which Qt uses as the format
        // hint and for "@2x" names. When the path can't be opened, try each supported extension
        // in the order QImageReader would, so the version is known before decoding there too.
        const auto openWithoutBlocking = [](const QString &path) {
            int fd;
            do {
                fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            } while (fd < 0 && errno == EINTR);
            return fd;
        };
        const auto isRegularFile = [](int fd, struct stat &st) {
            return ::fstat(fd, &st) == 0 && S_ISREG(st.st_mode);
        };
        // Failed before decoding: how, and the file and version it failed on
        const auto errorResult = [&](ReadFailure failure, int errorNum, const QString &errorString,
                                     const QString &failedFile) {
            ErrorData errorData = { true, errorNum, errorString };
            errorData.failure = failure;
            errorData.sourceFilePath = QFileInfo(failedFile).absoluteFilePath();
            errorData.version = failedFile == fileName ? fileVersion : getFileVersion(failedFile);
            ReadData readData = { QImage(),         fileInfo.absoluteFilePath(),
                                  fileVersion.size, QSize(),
                                  targetColorSpace, errorData };
            readData.reloadCount = reloadCount;
            readData.fileVersion = FileVersion::changedWhileReading();
            return readData;
        };

        struct stat st;
        int fd = openWithoutBlocking(fileName);
        const int openError = fd < 0 ? errno : 0;
        if (fd >= 0 && !isRegularFile(fd, st)) {
            ::close(fd);
            return errorResult(ReadFailure::NotOpened, QImageReader::DeviceError,
                               QStringLiteral("Not a regular file"), fileName);
        }
        // Out of descriptors: report that, as Qt would, instead of looking for other files
        if (openError == EMFILE || openError == ENFILE)
            return errorResult(ReadFailure::NotOpened, QImageReader::DeviceError,
                               QString::fromLocal8Bit(::strerror(openError)), fileName);
        // The first file with an extension added that is there but couldn't be opened (no
        // permission, an I/O error), and why: what the read tried when the path itself is absent
        QString failedCandidate;
        int candidateError = 0;
        if (fd < 0) {
            const auto extensions = QImageReader::supportedImageFormats();
            for (const QByteArray &extension : extensions) {
                const QString candidate =
                        fileName + QLatin1Char('.') + QString::fromLatin1(extension);
                const int candidateFd = openWithoutBlocking(candidate);
                if (candidateFd < 0) {
                    const int error = errno;
                    if (failedCandidate.isEmpty() && error != ENOENT && error != ENOTDIR) {
                        failedCandidate = candidate;
                        candidateError = error;
                    }
                    continue;
                }
                // Like Qt, which can't open a directory as a file, go on to the next extension
                if (!isRegularFile(candidateFd, st)) {
                    ::close(candidateFd);
                    continue;
                }
                fd = candidateFd;
                sourceFileName = candidate;
                break;
            }
        }

        file.setReportedFileName(sourceFileName);
        // Nothing there, or something there that couldn't be opened (no permission, an I/O
        // error, or a way to it that is barred): the path's own error tells which, and where the
        // path is absent, a file with an extension added that couldn't be opened is the one tried
        if (fd < 0) {
            const bool pathAbsent = openError == ENOENT || openError == ENOTDIR;
            if (pathAbsent && !failedCandidate.isEmpty())
                return errorResult(ReadFailure::NotOpened, QImageReader::FileNotFoundError,
                                   QString::fromLocal8Bit(::strerror(candidateError)),
                                   failedCandidate);
            if (pathAbsent)
                return errorResult(ReadFailure::NotFound, QImageReader::FileNotFoundError,
                                   QStringLiteral("File not found"), fileName);
            return errorResult(ReadFailure::NotOpened, QImageReader::FileNotFoundError,
                               QString::fromLocal8Bit(::strerror(openError)), fileName);
        }
        if (!file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
            ::close(fd);
            return errorResult(ReadFailure::NotOpened, QImageReader::DeviceError,
                               file.errorString(), sourceFileName);
        }
        ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) & ~O_NONBLOCK);
        fileVersion = versionFromStat(st);
        imageReader.setDevice(&file);
    }
#else
    // Open the file here and decode from that handle, taking each version before opening, so the
    // file decoded is the one versioned (the check after decoding catches a change of the path).
    // When the path can't be opened, add each supported extension in turn, as QImageReader would.
    file.setFileName(fileName);
    // The first file with an extension added that is there but couldn't be opened
    QString failedCandidate;
    if (!file.open(QIODevice::ReadOnly)) {
        const auto extensions = QImageReader::supportedImageFormats();
        for (const QByteArray &extension : extensions) {
            const QString candidate = fileName + QLatin1Char('.') + QString::fromLatin1(extension);
            const FileVersion candidateVersion = getFileVersion(candidate);
            file.setFileName(candidate);
            if (file.open(QIODevice::ReadOnly)) {
                sourceFileName = candidate;
                fileVersion = candidateVersion;
                break;
            }
            // Only a file counts (a folder named like the photo leaves the photo missing)
            if (failedCandidate.isEmpty() && QFileInfo(candidate).isFile())
                failedCandidate = candidate;
        }
    }
    if (file.isOpen()) {
        imageReader.setDevice(&file);
    } else {
        imageReader.setFileName(fileName);
        // The path there but not opened, or absent with a file with an extension added that
        // couldn't be opened (the one tried), or nothing at all
        if (QFileInfo::exists(fileName)) {
            openFailure = ReadFailure::NotOpened;
        } else if (!failedCandidate.isEmpty()) {
            openFailure = ReadFailure::NotOpened;
            failedFileName = failedCandidate;
        } else {
            openFailure = ReadFailure::NotFound;
        }
    }
#endif

    // The file was replaced since this read was asked for: leave it to a read of the new version.
    // On Unix the version is the opened file's own. Elsewhere it was taken before opening, so take
    // the opened file's now (on Windows), or else the path's again.
#ifdef Q_OS_UNIX
    const FileVersion openedVersion = fileVersion;
#elif defined(Q_OS_WIN)
    // A file this couldn't open is opened by the reader later, unchecked, so its version counts as
    // unknown. _get_osfhandle reports an invalid descriptor through the CRT's invalid parameter
    // handler, which ends the process by default, so don't pass one. An unknown version decodes
    // nothing.
    FileVersion openedVersion = fileVersion;
    if (expectedVersion) {
        const int descriptor = file.isOpen() ? file.handle() : -1;
        openedVersion = descriptor >= 0
                ? versionFromHandle(reinterpret_cast<HANDLE>(::_get_osfhandle(descriptor)))
                : FileVersion();
    }
#else
    FileVersion openedVersion = fileVersion;
    if (expectedVersion)
        openedVersion = file.isOpen() ? getFileVersion(sourceFileName) : FileVersion();
#endif
    if (expectedVersion && openedVersion != *expectedVersion) {
        ReadData readData = { QImage(),
                              fileInfo.absoluteFilePath(),
                              fileVersion.size,
                              QSize(),
                              targetColorSpace,
                              { true, QImageReader::FileNotFoundError,
                                QStringLiteral("Replaced before it was read") } };
        readData.errorData.failure = ReadFailure::Replaced;
        readData.errorData.sourceFilePath = QFileInfo(sourceFileName).absoluteFilePath();
        readData.errorData.version = openedVersion;
        readData.reloadCount = reloadCount;
        readData.fileVersion = FileVersion::changedWhileReading();
        return readData;
    }

    // What the reader takes the file for, asked before reading: afterwards it can't tell
    const QByteArray readerFormat = imageReader.format();
    const bool isSvg = readerFormat == "svg" || readerFormat == "svgz";

    // Too large to decode within the limit. Where the header gives the size of the first image
    // decoded (getHeaderImageSize), its pixels decide: every image ends up with 4 bytes a pixel
    // (prepareReadImage), and turning it by the file's orientation keeps its area. An animation
    // decodes its first frame here; the movie decodes the others as it plays. Any other file is
    // measured by its own size, as all were before: an SVG is rendered at the screen's size, so
    // what grows with it is parsing the file. Opening the file and reading the header also has a
    // cloud drive download it.
    if (maxCacheCost >= 0) {
        const QSize headerSize = isSvg ? QSize() : getHeaderImageSize(imageReader);
        const qint64 cost = headerSize.isEmpty()
                ? fileVersion.size / 1024
                : getCacheCost(headerSize.width(), headerSize.height(), 32);
        if (cost > maxCacheCost) {
            ReadData readData = { QImage(),         fileInfo.absoluteFilePath(),
                                  fileVersion.size, headerSize,
                                  targetColorSpace, {} };
            readData.reloadCount = reloadCount;
            readData.sourceFilePath = QFileInfo(sourceFileName).absoluteFilePath();
            readData.isSvg = isSvg;
            readData.skippedForSize = true;
            return readData;
        }
    }

#ifdef QV_BUILDING_TESTS
    // Preloads are the reads that expect a version
    if (expectedVersion) {
        QMutexLocker locker(&preloadDecodedFilesMutex);
        preloadDecodedFiles.append(fileInfo.absoluteFilePath());
    }
#endif

    QImage readImage;
    QElapsedTimer svgRenderTimer;
    if (isSvg) {
        svgRenderTimer.start();
        // Render vectors into a high resolution
        QIcon icon;
        icon.addFile(fileName);
        readImage = icon.pixmap(svgSize).toImage();
        // If this fails, try reading the normal way so that a proper error message is given
        if (readImage.isNull())
            readImage = imageReader.read();
    } else {
        readImage = imageReader.read();
    }

    const QColorSpace sourceColorSpace = prepareReadImage(readImage, targetColorSpace);

    ReadData readData = { readImage,        fileInfo.absoluteFilePath(),
                          fileVersion.size, imageReader.size(),
                          targetColorSpace, {} };
    readData.reloadCount = reloadCount;
    readData.sourceFilePath = QFileInfo(sourceFileName).absoluteFilePath();
    readData.isSvg = isSvg;
    if (isSvg)
        readData.svgRenderMilliseconds = svgRenderTimer.elapsed();

    // The version taken before reading only holds if the opened file wasn't written meanwhile and
    // the path still leads to it
    bool isSameVersion = getFileVersion(readData.sourceFilePath) == fileVersion;
#ifdef Q_OS_UNIX
    if (file.isOpen()) {
        struct stat st;
        isSameVersion = isSameVersion && ::fstat(file.handle(), &st) == 0
                && versionFromStat(st) == fileVersion;
    }
#endif
    readData.fileVersion = isSameVersion ? fileVersion : FileVersion::changedWhileReading();
    readData.svgRenderVersion = readData.fileVersion;
    readData.sourceColorSpace = sourceColorSpace;
    readData.format = readerFormat;
    readData.orientationSwapsSize =
            imageReader.transformation().testFlag(QImageIOHandler::TransformationRotate90);

    if (readImage.isNull()) {
        // The reader's own error, and the file and version it failed on
        readData.errorData = { true, imageReader.error(), imageReader.errorString() };
        if (file.isOpen()) {
            readData.errorData.failure = ReadFailure::NotDecoded;
            readData.errorData.sourceFilePath = readData.sourceFilePath;
            readData.errorData.version = readData.fileVersion;
        } else {
            readData.errorData.failure = openFailure;
            readData.errorData.sourceFilePath = QFileInfo(failedFileName).absoluteFilePath();
            readData.errorData.version = getFileVersion(failedFileName);
        }
#if defined(Q_OS_DARWIN) && defined(SF_DATALESS)
        // A cloud file whose contents aren't here (its provider didn't download them): it can't be
        // read now, which says nothing about the photo
        struct stat st;
        if (file.isOpen() && ::fstat(file.handle(), &st) == 0 && (st.st_flags & SF_DATALESS))
            readData.errorData.failure = ReadFailure::NotOpened;
#endif
    }

    return readData;
}

// Converts a decoded image to the target color space; returns the file's own color space
QColorSpace QVImageCore::prepareReadImage(QImage &readImage, const QColorSpace &targetColorSpace)
{
    // Opaque images stay in RGB32, the format of the window's pixmap, so the pixmap can share the
    // pixels with the cache; an alpha format there makes the pixmap copy them to drop the alpha
    const QImage::Format format = readImage.hasAlphaChannel()
            ? QImage::Format::Format_ARGB32_Premultiplied
            : QImage::Format::Format_RGB32;
    // convertTo arrived in Qt 5.13; 5.14 is the project's existing cutoff for it
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    readImage.convertTo(format);
#else
    readImage = readImage.convertToFormat(format);
#endif
    // Handle color space information

#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0) && QT_VERSION < QT_VERSION_CHECK(6, 7, 2)
    // Work around Qt ICC profile parsing bug
    if (!readImage.colorSpace().isValid() && !readImage.colorSpace().iccProfile().isEmpty()) {
        QByteArray profileData = readImage.colorSpace().iccProfile();
        if (removeTinyDataTagsFromIccProfile(profileData))
            readImage.setColorSpace(QColorSpace::fromIccProfile(profileData));
    }
#endif

#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    // Assume image is sRGB if it doesn't specify
    if (!readImage.colorSpace().isValid())
        readImage.setColorSpace(QColorSpace::SRgb);

    const QColorSpace sourceColorSpace = readImage.colorSpace();

    // Convert image color space if we have a target that's different
    if (targetColorSpace.isValid() && readImage.colorSpace() != targetColorSpace)
        readImage.convertToColorSpace(targetColorSpace);
    return sourceColorSpace;
#else
    Q_UNUSED(targetColorSpace)
    return QColorSpace();
#endif
}

// Reads the file again for a display change, but only while it is still the version on screen and
// a regular file. It is opened without blocking and decoded from memory, so a file swapped for a
// named pipe can't hang the read, and the bytes can't come from another version.
QVImageCore::ReadData QVImageCore::readShownVersion(const QString &fileName,
                                                    const QString &sourceFilePath,
                                                    const FileVersion &shownVersion,
                                                    const QColorSpace &targetColorSpace,
                                                    unsigned reloadCount, const QSize &svgPixelSize)
{
    ReadData readData = {
        QImage(),
        QFileInfo(fileName).absoluteFilePath(),
        shownVersion.size,
        QSize(),
        targetColorSpace,
        { true, QImageReader::FileNotFoundError, QStringLiteral("Not read again") }
    };
    readData.reloadCount = reloadCount;
    readData.fileVersion = FileVersion::changedWhileReading();
    readData.sourceFilePath = sourceFilePath;

#ifdef Q_OS_UNIX
    // Declared before the reader, which may use it until it is destroyed. It keeps the path, which
    // Qt uses as the format hint and for "@2x" names, exactly as when the file was loaded.
    NamedDescriptorFile file;
    file.setReportedFileName(sourceFilePath);
    int fd;
    do {
        fd = ::open(QFile::encodeName(sourceFilePath).constData(),
                    O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0)
        return readData;
    struct stat st;
    if (::fstat(fd, &st) != 0 || versionFromStat(st) != shownVersion
        || !file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
        ::close(fd);
        return readData;
    }
    ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) & ~O_NONBLOCK);

    // Declared before the reader too, which reads an SVG from it
    QBuffer svgBuffer;
    QElapsedTimer svgRenderTimer;
    QImageReader imageReader(&file);
    imageReader.setAutoTransform(true);
    // SVGs are loaded through QIcon, which opens the path itself. Render this verified file with
    // Qt's SVG reader instead, at the size of the raster on screen, so its colors are converted
    // once from the file rather than again from the pixels shown.
    if (imageReader.format() == "svg" || imageReader.format() == "svgz") {
        readData.isSvg = true;
        // Only a self-contained, uncompressed SVG small enough to check is rendered again, from
        // the bytes checked. Others keep converting the pixels shown.
        constexpr qint64 maxCheckedSvgSize = 16 * 1024 * 1024;
        const qint64 svgSize = file.size();
        if (!svgPixelSize.isValid() || imageReader.format() == "svgz" || svgSize <= 0
            || svgSize > maxCheckedSvgSize)
            return readData;
        // The bytes are the version shown, and the time below is for it, only if it wasn't
        // written while they were read
        const QByteArray svgData = file.read(svgSize);
        if (svgData.size() != svgSize || ::fstat(fd, &st) != 0
            || versionFromStat(st) != shownVersion)
            return readData;
        svgRenderTimer.start();
        if (!isSelfContainedSvg(svgData)) {
            readData.svgRenderMilliseconds = svgRenderTimer.elapsed();
            readData.svgRenderVersion = shownVersion;
            return readData;
        }
        svgBuffer.setData(svgData);
        svgBuffer.open(QIODevice::ReadOnly);
        imageReader.setDevice(&svgBuffer);
        imageReader.setFormat("svg");
        imageReader.setScaledSize(svgPixelSize);
        readData.isRenderedForWindow = true;
    }
    // Asked before reading: afterwards the reader can't tell
    const QByteArray readerFormat = imageReader.format();
    QImage readImage = imageReader.read();
    if (readData.isSvg) {
        readData.svgRenderMilliseconds = svgRenderTimer.elapsed();
        readData.svgRenderVersion = shownVersion;
    }
    if (readImage.isNull()) {
        readData.errorData = { true, imageReader.error(), imageReader.errorString() };
        return readData;
    }
    // Written in place while it was read
    if (::fstat(fd, &st) != 0 || versionFromStat(st) != shownVersion)
        return readData;

    readData.sourceColorSpace = prepareReadImage(readImage, targetColorSpace);
    readData.image = readImage;
    readData.imageSize = imageReader.size();
    readData.format = readerFormat;
    readData.orientationSwapsSize =
            imageReader.transformation().testFlag(QImageIOHandler::TransformationRotate90);
    readData.fileVersion = shownVersion;
    readData.errorData = {};
#else
    Q_UNUSED(shownVersion)
    Q_UNUSED(targetColorSpace)
#endif
    return readData;
}

void QVImageCore::loadPixmap(const ReadData &readData)
{
    loadGeneration++;

    // The color setting changed while this load ran; consumed here even if the load failed
    const bool colorSettingChanged = colorSpaceConversionChangedDuringLoad;
    colorSpaceConversionChangedDuringLoad = false;

    if (readData.errorData.hasError) {
        currentFileDetails = getEmptyFileDetails();
        currentFileDetails.errorData = readData.errorData;
    } else {
        currentFileDetails.errorData = {};
    }

    // Do this first so we can keep folder info even when loading errored files
    currentFileDetails.fileInfo = QFileInfo(readData.absoluteFilePath);
    currentFileDetails.updateLoadedIndexInFolder();
    if (currentFileDetails.loadedIndexInFolder == -1)
        updateFolderInfo();

    // Reset mechanism to avoid stalling while loading
    waitingOnLoad = false;
    loadingFilePath.clear();
    pausedForLoad = false;
    emit loadingChanged();

    // A turn on screen belongs to the photo it was given to: the photo now loaded, another one or
    // the same one read again, starts unturned (spec §6.2). Turns saved to its file show by its
    // own orientation. Turns that couldn't be saved, which the note says stay on screen, stay on
    // the same photo read again: its new pixels are turned as the old ones were.
    const bool keepsTurns = !readData.errorData.hasError && !turnsKeptOnScreenPath.isEmpty()
            && isSameFilePath(turnsKeptOnScreenPath, readData.absoluteFilePath);
    if (!keepsTurns) {
        turnsKeptOnScreenPath.clear();
        currentRotation = 0;
    }

    if (currentFileDetails.errorData.hasError) {
        loadEmptyPixmap();
        return;
    }

    loadedPixmap = pixmapForImage(readData.image, currentRotation);
    loadedColorSpace = readData.targetColorSpace;
    loadedFileVersion = readData.fileVersion;
    loadedReloadCount = readData.reloadCount;
    loadedSourceFilePath = readData.sourceFilePath;
    loadedIsSvg = readData.isSvg;
    // A read that started before Reload File doesn't bring back what the reload forgot
    if (readData.isSvg && readData.reloadCount == fileReloadCounts.value(readData.absoluteFilePath))
        noteSvgRender(readData.absoluteFilePath, readData.svgRenderVersion,
                      readData.svgRenderMilliseconds);
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    loadedPixelColorSpace = readData.image.colorSpace();
#endif
    loadedSourceColorSpace = readData.sourceColorSpace;
    unreadableFileImage = QImage();

    // Set file details
    currentFileDetails.isPixmapLoaded = true;
    currentFileDetails.baseImageSize = readData.imageSize;
    currentFileDetails.format = readData.format;
    currentFileDetails.orientationSwapsSize = readData.orientationSwapsSize;
    currentFileDetails.loadedPixmapSize = loadedPixmap.size();
    if (currentFileDetails.baseImageSize == QSize(-1, -1)) {
        qInfo() << "QImageReader::size gave an invalid size for "
                        + currentFileDetails.fileInfo.fileName()
                        + ", using size from loaded pixmap";
        currentFileDetails.baseImageSize = currentFileDetails.loadedPixmapSize;
        // The pixmap already has the photo's orientation
        currentFileDetails.orientationSwapsSize = false;
    }

    addToCache(std::move(readData));

    // Animation detection
    currentFramePixmap = QPixmap();
    loadedMovie.setFormat("");
    loadedMovie.stop();
    loadedMovie.setFileName(currentFileDetails.fileInfo.absoluteFilePath());

    // APNG workaround
    if (loadedMovie.format() == "png") {
        loadedMovie.setFormat("apng");
        loadedMovie.setFileName(currentFileDetails.fileInfo.absoluteFilePath());
    }

    if (loadedMovie.isValid() && loadedMovie.frameCount() != 1)
        loadedMovie.start();

    currentFileDetails.isMovieLoaded = loadedMovie.state() == QMovie::Running;

    if (currentFileDetails.isMovieLoaded && currentFramePixmap.isNull())
        updateCurrentFramePixmap();

    if (!currentFileDetails.isMovieLoaded)
        if (auto device = loadedMovie.device())
            device->close();

    currentFileDetails.timeSinceLoaded.start();

    emit fileChanged();

    // One sample of the display's color space serves the preloads and the check below; a window
    // that is closing isn't asked
    const bool isShowing = isWindowShowing();
    const QColorSpace currentTargetColorSpace =
            isShowing ? getTargetColorSpace() : readData.targetColorSpace;

    requestCaching(currentTargetColorSpace);

    // The color setting changed while this file was being read, the window moved to another
    // display meanwhile, or the data came from a preload for the previous display. This only
    // converts the version on screen, so it is safe where display changes aren't followed.
    if (colorSettingChanged || (isShowing && readData.targetColorSpace != currentTargetColorSpace))
        displayChangeTimer.start();
}

void QVImageCore::closeImage()
{
    // Requests for the file being closed (e.g. deleted) no longer apply: one to come back to it,
    // and a reload of it still under way
    const QString closedFilePath = currentFileDetails.fileInfo.absoluteFilePath();
    if (isSameFilePath(queuedFilePath, closedFilePath))
        queuedFilePath.clear();
    if (waitingOnLoad && isSameFilePath(loadingFilePath, closedFilePath))
        loadingIsClosed = true;

    if (!waitingOnLoad)
        colorSpaceConversionChangedDuringLoad = false;
    currentFileDetails = getEmptyFileDetails();
    // Still busy with a load, so not an empty window to open other files in
    currentFileDetails.isLoadRequested = waitingOnLoad;
    pausedForLoad = false;
    // The turn on screen went with the photo
    currentRotation = 0;
    turnsKeptOnScreenPath.clear();
    loadEmptyPixmap();
}

void QVImageCore::loadEmptyPixmap()
{
    loadedPixmap = QPixmap();
    currentFramePixmap = QPixmap();
    loadedColorSpace = QColorSpace();
    loadedFileVersion = FileVersion();
    loadedSourceFilePath = QString();
    loadedIsSvg = false;
    loadedPixelColorSpace = QColorSpace();
    loadedSourceColorSpace = QColorSpace();
    unreadableFileImage = QImage();
    loadedMovie.stop();
    loadedMovie.setFileName("");

    emit fileChanged();
}

QVImageCore::FileDetails QVImageCore::getEmptyFileDetails()
{
    return { QFileInfo(),
             currentFileDetails.folderFileInfoList,
             currentFileDetails.loadedIndexInFolder,
             false,
             false,
             false,
             QSize(),
             QSize(),
             QElapsedTimer(),
             {} };
}

// All file logic, sorting, etc should be moved to a different class or file
QList<QVImageCore::CompatibleFile> QVImageCore::getCompatibleFiles(const QString &dirPath) const
{
    int sortMode = qvGetSettingInt(SortMode);
    QList<CompatibleFile> fileList;

    QMimeDatabase mimeDb;
    const auto &extensions = qvApp->getFileExtensionList();
    const auto &mimeTypes = qvApp->getMimeTypeNameList();

    const QMimeDatabase::MatchMode mimeMatchMode = folderMimeMatchMode();

    // skip hidden files if user wants to
    QDir::Filters filters = QDir::Files;

    auto &settingsManager = qvApp->getSettingsManager();
    if (!settingsManager.getBool("skiphidden"))
        filters |= QDir::Hidden;

    const QFileInfoList currentFolder = QDir(dirPath).entryInfoList(filters, QDir::Unsorted);
    for (const QFileInfo &fileInfo : currentFolder) {
        bool matched = false;
        const QString absoluteFilePath = fileInfo.absoluteFilePath();
        const QString fileName = fileInfo.fileName();
        for (const QString &extension : extensions) {
            if (fileName.endsWith(extension, Qt::CaseInsensitive)) {
                matched = true;
                break;
            }
        }
        QString mimeType;
        if (!matched || sortMode == 4) {
            mimeType = mimeDb.mimeTypeForFile(absoluteFilePath, mimeMatchMode).name();
            matched |= mimeTypes.contains(mimeType);
        }

        // ignore macOS ._ metadata files
        if (fileName.startsWith("._")) {
            matched = false;
        }

        if (matched)
            fileList.append(listedFile(fileInfo, sortMode, mimeType));
    }

    return fileList;
}

void QVImageCore::updateFolderInfo(QString dirPath)
{
    if (dirPath.isEmpty()) {
        dirPath = currentFileDetails.fileInfo.path();

        // No directory specified and a file is not already loaded from which we can infer one
        if (dirPath.isEmpty())
            return;
    }

    currentFileDetails.folderFileInfoList = getCompatibleFiles(dirPath);

    DirInfo dirInfo = { dirPath, currentFileDetails.folderFileInfoList.count(),
                        qvGetSettingInt(SortMode), qvGetSettingBool(SortDescending) };
    // If the current folder changed since the last image, assign a new seed for random sorting
    if (lastDirInfo != dirInfo)
        randomSortSeed = std::chrono::system_clock::now().time_since_epoch().count();
    lastDirInfo = dirInfo;

    const auto sortFn = [&]() {
        // Random, or in an order by name, date, size or type
        if (dirInfo.sortMode == 5) {
            std::shuffle(currentFileDetails.folderFileInfoList.begin(),
                         currentFileDetails.folderFileInfoList.end(),
                         std::default_random_engine(randomSortSeed));
            return;
        }
        Q_ASSERT(dirInfo.sortMode >= 0 && dirInfo.sortMode <= 4);
        if (dirInfo.sortMode < 0 || dirInfo.sortMode > 4)
            return;
        const FolderOrder order(dirInfo.sortMode, dirInfo.sortDescending);
        std::sort(currentFileDetails.folderFileInfoList.begin(),
                  currentFileDetails.folderFileInfoList.end(), std::cref(order));
    };

    sortFn();

    // Set current file index variable
    currentFileDetails.updateLoadedIndexInFolder();
}

void QVImageCore::requestCaching()
{
    if (qvGetSettingInt(PreloadingMode) == 0) {
        QVImageCore::imageCache.clear();
        return;
    }
    requestCaching(getTargetColorSpace());
}

void QVImageCore::requestCaching(const QColorSpace &targetColorSpace)
{
    int preloadingMode = qvGetSettingInt(PreloadingMode);
    if (preloadingMode == 0) {
        QVImageCore::imageCache.clear();
        return;
    }

    // Files preloaded for another display's color space have to be read again
    if (targetColorSpace != lastPreloadColorSpace) {
        lastFilesPreloaded.clear();
        lastPreloadColorSpace = targetColorSpace;
    }

    // Two images on each side in adjacent mode, so the next ones are ready (and, on a cloud drive,
    // already downloaded) by the time the user gets there.
    const int preloadingDistance = preloadingMode > 1 ? 4 : 2;
    const auto &fileList = currentFileDetails.folderFileInfoList;

    QStringList filesToPreload;
    // Nearest first, the next image before the previous one
    for (int distance = 1; distance <= preloadingDistance; distance++) {
        for (const int direction : { 1, -1 }) {
            int index = currentFileDetails.loadedIndexInFolder + direction * distance;

            // keep within index range
            if (qvGetSettingBool(LoopFoldersEnabled)) {
                if (index > fileList.length() - 1)
                    index = index - (fileList.length());
                else if (index < 0)
                    index = index + (fileList.length());
            }

            // if still out of range after looping, just cancel the cache for this index
            if (index > fileList.length() - 1 || index < 0 || fileList.isEmpty())
                continue;

            // Don't try to cache the currently loaded image, which small looping folders reach
            if (index == currentFileDetails.loadedIndexInFolder)
                continue;

            QString filePath = fileList[index].absoluteFilePath;
            if (filesToPreload.contains(filePath))
                continue;
            filesToPreload.append(filePath);

            requestCachingFile(filePath, targetColorSpace);
        }
    }
    lastFilesPreloaded = filesToPreload;
}

void QVImageCore::requestCachingFile(const QString &filePath, const QColorSpace &targetColorSpace)
{
    const FileVersion fileVersion = getFileVersion(filePath);
    QString cacheKey = getPixmapCacheKey(filePath, fileVersion, targetColorSpace);
    // A preload for another version or display, or from before a reload, doesn't count
    const unsigned reloadCount = fileReloadCounts.value(filePath);
    const QString preloadKey = getPreloadKey(cacheKey, reloadCount);

    // check if image is already loaded or requested
    if (QVImageCore::imageCache.contains(cacheKey) || lastFilesPreloaded.contains(filePath)
        || preloadFilesInProgress.contains(preloadKey))
        return;

    // Missing, or not a regular file (a named pipe would block the read); or being turned in its
    // file, which a read meanwhile might catch before the turned file takes its place (it is read
    // when it is shown)
    if (fileVersion.size < 0 || filesBeingWritten.contains(filePath))
        return;

    // A preload decodes nothing that would take more of the cache than pixels not shown may. The
    // decoded size decides where the file's header tells it: the preload reads it, off this
    // thread, as opening a file on a cloud drive can wait for it to download.
    const qint64 maxCacheCost = maxUnshownCacheCost();

    preloadFilesInProgress.append(preloadKey);
    qCDebug(lcColorSpace) << "preloading" << filePath << "for"
                          << describeColorSpace(targetColorSpace);

    auto *cacheFutureWatcher = new QFutureWatcher<ReadData>();
    connect(cacheFutureWatcher, &QFutureWatcher<ReadData>::finished, this,
            [cacheFutureWatcher, this, preloadKey]() {
                const ReadData readData = cacheFutureWatcher->result();
                const QString &path = readData.absoluteFilePath;
                // Clear the bookkeeping first: finishing a load can start the next one, which may
                // wait on another preload
                preloadFilesInProgress.removeAll(preloadKey);
                if (waitingOnPreloadKey != preloadKey) {
                    addUnshownToCache(readData);
                    cacheFutureWatcher->deleteLater();
                    return;
                }
                waitingOnPreloadKey = QString();
                // Set aside at once if another file was requested or this one was closed, without
                // looking at the file again (that can wait on a network share)
                if (!isLoadStillWanted()) {
                    finishLoad(readData);
                    cacheFutureWatcher->deleteLater();
                    return;
                }
                // The file was too large for a preload to decode, it was reloaded or rewritten
                // after this read started, or it was read for another display or setting. Read it
                // again for the load waiting on it (that result is shown as it is), or take the
                // version on disk from the cache if it is there for this display. Taken before
                // this read goes into the cache, which could push it out.
                const QColorSpace targetColorSpace = getTargetColorSpace();
                const FileVersion fileVersion = getFileVersion(path);
                if (readData.skippedForSize || readData.reloadCount != fileReloadCounts.value(path)
                    || readData.targetColorSpace != targetColorSpace
                    || readData.fileVersion != fileVersion) {
                    auto *cachedData = QVImageCore::imageCache.take(
                            getPixmapCacheKey(path, fileVersion, targetColorSpace));
                    addUnshownToCache(readData);
                    if (cachedData) {
                        const ReadData currentData = *cachedData;
                        delete cachedData;
                        finishLoad(currentData);
                    } else {
                        loadFutureWatcher.setFuture(
                                QtConcurrent::run(&QVImageCore::readFile, path, targetColorSpace,
                                                  largestDimension, fileReloadCounts.value(path)));
                    }
                } else {
                    finishLoad(readData);
                }
                cacheFutureWatcher->deleteLater();
            });

    // A file replaced before this read opens it (e.g. while it waits for a thread) isn't decoded:
    // a load of the new version doesn't wait on this preload and reads it itself
    const int svgSize = largestDimension;
    cacheFutureWatcher->setFuture(QtConcurrent::run(
            [filePath, fileVersion, targetColorSpace, svgSize, reloadCount, maxCacheCost]() {
                return readFileOfVersion(filePath, targetColorSpace, svgSize, reloadCount,
                                         &fileVersion, maxCacheCost);
            }));
}

void QVImageCore::addToCache(const ReadData &&readData)
{
    if (readData.image.isNull())
        return;

    // Read before the file was reloaded, or while it changed, so it may not show the file as it
    // is; or rendered for one window's size, which a load elsewhere shouldn't pick up
    if (readData.reloadCount != fileReloadCounts.value(readData.absoluteFilePath)
        || readData.fileVersion.size < 0 || readData.isRenderedForWindow)
        return;

    QString cacheKey = getPixmapCacheKey(readData.absoluteFilePath, readData.fileVersion,
                                         readData.targetColorSpace);
    // What a preload compares with its limit
    const qint64 cost = getCacheCost(readData.image);
    QVImageCore::imageCache.insert(cacheKey, new ReadData(std::move(readData)), cost);
}

qint64 QVImageCore::maxUnshownCacheCost()
{
    return QVImageCore::imageCache.maxCost() / 2;
}

void QVImageCore::addUnshownToCache(const ReadData &readData)
{
    // Also when a preload had to decode to know (a file measured by its size, an SVG), or a load
    // of a large image was set aside
    if (getCacheCost(readData.image) <= maxUnshownCacheCost())
        addToCache(std::move(readData));
}

QString QVImageCore::getPixmapCacheKey(const QString &absoluteFilePath,
                                       const FileVersion &fileVersion,
                                       const QColorSpace &targetColorSpace)
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    QString targetColorSpaceHash =
            QCryptographicHash::hash(targetColorSpace.iccProfile(), QCryptographicHash::Md5)
                    .toHex();
#else
    QString targetColorSpaceHash = "";
#endif
    // The version keeps a file rewritten at the same size, or replaced, from matching its old
    // pixels
    return absoluteFilePath + "\n" + QString::number(fileVersion.size) + "\n"
            + QString::number(fileVersion.modified) + "\n" + QString::number(fileVersion.inode)
            + "\n" + QString::number(fileVersion.inodeHigh) + "\n"
            + QString::number(fileVersion.device) + "\n" + targetColorSpaceHash;
}

QVImageCore::FileVersion QVImageCore::getFileVersion(const QString &filePath)
{
    FileVersion version;
#ifdef Q_OS_UNIX
    struct stat st;
    if (::stat(QFile::encodeName(filePath).constData(), &st) == 0)
        version = versionFromStat(st);
#elif defined(Q_OS_WIN)
    // Open for no access, only to read the file's identity, size and last write time. Like Qt, use
    // the extended-length form of the absolute path, so paths beyond MAX_PATH work too.
    // Paths that already use a Win32 prefix (\\?\ or \\.\) are passed through as they are.
    QString longPath = QDir::toNativeSeparators(filePath);
    if (!longPath.startsWith(QLatin1String("\\\\?\\"))
        && !longPath.startsWith(QLatin1String("\\\\.\\"))) {
        longPath =
                QDir::toNativeSeparators(QDir::cleanPath(QFileInfo(filePath).absoluteFilePath()));
        if (longPath.startsWith(QLatin1String("\\\\")))
            longPath = QLatin1String("\\\\?\\UNC\\") + longPath.mid(2);
        else
            longPath = QLatin1String("\\\\?\\") + longPath;
    }
    const std::wstring nativePath = longPath.toStdWString();
    const HANDLE handle = ::CreateFileW(
            nativePath.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle != INVALID_HANDLE_VALUE) {
        version = versionFromHandle(handle);
        ::CloseHandle(handle);
    }
#else
    const QFileInfo fileInfo(filePath);
    if (fileInfo.isFile()) {
        version.size = fileInfo.size();
        version.modified = fileInfo.lastModified().toMSecsSinceEpoch();
    }
#endif
    return version;
}

#ifdef Q_OS_UNIX
QVImageCore::FileVersion QVImageCore::getOpenFileVersion(int fileDescriptor)
{
    struct stat st;
    if (::fstat(fileDescriptor, &st) != 0)
        return {};
    return versionFromStat(st);
}

QVImageCore::FileVersion QVImageCore::versionOfStatus(const struct stat &status)
{
    return versionFromStat(status);
}
#endif

bool QVImageCore::isFileGone(const QString &filePath)
{
    if (filePath.isEmpty())
        return true;
#ifdef Q_OS_UNIX
    // Only "no such file": a folder on the way that can't be searched hides a file that is there
    struct stat st;
    if (::stat(QFile::encodeName(filePath).constData(), &st) == 0)
        return false;
    return errno == ENOENT || errno == ENOTDIR;
#else
    return !QFileInfo::exists(filePath);
#endif
}

QColorSpace QVImageCore::getTargetColorSpace() const
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    return colorSpaceConversion == 1    ? detectDisplayColorSpace()
            : colorSpaceConversion == 2 ? QColorSpace::SRgb
            : colorSpaceConversion == 3 ? QColorSpace::DisplayP3
                                        : QColorSpace();
#else
    return {};
#endif
}

QColorSpace QVImageCore::detectDisplayColorSpace() const
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    QWindow *window = static_cast<QWidget *>(parent())->window()->windowHandle();

    QByteArray profileData;
#  ifdef WIN32_LOADED
    profileData = QVWin32Functions::getIccProfileForWindow(window);
#  endif
#  ifdef COCOA_LOADED
    profileData = QVCocoaFunctions::getIccProfileForWindow(window);
#  endif
#  ifdef X11_LOADED
    profileData = QVLinuxX11Functions::getIccProfileForWindow(window);
#  endif

    if (!profileData.isEmpty()) {
        QColorSpace colorSpace = QColorSpace::fromIccProfile(profileData);
#  if QT_VERSION < QT_VERSION_CHECK(6, 7, 2)
        if (!colorSpace.isValid() && removeTinyDataTagsFromIccProfile(profileData))
            colorSpace = QColorSpace::fromIccProfile(profileData);
#  endif
        return colorSpace;
    }
#endif

    return {};
}

void QVImageCore::handleDisplayChange()
{
    // Only "Auto-detect" follows the display; the other modes convert to a fixed color space
    if (colorSpaceConversion != 1)
        return;

    displayChangeTimer.start();
}

bool QVImageCore::isWindowShowing() const
{
    // Asking a closing window for its color space would create its native window again
    const QWidget *widget = static_cast<QWidget *>(parent())->window();
    const QWindow *window = widget->windowHandle();
    return widget->isVisible() && window && window->handle();
}

void QVImageCore::refreshDisplayColorSpace()
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    // Display changes only start this in "Auto-detect"; a load can also start it after the
    // color setting changed while the file was being read
    if (!currentFileDetails.isPixmapLoaded || !isWindowShowing())
        return;

    // A load in progress checks again when it finishes, and so does a recolor in progress
    if (waitingOnLoad || recolorFutureWatcher.isRunning())
        return;

    const QColorSpace targetColorSpace = getTargetColorSpace();
    if (targetColorSpace == loadedColorSpace) {
        qCDebug(lcColorSpace) << "display color space unchanged:"
                              << describeColorSpace(targetColorSpace);
        return;
    }

    const QString filePath = currentFileDetails.fileInfo.absoluteFilePath();

    // Its orientation is being written: look again once that is done, when the file and the turn
    // on screen agree again
    if (filesBeingWritten.contains(filePath)) {
        displayChangeTimer.start();
        return;
    }

    qCDebug(lcColorSpace) << "display color space changed:" << describeColorSpace(loadedColorSpace)
                          << "->" << describeColorSpace(targetColorSpace) << "for" << filePath;

    // The file may already be converted for this display, e.g. when the window moves back. Not an
    // SVG: a cached one may be another window's size, or show a linked file as it was at another
    // time, so it is checked and rendered again instead.
    const QString cacheKey = getPixmapCacheKey(filePath, loadedFileVersion, targetColorSpace);
    const ReadData *cachedData = loadedIsSvg ? nullptr : QVImageCore::imageCache.object(cacheKey);
    if (cachedData) {
        const ReadData readData = *cachedData;
        qCDebug(lcColorSpace) << "using cached data";
        applyRecoloredData(readData);
        return;
    }

    // An SVG too slow to render would hold up later display changes as long
    const qint64 slowRender = getSlowSvgRenderMilliseconds(filePath, loadedFileVersion);
    if (loadedIsSvg && slowRender > maxSvgRenderMilliseconds) {
        qCDebug(lcColorSpace) << "the SVG took" << slowRender
                              << "ms to render, converting what is shown";
        recolorShownPixels(targetColorSpace);
        return;
    }

    recolorGeneration = loadGeneration;
#  ifdef Q_OS_UNIX
    // An SVG is rendered again at the size of the raster on screen, before rotation
    QSize svgPixelSize = currentFileDetails.loadedPixmapSize;
    if (currentRotation % 180 != 0)
        svgPixelSize.transpose();
    const QString sourceFilePath = loadedSourceFilePath.isEmpty() ? filePath : loadedSourceFilePath;
    const FileVersion shownVersion = loadedFileVersion;
    const unsigned reloadCount = fileReloadCounts.value(filePath);
    recolorFutureWatcher.setFuture(QtConcurrent::run([=]() {
        return readShownVersion(filePath, sourceFilePath, shownVersion, targetColorSpace,
                                reloadCount, svgPixelSize);
    }));
#  else
    // Reading an SVG again here would also read the files it links, which may have changed
    if (loadedIsSvg) {
        recolorShownPixels(targetColorSpace);
        return;
    }
    recolorFutureWatcher.setFuture(QtConcurrent::run(&QVImageCore::readFile, filePath,
                                                     targetColorSpace, largestDimension,
                                                     fileReloadCounts.value(filePath)));
#  endif
#endif
}

void QVImageCore::finishDisplayColorSpaceRefresh(const ReadData &readData)
{
    // Rendering this SVG again may have been slower than loading it; noted even if the result is
    // no longer wanted, as the version may be shown again, unless Reload File started over since
    if (readData.isSvg && readData.reloadCount == fileReloadCounts.value(readData.absoluteFilePath))
        noteSvgRender(readData.absoluteFilePath, readData.svgRenderVersion,
                      readData.svgRenderMilliseconds);

    if (!isWindowShowing())
        return;

    // Another file was opened, or this one was reloaded here or in another window, meanwhile.
    // Its own check may have been skipped because this read was running, so look again.
    if (waitingOnLoad || !currentFileDetails.isPixmapLoaded || recolorGeneration != loadGeneration
        || readData.absoluteFilePath != currentFileDetails.fileInfo.absoluteFilePath()
        || readData.reloadCount != fileReloadCounts.value(readData.absoluteFilePath)) {
        qCDebug(lcColorSpace) << "dropped outdated recolored data for" << readData.absoluteFilePath;
        displayChangeTimer.start();
        return;
    }

    // The window moved again while the file was being read; a failed read isn't cached, and these
    // pixels aren't shown
    if (readData.targetColorSpace != getTargetColorSpace()) {
        addUnshownToCache(readData);
        displayChangeTimer.start();
        return;
    }

    // The file was moved, deleted or became unreadable: convert what is on screen instead.
    // Checking again would only read the file again.
    if (readData.errorData.hasError) {
        qCDebug(lcColorSpace) << "could not read" << readData.absoluteFilePath
                              << "again:" << readData.errorData.errorString;
        recolorShownPixels(readData.targetColorSpace);
        return;
    }

    applyRecoloredData(readData);
}

void QVImageCore::applyRecoloredData(const ReadData &readData)
{
    // A display change only converts the version on screen and never shows another one: a file
    // that changed, went away or changed while being read keeps its pixels, converted, until
    // Reload File, as before. That also keeps the still image and animation from one version.
    if (readData.fileVersion != loadedFileVersion) {
        qCDebug(lcColorSpace) << readData.absoluteFilePath
                              << "is no longer the version on screen, converting what is shown";
        recolorShownPixels(readData.targetColorSpace);
        return;
    }

    QImage image = matchCurrentRotation(readData.image);
    const QSize shownSize = currentFileDetails.loadedPixmapSize;
    if (image.size() != shownSize) {
        // The same version rendered at another size: an SVG rasterized for another set of
        // screens. Scale the fresh raster, converted once from the file, to the size on screen
        // instead of loading again, which would reset the view.
        // Both rasters have their sides rounded to whole pixels, so scaled to the same width the
        // heights differ by at most half a pixel of each, and likewise for the heights
        const auto sameShape = [&image, &shownSize]() {
            if (image.isNull() || shownSize.isEmpty())
                return false;
            const qreal widthScale = qreal(shownSize.width()) / image.width();
            const qreal heightScale = qreal(shownSize.height()) / image.height();
            return qAbs(image.height() * widthScale - shownSize.height()) <= widthScale / 2 + 1
                    || qAbs(image.width() * heightScale - shownSize.width()) <= heightScale / 2 + 1;
        };
        if (!sameShape()) {
            recolorShownPixels(readData.targetColorSpace);
            return;
        }
        image = image.scaled(shownSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }

    // Shown at the same size as before, whatever ratio the new read came with
    image.setDevicePixelRatio(loadedPixmap.devicePixelRatio());
    loadedPixmap = QPixmap::fromImage(image);
    unreadableFileImage = QImage();
    loadedColorSpace = readData.targetColorSpace;
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    loadedPixelColorSpace = readData.image.colorSpace();
#endif
    // A still image now shows these freshly read pixels, maybe from after a Reload File in another
    // window; an animation keeps showing frames from the movie it opened
    if (currentFileDetails.isMovieLoaded)
        updateCurrentFramePixmap();
    else
        loadedReloadCount = readData.reloadCount;

    qCDebug(lcColorSpace) << "recolored" << readData.absoluteFilePath << "for"
                          << describeColorSpace(loadedColorSpace);

    addToCache(std::move(readData));

    emit loadedPixmapRecolored();

    // Preload the neighbors for this display too
    requestCaching(loadedColorSpace);
}

void QVImageCore::recolorShownPixels(const QColorSpace &targetColorSpace)
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    // Without a display profile, show the file's own colors as a load without a target would
    const QColorSpace pixelColorSpace =
            targetColorSpace.isValid() ? targetColorSpace : loadedSourceColorSpace;

    if (unreadableFileImage.isNull()) {
        unreadableFileImage = loadedPixmap.toImage();
        unreadableFileColorSpace = loadedPixelColorSpace;
    }
    if (!unreadableFileColorSpace.isValid() || !pixelColorSpace.isValid())
        return;

    QImage image = unreadableFileImage;
    image.setColorSpace(unreadableFileColorSpace);
    if (image.colorSpace() != pixelColorSpace)
        image.convertToColorSpace(pixelColorSpace);

    loadedPixmap = QPixmap::fromImage(image);
    loadedColorSpace = targetColorSpace;
    loadedPixelColorSpace = pixelColorSpace;
    // Animation frames still come from the open movie and convert from its own pixels
    if (currentFileDetails.isMovieLoaded)
        updateCurrentFramePixmap();

    qCDebug(lcColorSpace) << "recolored the shown pixels for"
                          << describeColorSpace(loadedColorSpace);
    emit loadedPixmapRecolored();
#else
    Q_UNUSED(targetColorSpace)
#endif
}

void QVImageCore::movieFrameUpdated(const QRect &rect)
{
    updateCurrentFramePixmap();
    emit animatedFrameChanged(rect);
}

void QVImageCore::updateCurrentFramePixmap()
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    if (loadedColorSpace.isValid()) {
        const QImage frame = loadedMovie.currentImage();
        const QColorSpace frameColorSpace =
                frame.colorSpace().isValid() ? frame.colorSpace() : QColorSpace(QColorSpace::SRgb);
        if (frameColorSpace != loadedColorSpace) {
            currentFramePixmap =
                    QPixmap::fromImage(convertFrameToColorSpace(frame, loadedColorSpace));
            return;
        }
    }
#endif
    currentFramePixmap = loadedMovie.currentPixmap();
}

#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0) && QT_VERSION < QT_VERSION_CHECK(6, 7, 2)
// Workaround for QTBUG-125241
bool QVImageCore::removeTinyDataTagsFromIccProfile(QByteArray &profile)
{
    const int offsetTagCount = 128;
    const qsizetype length = profile.length();
    qsizetype offset = offsetTagCount;
    char *data = profile.data();
    bool foundTinyData = false;
    // read tag count
    if (length - offset < 4)
        return false;
    quint32 tagCount = qFromBigEndian<quint32>(data + offset);
    offset += 4;
    // so we don't have to worry about overflows
    if (tagCount > 99999)
        return false;
    // loop through tags
    if (length - offset < qsizetype(tagCount * 12))
        return false;
    while (tagCount) {
        tagCount -= 1;
        const quint32 dataSize = qFromBigEndian<quint32>(data + offset + 8);
        if (dataSize >= 12) {
            // this tag is fine
            offset += 12;
            continue;
        }
        // qt will fail on this tag, remove it
        foundTinyData = true;
        if (tagCount) {
            // shift subsequent tags back
            std::memmove(data + offset, data + offset + 12, tagCount * 12);
        }
        // zero fill gap at end
        std::memset(data + offset + (tagCount * 12), 0, 12);
        // decrement tag count
        qToBigEndian(qFromBigEndian<quint32>(data + offsetTagCount) - 1, data + offsetTagCount);
    }
    return foundTinyData;
}
#endif

void QVImageCore::jumpToNextFrame()
{
    if (currentFileDetails.isMovieLoaded)
        loadedMovie.jumpToNextFrame();
}

void QVImageCore::setPaused(bool desiredState, bool byUser)
{
    // The user's choice stands; don't resume on our own after a load
    if (byUser)
        pausedForLoad = false;

    if (currentFileDetails.isMovieLoaded)
        loadedMovie.setPaused(desiredState);
}

void QVImageCore::setSpeed(int desiredSpeed)
{
    if (desiredSpeed < 0)
        desiredSpeed = 0;

    if (desiredSpeed > 1000)
        desiredSpeed = 1000;

    if (currentFileDetails.isMovieLoaded)
        loadedMovie.setSpeed(desiredSpeed);
}

void QVImageCore::rotateImage(int rotation)
{
    currentRotation += rotation;

    // normalize between 360 and 0
    currentRotation = (currentRotation % 360 + 360) % 360;
    QTransform transform;

    QImage transformedImage;
    if (currentFileDetails.isMovieLoaded) {
        transform.rotate(currentRotation);
        transformedImage = currentFramePixmap.toImage().transformed(transform);
        // Rebuilt from the movie's own frame, converted once, so it can serve as the kept
        // pixels of an unreadable file again
        unreadableFileImage = QImage();
    } else {
        transform.rotate(rotation);
        transformedImage = loadedPixmap.toImage().transformed(transform);
        // Keep the pixels of an unreadable file in the same orientation as the ones on screen
        if (!unreadableFileImage.isNull())
            unreadableFileImage = unreadableFileImage.transformed(transform);
    }

    loadedPixmap.convertFromImage(transformedImage);

    currentFileDetails.loadedPixmapSize = QSize(loadedPixmap.width(), loadedPixmap.height());
    emit updateLoadedPixmapItem();
}

QImage QVImageCore::matchCurrentRotation(const QImage &imageToRotate)
{
    if (!currentRotation)
        return imageToRotate;

    QTransform transform;
    transform.rotate(currentRotation);
    return imageToRotate.transformed(transform);
}

// Unturned, the pixmap shares the image's pixels, which the cache also holds, when they are in the
// pixmap's format already: RGB32 for opaque images, as prepareReadImage leaves them
QPixmap QVImageCore::pixmapForImage(const QImage &image, int rotation)
{
    if (!rotation)
        return QPixmap::fromImage(image);

    QTransform transform;
    transform.rotate(rotation);
    return QPixmap::fromImage(image.transformed(transform));
}

void QVImageCore::forgetFileReads(const QString &filePath)
{
    const QString keyPrefix = filePath + "\n";
    const auto cacheKeys = QVImageCore::imageCache.keys();
    for (const QString &key : cacheKeys) {
        if (key.startsWith(keyPrefix))
            QVImageCore::imageCache.remove(key);
    }
    // Reads under way don't go into the cache, and a load waiting on one reads again
    fileReloadCounts[filePath]++;
}

void QVImageCore::beginFileWrite(const QString &filePath)
{
    filesBeingWritten.insert(filePath);
    forgetFileReads(filePath);
}

void QVImageCore::endFileWrite(const QString &filePath)
{
    filesBeingWritten.remove(filePath);
    // Reads that started before the turned file took its place may show it as it was
    forgetFileReads(filePath);
}

bool QVImageCore::isFileBeingWritten(const QString &filePath)
{
    return filesBeingWritten.contains(filePath);
}

void QVImageCore::setFileWriteWaiter(std::function<void(const QString &)> waiter)
{
    fileWriteWaiter = std::move(waiter);
}

void QVImageCore::keepTurnsOnScreen(const QString &filePath)
{
    // Only for the photo shown: its turns are on its pixels
    if (currentFileDetails.isPixmapLoaded
        && isSameFilePath(filePath, currentFileDetails.fileInfo.absoluteFilePath()))
        turnsKeptOnScreenPath = currentFileDetails.fileInfo.absoluteFilePath();
}

void QVImageCore::keptTurnsRenamed(const QString &oldPath, const QString &newPath)
{
    if (!turnsKeptOnScreenPath.isEmpty() && isSameFilePath(turnsKeptOnScreenPath, oldPath))
        turnsKeptOnScreenPath = QFileInfo(newPath).absoluteFilePath();
}

void QVImageCore::fileTurned(const QString &filePath, int quarterTurns, const FileVersion &version)
{
    // Only the still image on screen: an animation's file is never turned
    if (!currentFileDetails.isPixmapLoaded || currentFileDetails.isMovieLoaded
        || !isSameFilePath(filePath, currentFileDetails.fileInfo.absoluteFilePath()))
        return;

    // The pixels stay as they are on screen; the file now has these turns
    currentRotation = ((currentRotation - quarterTurns * 90) % 360 + 360) % 360;
    loadedFileVersion = version;
    // Read as the file is now: coming back to it before another photo shows keeps it as it is
    loadedReloadCount = fileReloadCounts.value(filePath);
    if (quarterTurns % 2 != 0)
        currentFileDetails.orientationSwapsSize = !currentFileDetails.orientationSwapsSize;
    // Its size can change with its orientation
    currentFileDetails.fileInfo.refresh();
}

// TODO: Remove this function---extremely inefficient
QPixmap QVImageCore::matchCurrentRotation(const QPixmap &pixmapToRotate)
{
    if (!currentRotation)
        return pixmapToRotate;

    return QPixmap::fromImage(matchCurrentRotation(pixmapToRotate.toImage()));
}

QPixmap QVImageCore::scaleExpensively(const int desiredWidth, const int desiredHeight)
{
    return scaleExpensively(QSizeF(desiredWidth, desiredHeight));
}

QPixmap QVImageCore::scaleExpensively(const QSizeF desiredSize)
{
    if (!currentFileDetails.isPixmapLoaded)
        return QPixmap();

    QSize size = QSize(loadedPixmap.width(), loadedPixmap.height());
    size.scale(desiredSize.toSize(), Qt::KeepAspectRatio);

    // Get the current frame of the animation if this is an animation
    QPixmap relevantPixmap;
    if (!currentFileDetails.isMovieLoaded) {
        relevantPixmap = loadedPixmap;
    } else {
        relevantPixmap = currentFramePixmap;
        relevantPixmap = matchCurrentRotation(relevantPixmap);
    }

    // If we are really close to the original size, just return the original
    if (abs(desiredSize.width() - relevantPixmap.width()) < 1
        && abs(desiredSize.height() - relevantPixmap.height()) < 1) {
        return relevantPixmap;
    }

    return relevantPixmap.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    ;
}

void QVImageCore::settingsUpdated()
{
    auto &settingsManager = qvApp->getSettingsManager();

    // preloading mode
    // Cost is in KiB
    switch (qvGetSettingInt(PreloadingMode)) {
    case 0: {
        QVImageCore::imageCache.setMaxCost(0);
        break;
    }
    case 1: {
        // Room for the shown image and two on each side, about 80 MB (a 20 MP photo) each
        QVImageCore::imageCache.setMaxCost(409600);
        break;
    }
    case 2: {
        QVImageCore::imageCache.setMaxCost(2048000);
        break;
    }
    default:
        Q_ASSERT(false);
    }

    // update folder info to reflect new settings (e.g. sort order)
    updateFolderInfo();

    bool changedImagePreprocessing = false;

    // colorspaceconversion
    if (colorSpaceConversion != qvGetSettingInt(ColorSpaceConversion)) {
        colorSpaceConversion = qvGetSettingInt(ColorSpaceConversion);
        changedImagePreprocessing = true;
    }

    // A load in progress keeps the old setting; check again when it finishes (or, if the user goes
    // back to the image shown, when the load is set aside)
    if (changedImagePreprocessing && waitingOnLoad)
        colorSpaceConversionChangedDuringLoad = true;
    else if (changedImagePreprocessing && currentFileDetails.isPixmapLoaded)
        loadFile(currentFileDetails.fileInfo.absoluteFilePath());
}

void QVImageCore::FileDetails::updateLoadedIndexInFolder()
{
    loadedIndexInFolder = indexInFolder(fileInfo);
}

int QVImageCore::FileDetails::indexInFolder(const QFileInfo &file) const
{
    const QString targetPath = file.absoluteFilePath().normalized(QString::NormalizationForm_D);
    for (int i = 0; i < folderFileInfoList.length(); i++) {
        // Compare absoluteFilePath first because it's way faster, but double-check with
        // QFileInfo::operator== because it respects file system case sensitivity rules
        QString candidatePath =
                folderFileInfoList[i].absoluteFilePath.normalized(QString::NormalizationForm_D);
        if (candidatePath.compare(targetPath, Qt::CaseInsensitive) == 0
            && QFileInfo(folderFileInfoList[i].absoluteFilePath) == file) {
            return i;
        }
    }
    return -1;
}
