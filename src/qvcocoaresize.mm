#include "photoresize.h"

#include <QCoreApplication>

#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>

// Resize…'s macOS part (spec §6.15): the smaller photo made by ImageIO, keeping what the photo
// says about itself. Needs no window, so a test without windows can link it.

namespace {

// Releases a Core Foundation object when it goes out of scope
template <typename Ref>
class Owned
{
public:
    explicit Owned(Ref ref = nullptr) : ref(ref) { }
    ~Owned()
    {
        if (ref)
            CFRelease(ref);
    }
    Owned(const Owned &) = delete;
    Owned &operator=(const Owned &) = delete;

    void reset(Ref other)
    {
        if (ref)
            CFRelease(ref);
        ref = other;
    }
    Ref get() const { return ref; }
    explicit operator bool() const { return ref != nullptr; }

private:
    Ref ref;
};

CFStringRef typeIdentifier(const QByteArray &format)
{
    if (format == "jpeg")
        return CFSTR("public.jpeg");
    if (format == "png")
        return CFSTR("public.png");
    if (format == "heic")
        return CFSTR("public.heic");
    if (format == "tiff")
        return CFSTR("public.tiff");
    return nullptr;
}

bool hasAlpha(CGImageRef image)
{
    switch (CGImageGetAlphaInfo(image)) {
    case kCGImageAlphaNone:
    case kCGImageAlphaNoneSkipFirst:
    case kCGImageAlphaNoneSkipLast:
        return false;
    default:
        return true;
    }
}

// The image drawn at exactly size, in its own colour space where that is RGB or grey (sRGB
// otherwise), and on white when it is to lose its transparency (a JPEG has none). Null on failure.
CGImageRef redrawn(CGImageRef image, const QSize &size, bool onWhite)
{
    CGColorSpaceRef space = CGImageGetColorSpace(image);
    const CGColorSpaceModel model = space ? CGColorSpaceGetModel(space) : kCGColorSpaceModelUnknown;
    const bool keepAlpha = hasAlpha(image) && !onWhite;
    const bool grey = model == kCGColorSpaceModelMonochrome && !keepAlpha;
    Owned<CGColorSpaceRef> fallback;
    if (!grey && model != kCGColorSpaceModelRGB) {
        fallback.reset(CGColorSpaceCreateWithName(kCGColorSpaceSRGB));
        space = fallback.get();
    }
    const CGBitmapInfo info = grey
            ? kCGImageAlphaNone
            : (keepAlpha ? kCGImageAlphaPremultipliedLast : kCGImageAlphaNoneSkipLast);
    Owned<CGContextRef> context(CGBitmapContextCreate(nullptr, size_t(size.width()),
                                                      size_t(size.height()), 8, 0, space, info));
    if (!context)
        return nullptr;
    const CGRect rect = CGRectMake(0, 0, size.width(), size.height());
    if (!keepAlpha) {
        if (grey)
            CGContextSetGrayFillColor(context.get(), 1, 1);
        else
            CGContextSetRGBFillColor(context.get(), 1, 1, 1, 1);
        CGContextFillRect(context.get(), rect);
    }
    CGContextSetInterpolationQuality(context.get(), kCGInterpolationHigh);
    CGContextDrawImage(context.get(), rect, image);
    return CGBitmapContextCreateImage(context.get());
}

QString notReadable()
{
    return QCoreApplication::translate("BomResizer", "This photo couldn't be read.");
}

QString notWritten()
{
    return QCoreApplication::translate("BomResizer", "The smaller photo couldn't be made.");
}

} // namespace

bool PhotoResize::imageIOCanRead(const QString &path)
{
    @autoreleasepool {
        NSURL *url = [NSURL fileURLWithPath:path.toNSString()];
        Owned<CGImageSourceRef> imageSource(
                CGImageSourceCreateWithURL(static_cast<CFURLRef>(url), nullptr));
        return imageSource && CGImageSourceGetType(imageSource.get())
                && CGImageSourceGetCount(imageSource.get()) > 0;
    }
}

QByteArray PhotoResize::encodeOnMac(const QString &source, const Output &output, QString *error,
                                    bool *metadataKept)
{
    QString imageIOError;
    QByteArray data = encodeWithImageIO(source, output, &imageIOError, metadataKept);
    if (!data.isEmpty())
        return data;
    // What ImageIO can't read (a kind only a Qt plugin knows), Qt may, without the metadata; Qt
    // can't write HEIC or TIFF
    const QByteArray format = normalizedFormat(output.format);
    if (format == "jpeg" || format == "png") {
        data = encodeWithQt(source, output, nullptr, metadataKept);
        if (!data.isEmpty())
            return data;
    }
    if (error)
        *error = imageIOError;
    return {};
}

void PhotoResize::withAutoreleasePool(const std::function<void()> &work)
{
    @autoreleasepool {
        work();
    }
}

QByteArray PhotoResize::encodeWithImageIO(const QString &source, const Output &output,
                                          QString *error, bool *metadataKept)
{
    if (metadataKept)
        *metadataKept = false;
    @autoreleasepool {
        const QByteArray format = normalizedFormat(output.format);
        CFStringRef type = typeIdentifier(format);
        if (!type || output.size.isEmpty()) {
            if (error)
                *error = notWritten();
            return {};
        }

        NSURL *url = [NSURL fileURLWithPath:source.toNSString()];
        Owned<CGImageSourceRef> imageSource(
                CGImageSourceCreateWithURL(static_cast<CFURLRef>(url), nullptr));
        if (!imageSource || CGImageSourceGetCount(imageSource.get()) == 0) {
            if (error)
                *error = notReadable();
            return {};
        }
        size_t index = 0;
        if (@available(macOS 10.14, *))
            index = CGImageSourceGetPrimaryImageIndex(imageSource.get());

        // What the photo says about itself (EXIF: when it was taken, the camera; GPS: where;
        // TIFF; IPTC), and its size as it shows
        Owned<CFDictionaryRef> sourceProperties(
                CGImageSourceCopyPropertiesAtIndex(imageSource.get(), index, nullptr));
        NSDictionary *read = static_cast<NSDictionary *>(sourceProperties.get());
        QSize shown([read[static_cast<id>(kCGImagePropertyPixelWidth)] intValue],
                    [read[static_cast<id>(kCGImagePropertyPixelHeight)] intValue]);
        if ([read[static_cast<id>(kCGImagePropertyOrientation)] intValue] >= 5)
            shown.transpose();
        // Exactly the size the window said (ImageIO may round the short edge the other way), but
        // for a photo that changed since, its own shape, never larger than it is
        QSize target = shown.isEmpty() ? output.size : fittedSize(shown, output.size);

        // The photo at the size, turned as it shows: never its embedded preview, always the image
        const int longEdge = qMax(target.width(), target.height());
        NSDictionary *options = @{
            static_cast<id>(kCGImageSourceCreateThumbnailFromImageAlways) : @YES,
            static_cast<id>(kCGImageSourceCreateThumbnailWithTransform) : @YES,
            static_cast<id>(kCGImageSourceThumbnailMaxPixelSize) : @(longEdge),
            static_cast<id>(kCGImageSourceShouldCacheImmediately) : @YES,
        };
        Owned<CGImageRef> image(CGImageSourceCreateThumbnailAtIndex(
                imageSource.get(), index, static_cast<CFDictionaryRef>(options)));
        if (!image) {
            if (error)
                *error = notReadable();
            return {};
        }
        // The target exactly, and a JPEG on white where the photo was see-through. A photo whose
        // size its properties don't say keeps the thumbnail's shape, never larger.
        const QSize made(int(CGImageGetWidth(image.get())), int(CGImageGetHeight(image.get())));
        if (shown.isEmpty())
            target = fittedSize(made, output.size);
        const bool flatten = format == "jpeg" && hasAlpha(image.get());
        if (made != target || flatten) {
            image.reset(redrawn(image.get(), target, flatten));
            if (!image) {
                if (error)
                    *error = notWritten();
                return {};
            }
        }

        // What the photo says about itself, now upright at its new size. The pixel sizes are the
        // image's own.
        NSMutableDictionary *properties = sourceProperties
                ? [[static_cast<NSDictionary *>(sourceProperties.get()) mutableCopy] autorelease]
                : [NSMutableDictionary dictionary];
        for (CFStringRef key :
             { kCGImagePropertyPixelWidth, kCGImagePropertyPixelHeight, kCGImagePropertyDepth,
               kCGImagePropertyHasAlpha, kCGImagePropertyColorModel, kCGImagePropertyProfileName })
            [properties removeObjectForKey:static_cast<id>(key)];
        properties[static_cast<id>(kCGImagePropertyOrientation)] = @1;
        NSDictionary *tiff = properties[static_cast<id>(kCGImagePropertyTIFFDictionary)];
        if ([tiff isKindOfClass:[NSDictionary class]]) {
            NSMutableDictionary *upright = [[tiff mutableCopy] autorelease];
            upright[static_cast<id>(kCGImagePropertyTIFFOrientation)] = @1;
            properties[static_cast<id>(kCGImagePropertyTIFFDictionary)] = upright;
        }
        NSDictionary *exif = properties[static_cast<id>(kCGImagePropertyExifDictionary)];
        if ([exif isKindOfClass:[NSDictionary class]]) {
            NSMutableDictionary *sized = [[exif mutableCopy] autorelease];
            sized[static_cast<id>(kCGImagePropertyExifPixelXDimension)] =
                    @(CGImageGetWidth(image.get()));
            sized[static_cast<id>(kCGImagePropertyExifPixelYDimension)] =
                    @(CGImageGetHeight(image.get()));
            properties[static_cast<id>(kCGImagePropertyExifDictionary)] = sized;
        }
        if (isLossy(format)) {
            properties[static_cast<id>(kCGImageDestinationLossyCompressionQuality)] =
                    @(qBound(1, output.quality, 100) / 100.0);
        }

        NSMutableData *data = [NSMutableData data];
        Owned<CGImageDestinationRef> destination(CGImageDestinationCreateWithData(
                static_cast<CFMutableDataRef>(data), type, 1, nullptr));
        if (!destination) {
            if (error)
                *error = notWritten();
            return {};
        }
        CGImageDestinationAddImage(destination.get(), image.get(),
                                   static_cast<CFDictionaryRef>(properties));
        if (!CGImageDestinationFinalize(destination.get()) || data.length == 0) {
            if (error)
                *error = notWritten();
            return {};
        }
        if (metadataKept)
            *metadataKept = true;
        return QByteArray(static_cast<const char *>(data.bytes), int(data.length));
    }
}
