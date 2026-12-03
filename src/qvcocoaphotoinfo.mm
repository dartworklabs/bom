#include "qvcocoafunctions.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QPointer>

#include <cmath>
#include <memory>

#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
// Declarations only: Core Location and MapKit are loaded the first time a place is looked up
// (loadSystemFramework), so they cost nothing at launch, and nothing here links to their symbols
#import <CoreLocation/CoreLocation.h>
#import <MapKit/MapKit.h>

// The photo info panel's macOS parts (spec §6.3): metadata through ImageIO, dates through
// NSDateFormatter, place names through MapKit or Core Location. Apart from qvcocoafunctions.mm,
// which works with windows, so a test without windows can link it.

namespace {

QString stringValue(CFDictionaryRef dictionary, CFStringRef key)
{
    if (!dictionary)
        return {};
    const void *value = CFDictionaryGetValue(dictionary, key);
    if (!value || CFGetTypeID(value) != CFStringGetTypeID())
        return {};
    return QString::fromCFString(static_cast<CFStringRef>(value));
}

bool numberValue(CFDictionaryRef dictionary, CFStringRef key, double *number)
{
    if (!dictionary)
        return false;
    const void *value = CFDictionaryGetValue(dictionary, key);
    if (!value || CFGetTypeID(value) != CFNumberGetTypeID())
        return false;
    return CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberDoubleType, number);
}

CFDictionaryRef dictionaryValue(CFDictionaryRef dictionary, CFStringRef key)
{
    if (!dictionary)
        return nullptr;
    const void *value = CFDictionaryGetValue(dictionary, key);
    if (!value || CFGetTypeID(value) != CFDictionaryGetTypeID())
        return nullptr;
    return static_cast<CFDictionaryRef>(value);
}

// A GPS coordinate in degrees, south and west negative: EXIF keeps the hemisphere in a separate
// reference ("S", "W"); a writer that stored a signed number without one keeps its sign
bool coordinate(CFDictionaryRef gps, CFStringRef valueKey, CFStringRef referenceKey,
                const char *negativeReference, double limit, double *degrees)
{
    double value = 0;
    if (!numberValue(gps, valueKey, &value) || !std::isfinite(value))
        return false;
    const QString reference = stringValue(gps, referenceKey).trimmed().toUpper();
    if (!reference.isEmpty())
        value = reference == QLatin1String(negativeReference) ? -std::fabs(value)
                                                              : std::fabs(value);
    if (std::fabs(value) > limit)
        return false;
    *degrees = value;
    return true;
}

bool loadSystemFramework(NSString *name)
{
    NSString *path = [NSString stringWithFormat:@"/System/Library/Frameworks/%@.framework", name];
    NSBundle *bundle = [NSBundle bundleWithPath:path];
    return bundle && [bundle load];
}

// Core Location, and MapKit where it has the reverse-geocoding request, loaded once from the thread
// that first needs them: the metadata reader's worker when it finds a place in a photo, so the GUI
// thread doesn't wait for them when it looks the place up a moment later
bool loadGeocodingFrameworks()
{
    static const bool loaded = []() {
        @autoreleasepool {
            const bool hasCoreLocation = loadSystemFramework(@"CoreLocation");
#if defined(__MAC_26_0) && __MAC_OS_X_VERSION_MAX_ALLOWED >= __MAC_26_0
            if (@available(macOS 26.0, *))
                loadSystemFramework(@"MapKit");
#endif
            return hasCoreLocation;
        }
    }();
    return loaded;
}

// Hands a place name to the panel on the GUI thread, whichever thread the answer came on
void deliverPlace(const std::function<void(const QString &)> &done, const QString &place)
{
    if (QCoreApplication *app = QCoreApplication::instance())
        QMetaObject::invokeMethod(app, [done, place]() { done(place); }, Qt::QueuedConnection);
}

// Holds the +1 an Objective-C object was created with (this file doesn't use ARC) until the last
// copy of what holds it goes: a lookup's request stays alive for its answer and for a cancel
class RetainedObject
{
public:
    explicit RetainedObject(id object) : object(object) { }
    ~RetainedObject() { [object release]; }
    RetainedObject(const RetainedObject &) = delete;
    RetainedObject &operator=(const RetainedObject &) = delete;
    id get() const { return object; }

private:
    id object;
};

// "Seoul, South Korea": the place's city (or the nearest named area) and its country
QString cityAndCountry(NSString *city, NSString *country)
{
    const QString cityName = QString::fromNSString(city).trimmed();
    const QString countryName = QString::fromNSString(country).trimmed();
    if (cityName.isEmpty())
        return countryName;
    if (countryName.isEmpty() || countryName == cityName)
        return cityName;
    return cityName + QStringLiteral(", ") + countryName;
}

} // namespace

PhotoMetadata QVCocoaFunctions::readPhotoMetadata(const QString &path)
{
    PhotoMetadata metadata;
    if (path.isEmpty())
        return metadata;

    @autoreleasepool {
        NSURL *url = [NSURL fileURLWithPath:path.toNSString()];
        // The file's properties only: no pixels decoded, nothing kept in ImageIO's cache
        NSDictionary *options = @{(id)kCGImageSourceShouldCache : @NO};
        CGImageSourceRef source =
                CGImageSourceCreateWithURL((CFURLRef)url, (CFDictionaryRef)options);
        if (!source)
            return metadata;
        size_t index = 0;
        if (@available(macOS 10.14, *))
            index = CGImageSourceGetPrimaryImageIndex(source);
        CFDictionaryRef properties =
                CGImageSourceCopyPropertiesAtIndex(source, index, (CFDictionaryRef)options);
        CFRelease(source);
        if (!properties)
            return metadata;

        // When it was taken, with its offset from UTC where the camera wrote one
        // ("OffsetTimeOriginal" spelled out: ImageIO's constant for it needs macOS 10.15)
        const CFDictionaryRef exif = dictionaryValue(properties, kCGImagePropertyExifDictionary);
        metadata.taken = PhotoMetadataText::takenDateTime(
                stringValue(exif, kCGImagePropertyExifDateTimeOriginal),
                stringValue(exif, CFSTR("OffsetTimeOriginal")), &metadata.takenHasOffset);

        const CFDictionaryRef tiff = dictionaryValue(properties, kCGImagePropertyTIFFDictionary);
        metadata.camera =
                PhotoMetadataText::cameraName(stringValue(tiff, kCGImagePropertyTIFFMake),
                                              stringValue(tiff, kCGImagePropertyTIFFModel));

        // Where: wherever the photo gives a latitude and a longitude, 0, 0 included, unless the
        // receiver said it had no fix ("V", void)
        const CFDictionaryRef gps = dictionaryValue(properties, kCGImagePropertyGPSDictionary);
        double latitude = 0;
        double longitude = 0;
        if (gps && stringValue(gps, kCGImagePropertyGPSStatus).trimmed() != QLatin1String("V")
            && coordinate(gps, kCGImagePropertyGPSLatitude, kCGImagePropertyGPSLatitudeRef, "S", 90,
                          &latitude)
            && coordinate(gps, kCGImagePropertyGPSLongitude, kCGImagePropertyGPSLongitudeRef, "W",
                          180, &longitude)) {
            metadata.hasLocation = true;
            metadata.latitude = latitude;
            metadata.longitude = longitude;
            // Its name will be looked up: load what does that here, off the GUI thread
            loadGeocodingFrameworks();
        }

        CFRelease(properties);
    }
    return metadata;
}

QString QVCocoaFunctions::formatDateTime(const QDateTime &dateTime, const QString &language)
{
    if (!dateTime.isValid())
        return {};

    @autoreleasepool {
        // The clock time the QDateTime holds, as it reads in its own zone or offset: put it on a
        // UTC calendar and format it in UTC, so neither this Mac's time zone nor daylight saving
        // moves it
        NSTimeZone *utc = [NSTimeZone timeZoneForSecondsFromGMT:0];
        NSCalendar *calendar = [[[NSCalendar alloc]
                initWithCalendarIdentifier:NSCalendarIdentifierGregorian] autorelease];
        calendar.timeZone = utc;
        NSDateComponents *components = [[[NSDateComponents alloc] init] autorelease];
        const QDate date = dateTime.date();
        const QTime time = dateTime.time();
        components.year = date.year();
        components.month = date.month();
        components.day = date.day();
        components.hour = time.hour();
        components.minute = time.minute();
        components.second = time.second();
        NSDate *instant = [calendar dateFromComponents:components];
        if (!instant)
            return {};

        // The app's language, not the system's region, so the date reads like the words around it
        NSDateFormatter *formatter = [[[NSDateFormatter alloc] init] autorelease];
        formatter.locale = [NSLocale localeWithLocaleIdentifier:language.toNSString()];
        formatter.timeZone = utc;
        formatter.dateStyle = NSDateFormatterLongStyle;
        formatter.timeStyle = NSDateFormatterShortStyle;
        return QString::fromNSString([formatter stringFromDate:instant]);
    }
}

std::function<void()>
QVCocoaFunctions::reverseGeocode(double latitude, double longitude, const QString &language,
                                 const std::function<void(const QString &)> &done)
{
    Class locationClass = loadGeocodingFrameworks() ? NSClassFromString(@"CLLocation") : nil;
    if (!locationClass) {
        deliverPlace(done, {});
        return []() {};
    }

    @autoreleasepool {
        CLLocation *location =
                [[(CLLocation *)[locationClass alloc] initWithLatitude:latitude
                                                             longitude:longitude] autorelease];
        NSLocale *locale = [NSLocale localeWithLocaleIdentifier:language.toNSString()];
        const std::function<void(const QString &)> finish = done;

#if defined(__MAC_26_0) && __MAC_OS_X_VERSION_MAX_ALLOWED >= __MAC_26_0
        // macOS 26 has MapKit's request; Core Location's geocoder is deprecated there
        if (@available(macOS 26.0, *)) {
            Class requestClass = NSClassFromString(@"MKReverseGeocodingRequest");
            MKReverseGeocodingRequest *request = requestClass
                    ? [(MKReverseGeocodingRequest *)[requestClass alloc] initWithLocation:location]
                    : nil;
            if (request) {
                request.preferredLocale = locale;
                // Alive until it has answered and nothing can cancel it any more
                const auto held = std::make_shared<RetainedObject>(request);
                [request getMapItemsWithCompletionHandler:^(NSArray<MKMapItem *> *mapItems,
                                                            NSError *error) {
                    (void)held;
                    QString place;
                    MKMapItem *item = error ? nil : mapItems.firstObject;
                    if (item) {
                        MKAddressRepresentations *address = item.addressRepresentations;
                        place = QString::fromNSString(address.cityWithContext).trimmed();
                        if (place.isEmpty())
                            place = QString::fromNSString(address.cityName).trimmed();
                        if (place.isEmpty())
                            place = QString::fromNSString(address.regionName).trimmed();
                        if (place.isEmpty())
                            place = QString::fromNSString(item.name).trimmed();
                    }
                    deliverPlace(finish, place);
                }];
                return [held]() { [static_cast<MKReverseGeocodingRequest *>(held->get()) cancel]; };
            }
        }
#endif

        // Before macOS 26 (or built with an older SDK): Core Location's geocoder, which macOS 26
        // deprecates; only reached where MapKit's request isn't there
        Class geocoderClass = NSClassFromString(@"CLGeocoder");
        if (!geocoderClass) {
            deliverPlace(finish, {});
            return []() {};
        }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        CLGeocoder *geocoder = [(CLGeocoder *)[geocoderClass alloc] init];
        const auto held = std::make_shared<RetainedObject>(geocoder);
        [geocoder reverseGeocodeLocation:location
                         preferredLocale:locale
                       completionHandler:^(NSArray<CLPlacemark *> *placemarks, NSError *error) {
                           (void)held;
                           QString place;
                           CLPlacemark *placemark = error ? nil : placemarks.firstObject;
                           if (placemark) {
                               NSString *city = placemark.locality;
                               if (!city.length)
                                   city = placemark.subAdministrativeArea;
                               if (!city.length)
                                   city = placemark.administrativeArea;
                               if (!city.length)
                                   city = placemark.name;
                               if (!city.length)
                                   city = placemark.inlandWater;
                               if (!city.length)
                                   city = placemark.ocean;
                               place = cityAndCountry(city, placemark.country);
                           }
                           deliverPlace(finish, place);
                       }];
        return [held]() { [static_cast<CLGeocoder *>(held->get()) cancelGeocode]; };
#pragma clang diagnostic pop
    }
}
