#include "photoresize.h"

#include <QBuffer>
#include <QColorSpace>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QImageWriter>
#include <QPainter>
#include <QtMath>

namespace PhotoResize {

namespace {

// How big a JPEG of the quality is next to a camera's own (about quality 92)
qreal qualityFactor(Quality quality)
{
    switch (quality) {
    case Quality::Best:
        return 1.15;
    case Quality::High:
        return 0.72;
    case Quality::Medium:
        return 0.5;
    }
    return 0.72;
}

bool isLossyQuality(const QByteArray &format)
{
    return format == "jpeg" || format == "heic";
}

} // namespace

QByteArray normalizedFormat(const QByteArray &format)
{
    const QByteArray key = format.toLower();
    if (key == "jpg")
        return QByteArrayLiteral("jpeg");
    if (key == "tif")
        return QByteArrayLiteral("tiff");
    if (key == "heif")
        return QByteArrayLiteral("heic");
    return key;
}

Photo readPhoto(const QString &path)
{
    Photo photo;
    const QFileInfo info(path);
    photo.path = info.absoluteFilePath();
    photo.fileName = info.fileName();
    photo.baseName = info.completeBaseName();
    photo.suffix = info.suffix();
    photo.bytes = info.size();
    QImageReader reader(path);
    reader.setAutoTransform(true);
    photo.format = normalizedFormat(reader.format());
    QSize size = reader.size();
    if (reader.transformation() & QImageIOHandler::TransformationRotate90)
        size.transpose();
    photo.size = size;
    const bool vector = photo.format == "svg" || photo.format == "svgz";
    const bool animated = reader.supportsAnimation() && reader.imageCount() > 1;
    photo.resizable =
            !photo.format.isEmpty() && size.isValid() && !size.isEmpty() && !vector && !animated;
    return photo;
}

int jpegQuality(Quality quality)
{
    switch (quality) {
    case Quality::Best:
        return 95;
    case Quality::High:
        return 85;
    case Quality::Medium:
        return 70;
    }
    return 85;
}

QSize targetSize(const QSize &original, const Settings &settings)
{
    if (original.isEmpty())
        return original;
    const qreal longEdge = qMax(original.width(), original.height());
    qreal scale = 1;
    switch (settings.preset) {
    case Preset::Half:
        scale = 0.5;
        break;
    case Preset::Long2048:
        scale = 2048 / longEdge;
        break;
    case Preset::Long1080:
        scale = 1080 / longEdge;
        break;
    case Preset::Custom:
        scale = settings.unit == Unit::Percent ? settings.customValue / 100.0
                                               : settings.customValue / longEdge;
        break;
    }
    if (scale >= 1 || scale <= 0)
        return original;
    QSize target(qMax(1, qRound(original.width() * scale)),
                 qMax(1, qRound(original.height() * scale)));
    // The long edge is exactly what was asked for, whichever way the other rounds
    if (settings.preset == Preset::Long2048 || settings.preset == Preset::Long1080
        || (settings.preset == Preset::Custom && settings.unit == Unit::Pixels)) {
        const int edge = settings.preset == Preset::Long2048
                ? 2048
                : (settings.preset == Preset::Long1080 ? 1080 : settings.customValue);
        if (original.width() >= original.height())
            target.setWidth(edge);
        else
            target.setHeight(edge);
    }
    return target;
}

bool shrinks(const Photo &photo, const Settings &settings)
{
    return photo.resizable && targetSize(photo.size, settings) != photo.size;
}

bool canKeepFormat(const QByteArray &format)
{
    const QByteArray key = normalizedFormat(format);
#ifdef COCOA_LOADED
    if (key == "heic" || key == "tiff")
        return true;
#endif
    return key == "jpeg" || key == "png";
}

bool keepsMetadata()
{
#ifdef COCOA_LOADED
    return true;
#else
    return false;
#endif
}

bool isJpeg(const QByteArray &format)
{
    return normalizedFormat(format) == "jpeg";
}

bool isLossy(const QByteArray &format)
{
    return isLossyQuality(normalizedFormat(format));
}

QByteArray outputFormat(const Photo &photo, const Settings &settings)
{
    if (settings.toJpeg || !canKeepFormat(photo.format))
        return QByteArrayLiteral("jpeg");
    return normalizedFormat(photo.format);
}

QString outputSuffix(const Photo &photo, const Settings &settings)
{
    if (isJpeg(outputFormat(photo, settings)) && !isJpeg(photo.format))
        return QStringLiteral("jpg");
    return photo.suffix;
}

QString copyWord()
{
    //: Goes in the name of a smaller copy of a photo, in brackets after the photo's own name:
    //: "IMG_4203 (smaller).jpg", then "IMG_4203 (smaller 2).jpg" if that name is taken
    return QCoreApplication::translate("BomResizeWindow", "smaller");
}

QString copyFileName(const QString &baseName, const QString &suffix, int number)
{
    const QString word = copyWord();
    const QString tag = number <= 1 ? word : QStringLiteral("%1 %2").arg(word).arg(number);
    QString name = QStringLiteral("%1 (%2)").arg(baseName, tag);
    if (!suffix.isEmpty())
        name += QLatin1Char('.') + suffix;
    return name;
}

QString copyName(const Photo &photo, const Settings &settings,
                 const std::function<bool(const QString &)> &taken)
{
    const QString suffix = outputSuffix(photo, settings);
    for (int i = 1; i < 10000; ++i) {
        const QString name = copyFileName(photo.baseName, suffix, i);
        if (!taken || !taken(name))
            return name;
    }
    return {};
}

QString copyName(const Photo &photo, const Settings &settings)
{
    const QDir folder = QFileInfo(photo.path).absoluteDir();
    return copyName(photo, settings, [&folder](const QString &name) {
        const QFileInfo info(folder.filePath(name));
        // A dangling link takes the name too
        return info.exists() || info.isSymLink();
    });
}

qint64 estimatedBytes(const Photo &photo, const Settings &settings)
{
    const QSize target = targetSize(photo.size, settings);
    const QByteArray format = outputFormat(photo, settings);
    const qreal pixels = qreal(target.width()) * target.height();
    const qreal originalPixels = qMax<qreal>(1, qreal(photo.size.width()) * photo.size.height());
    const qreal ratio = pixels / originalPixels;
    // A photo turned into a JPEG: a camera JPEG's bytes per pixel
    if (isJpeg(format) && !isJpeg(photo.format))
        return qint64(pixels * 0.42 * qualityFactor(settings.quality));
    if (isLossyQuality(format))
        return qint64(photo.bytes * qPow(ratio, 0.9) * qualityFactor(settings.quality));
    return qint64(photo.bytes * qPow(ratio, 0.95));
}

Output outputFor(const Photo &photo, const Settings &settings)
{
    Output output;
    output.size = targetSize(photo.size, settings);
    output.format = outputFormat(photo, settings);
    output.quality = jpegQuality(settings.quality);
    return output;
}

QSize fittedSize(const QSize &shown, const QSize &wanted)
{
    if (wanted.isEmpty() || shown.isEmpty())
        return wanted;
    // The same shape, give or take the rounding of an edge
    const qint64 cross =
            qAbs(qint64(shown.width()) * wanted.height() - qint64(shown.height()) * wanted.width());
    if (cross <= qMax(shown.width(), shown.height()))
        return wanted;
    // Another photo now: its own shape within the size, never larger than it is
    const QSize fitted = shown.scaled(wanted, Qt::KeepAspectRatio);
    return fitted.width() > shown.width() ? shown : fitted.expandedTo(QSize(1, 1));
}

QByteArray encodeWithQt(const QString &source, const Output &output, QString *error)
{
    QImageReader reader(source);
    reader.setAutoTransform(true);
    // The reader scales before it turns the photo
    const bool swaps = reader.transformation() & QImageIOHandler::TransformationRotate90;
    QSize shown = reader.size();
    if (swaps)
        shown.transpose();
    const QSize target = fittedSize(shown, output.size);
    if (target.isValid())
        reader.setScaledSize(swaps ? target.transposed() : target);
    QImage image = reader.read();
    if (image.isNull()) {
        if (error)
            *error = reader.errorString();
        return {};
    }
    if (target.isValid() && image.size() != target)
        image = image.scaled(target, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    const QByteArray format = normalizedFormat(output.format);
    if (format == "jpeg" && image.hasAlphaChannel()) {
        // A JPEG has no transparency: what was see-through shows white, not black
        QImage opaque(image.size(), QImage::Format_RGB32);
        opaque.setColorSpace(image.colorSpace());
        opaque.fill(Qt::white);
        QPainter painter(&opaque);
        painter.drawImage(0, 0, image);
        painter.end();
        image = opaque;
    }
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    QImageWriter writer(&buffer, format);
    if (isLossyQuality(format))
        writer.setQuality(output.quality);
    if (!writer.write(image)) {
        if (error)
            *error = writer.errorString();
        return {};
    }
    return buffer.data();
}

QByteArray encode(const QString &source, const Output &output, QString *error)
{
#ifdef COCOA_LOADED
    QString imageIOError;
    QByteArray data = encodeWithImageIO(source, output, &imageIOError);
    if (!data.isEmpty())
        return data;
    // What ImageIO can't read (a kind only a Qt plugin knows), Qt may; Qt can't write HEIC or TIFF
    const QByteArray format = normalizedFormat(output.format);
    if (format == "jpeg" || format == "png") {
        data = encodeWithQt(source, output, nullptr);
        if (!data.isEmpty())
            return data;
    }
    if (error)
        *error = imageIOError;
    return {};
#else
    return encodeWithQt(source, output, error);
#endif
}

} // namespace PhotoResize
