#include <QtTest>

#include "defaultapp.h"

#include <QDir>
#include <QFile>
#include <QSet>
#include <QXmlStreamReader>

namespace {

// A property list's XML as QVariants: dict as QVariantMap, array as QVariantList, string as
// QString, true/false as bool (the only kinds Info.plist uses)
QVariant readValue(QXmlStreamReader &xml)
{
    const auto name = xml.name();
    if (name == QLatin1String("dict")) {
        QVariantMap map;
        QString key;
        while (xml.readNextStartElement()) {
            if (xml.name() == QLatin1String("key")) {
                key = xml.readElementText();
            } else {
                map.insert(key, readValue(xml));
                key.clear();
            }
        }
        return map;
    }
    if (name == QLatin1String("array")) {
        QVariantList list;
        while (xml.readNextStartElement())
            list << readValue(xml);
        return list;
    }
    if (name == QLatin1String("true") || name == QLatin1String("false")) {
        const bool value = name == QLatin1String("true");
        xml.skipCurrentElement();
        return value;
    }
    return xml.readElementText();
}

QStringList strings(const QVariant &value)
{
    QStringList list;
    const QVariantList items = value.toList();
    for (const QVariant &item : items)
        list << item.toString();
    return list;
}

QSet<QString> toSet(const QStringList &list)
{
    return QSet<QString>(list.cbegin(), list.cend());
}

// What "Open Photos with Bom" asks for, from sources of their own rather than Bom's list:

// The photo formats the owner chose (2026-12-03)
const QStringList ownerPhotoTypes = {
    "public.jpeg",        "public.heic",          "public.heif",      "public.png",
    "com.compuserve.gif", "org.webmproject.webp", "public.avif",      "public.jpeg-xl",
    "public.tiff",        "com.microsoft.bmp",    "public.jpeg-2000",
};

// And RAW: the extensions Bom's RAW reader declares (kimg_raw's plugin metadata, the "Keys" of the
// kimageformats build in the macOS bundle), each with the type macOS 26 declares for it, or none
// where it has no type of its own or one that isn't a camera RAW type
const QStringList rawReaderExtensions = {
    "3fr", "arw", "crw", "cr2", "cr3", "dcr", "dng", "erf", "fff", "iiq",
    "k25", "kdc", "mdc", "mef", "mos", "mrw", "nef", "nrw", "orf", "pef",
    "raf", "raw", "rwl", "rw2", "sr2", "srf", "srw", "sti", "x3f",
};
const QHash<QString, QString> systemRawTypes = {
    { "3fr", "com.hasselblad.3fr-raw-image" },
    { "arw", "com.sony.arw-raw-image" },
    { "crw", "com.canon.crw-raw-image" },
    { "cr2", "com.canon.cr2-raw-image" },
    { "cr3", "com.canon.cr3-raw-image" },
    { "dcr", "com.kodak.raw-image" },
    { "dng", "com.adobe.raw-image" },
    { "erf", "com.epson.raw-image" },
    { "fff", "com.hasselblad.fff-raw-image" },
    { "iiq", "com.phaseone.raw-image" },
    // k25, kdc, mdc, mef and x3f have only dynamic types; sti is OpenOffice's template
    { "mos", "com.leafamerica.raw-image" },
    { "mrw", "com.konicaminolta.raw-image" },
    { "nef", "com.nikon.raw-image" },
    { "nrw", "com.nikon.nrw-raw-image" },
    { "orf", "com.olympus.raw-image" },
    { "pef", "com.pentax.raw-image" },
    { "raf", "com.fuji.raw-image" },
    { "raw", "com.panasonic.raw-image" },
    { "rwl", "com.leica.rwl-raw-image" },
    { "rw2", "com.panasonic.rw2-raw-image" },
    { "sr2", "com.sony.sr2-raw-image" },
    { "srf", "com.sony.raw-image" },
    { "srw", "com.samsung.raw-image" },
};

QSet<QString> expectedActionTypes()
{
    QSet<QString> types = toSet(ownerPhotoTypes);
    for (const QString &extension : rawReaderExtensions) {
        const QString type = systemRawTypes.value(extension);
        if (!type.isEmpty())
            types.insert(type);
    }
    return types;
}

// Types Bom reads that stay declared for Open With but out of the action (the owner's choice): the
// RAW family as a declaration, SVG, PSD, TGA, SGI, icons, EXR, HDR, DDS, netpbm and X11 bitmaps
const QStringList openWithOnlyTypes = {
    "public.camera-raw-image",
    "public.svg-image",
    "com.adobe.photoshop-image",
    "com.truevision.tga-image",
    "com.sgi.sgi-image",
    "com.microsoft.ico",
    "com.apple.icns",
    "com.ilm.openexr-image",
    "public.radiance",
    "com.microsoft.dds",
    "public.pbm",
    "public.xbitmap-image",
};

// The extensions the Viewer document type declared before Bom asked to be the default app
// (dist/mac/Info.plist.in at bcfbe8c): each must still open with Bom
const QStringList extensionsBefore = {
    "bmp", "cur",  "gif",  "icns",  "ico",  "jpeg", "jpg",  "jpe",  "jfi",  "jfif", "pbm",
    "pgm", "png",  "ppm",  "svg",   "svgz", "tif",  "tiff", "wbmp", "webp", "xbm",  "xpm",
    "ani", "apng", "avif", "avifs", "bw",   "exr",  "hdr",  "heic", "heif", "jxl",  "kra",
    "ora", "pcx",  "pic",  "psd",   "ras",  "rgb",  "rgba", "sgi",  "tga",  "xcf",
};

// The extensions macOS gives the types declared (its own declarations, macOS 26), for an
// extension that is covered by a type rather than listed
const QHash<QString, QStringList> typeExtensions = {
    { "public.jpeg", { "jpeg", "jpg", "jpe" } },
    { "public.png", { "png" } },
    { "public.heic", { "heic" } },
    { "public.heif", { "heif", "hif" } },
    { "public.tiff", { "tiff", "tif" } },
    { "com.compuserve.gif", { "gif" } },
    { "org.webmproject.webp", { "webp" } },
    { "public.avif", { "avif" } },
    { "public.jpeg-xl", { "jxl" } },
    { "com.microsoft.bmp", { "bmp", "dib" } },
    { "public.svg-image", { "svg", "svgz" } },
    { "com.adobe.photoshop-image", { "psd" } },
    { "com.truevision.tga-image", { "tga" } },
    { "com.sgi.sgi-image", { "sgi" } },
    { "com.microsoft.ico", { "ico" } },
    { "com.apple.icns", { "icns" } },
    { "com.ilm.openexr-image", { "exr" } },
    { "public.radiance", { "hdr" } },
    { "public.pbm", { "pbm", "pgm", "ppm", "pfm" } },
    { "public.xbitmap-image", { "xbm" } },
    { "public.jpeg-2000", { "jp2", "jpf", "jpx", "j2k", "j2c" } },
    { "com.microsoft.dds", { "dds" } },
};

} // namespace

// The Info.plist the build makes for macOS (spec §6.9): what Bom is a viewer of, and at what rank
class InfoPlistTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void typeDictionariesAreViewersAtAlternate();
    void extensionsKeepTheirOldDictionary();
    void actionTypesArePhotosAndRaw();
    void otherTypesAreForOpenWithOnly();
    void broadImageTypeStandsAlone();
    void earlierExtensionsStillOpen();
    void localizationsAreTheCatalogs();

private:
    // The dictionary whose types include this one; empty if none
    QVariantMap dictionaryOf(const QString &type) const;

    QVariantList documentTypes;
    QVariantMap root;
};

QVariantMap InfoPlistTests::dictionaryOf(const QString &type) const
{
    for (const QVariant &value : documentTypes) {
        const QVariantMap dictionary = value.toMap();
        if (strings(dictionary.value("LSItemContentTypes")).contains(type))
            return dictionary;
    }
    return {};
}

void InfoPlistTests::initTestCase()
{
    QFile file(QStringLiteral(INFO_PLIST));
    QVERIFY2(file.open(QIODevice::ReadOnly), INFO_PLIST);
    QXmlStreamReader xml(&file);
    QVERIFY(xml.readNextStartElement());
    QCOMPARE(xml.name().toString(), QString("plist"));
    QVERIFY(xml.readNextStartElement());
    root = readValue(xml).toMap();
    QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
    documentTypes = root.value("CFBundleDocumentTypes").toList();
    QVERIFY(!documentTypes.isEmpty());
}

void InfoPlistTests::typeDictionariesAreViewersAtAlternate()
{
    int typeDictionaries = 0;
    for (const QVariant &value : documentTypes) {
        const QVariantMap dictionary = value.toMap();
        QCOMPARE(dictionary.value("CFBundleTypeRole").toString(), QString("Viewer"));
        // LaunchServices ignores the extensions of a dictionary that lists types
        QVERIFY(!(dictionary.contains("LSItemContentTypes")
                  && dictionary.contains("CFBundleTypeExtensions")));
        QVERIFY(dictionary.contains("LSItemContentTypes")
                || dictionary.contains("CFBundleTypeExtensions"));
        // Bom never takes a type it now declares from the app that opens it unless the user says so
        if (dictionary.contains("LSItemContentTypes")) {
            QCOMPARE(dictionary.value("LSHandlerRank").toString(), QString("Alternate"));
            ++typeDictionaries;
        }
    }
    QCOMPARE(typeDictionaries, 3);
}

void InfoPlistTests::extensionsKeepTheirOldDictionary()
{
    // The extensions as they were, in one dictionary at the rank they had (none given: Default)
    int found = 0;
    for (const QVariant &value : documentTypes) {
        const QVariantMap dictionary = value.toMap();
        if (!dictionary.contains("CFBundleTypeExtensions"))
            continue;
        ++found;
        QCOMPARE(strings(dictionary.value("CFBundleTypeExtensions")), extensionsBefore);
        QVERIFY(!dictionary.contains("LSHandlerRank"));
    }
    QCOMPARE(found, 1);
}

void InfoPlistTests::actionTypesArePhotosAndRaw()
{
    // One dictionary lists what "Open Photos with Bom" asks for: the owner's photo formats and the
    // system's type for each extension the RAW reader declares
    const QVariantMap actionDictionary = dictionaryOf("public.jpeg");
    QVERIFY(!actionDictionary.isEmpty());
    const QStringList declared = strings(actionDictionary.value("LSItemContentTypes"));
    QCOMPARE(declared.size(), toSet(declared).size());
    const QSet<QString> expected = expectedActionTypes();
    const QStringList missing = (expected - toSet(declared)).values();
    const QStringList extra = (toSet(declared) - expected).values();
    QVERIFY2(missing.isEmpty() && extra.isEmpty(),
             qPrintable(QStringLiteral("missing: %1; not expected: %2")
                                .arg(missing.join(", "), extra.join(", "))));
    // Bom asks for those, in the order declared
    QCOMPARE(DefaultApp::photoContentTypes(), declared);
    // Never a family or a broad type: macOS keeps the default app per concrete type
    for (const char *broad : { "public.image", "public.camera-raw-image", "public.heif-standard" })
        QVERIFY2(!declared.contains(QLatin1String(broad)), broad);
    QVERIFY(!declared.contains("com.apple.pict"));
}

void InfoPlistTests::otherTypesAreForOpenWithOnly()
{
    // Declared, in a dictionary apart from the action's, and never asked for
    const QSet<QString> asked = toSet(DefaultApp::photoContentTypes());
    const QVariantMap actionDictionary = dictionaryOf("public.jpeg");
    for (const QString &type : openWithOnlyTypes) {
        const QVariantMap dictionary = dictionaryOf(type);
        QVERIFY2(!dictionary.isEmpty(), qPrintable(type));
        QVERIFY2(dictionary != actionDictionary, qPrintable(type));
        QVERIFY2(!asked.contains(type), qPrintable(type));
    }
}

void InfoPlistTests::broadImageTypeStandsAlone()
{
    // public.image, for Open With on any other image, in a dictionary of its own
    int found = 0;
    for (const QVariant &value : documentTypes) {
        const QStringList types = strings(value.toMap().value("LSItemContentTypes"));
        if (types.contains("public.image")) {
            QCOMPARE(types, QStringList("public.image"));
            ++found;
        }
    }
    QCOMPARE(found, 1);
}

void InfoPlistTests::earlierExtensionsStillOpen()
{
    QSet<QString> covered;
    for (const QVariant &value : documentTypes) {
        const QVariantMap type = value.toMap();
        for (const QString &extension : strings(type.value("CFBundleTypeExtensions")))
            covered.insert(extension);
        for (const QString &contentType : strings(type.value("LSItemContentTypes"))) {
            for (const QString &extension : typeExtensions.value(contentType))
                covered.insert(extension);
        }
    }
    for (const QString &extension : extensionsBefore)
        QVERIFY2(covered.contains(extension), qPrintable(extension));
    // Older macOS has no AVIF or JPEG XL type, and these have no type at all: they stay listed as
    // extensions
    QStringList listed;
    for (const QVariant &value : documentTypes)
        listed << strings(value.toMap().value("CFBundleTypeExtensions"));
    for (const char *extension : { "avif", "jxl", "pic", "kra", "xcf", "ora", "cur", "ani" })
        QVERIFY2(listed.contains(QLatin1String(extension)), extension);
}

void InfoPlistTests::localizationsAreTheCatalogs()
{
    // Each catalog's language as Apple writes it (Norwegian Bokmål has no region in Apple's codes;
    // the script or region after an underscore follows a hyphen), and English, Bom's own words
    const QStringList catalogs =
            QDir(QStringLiteral(I18N_DIR)).entryList({ QStringLiteral("qview_*.ts") }, QDir::Files);
    QVERIFY(catalogs.size() > 1);
    QStringList expected = { QStringLiteral("en") };
    for (const QString &catalog : catalogs) {
        QString language = catalog.mid(6, catalog.size() - 6 - 3);
        if (language == QLatin1String("nb_NO"))
            language = QStringLiteral("nb");
        language.replace(QLatin1Char('_'), QLatin1Char('-'));
        expected << language;
    }
    QVERIFY(expected.contains(QLatin1String("ko")));
    QVERIFY(expected.contains(QLatin1String("zh-Hans")));

    // macOS draws its own panels and menus in Bom in one of these, so it must name every language
    // Bom has words for and no other
    const QStringList localizations = strings(root.value("CFBundleLocalizations"));
    QCOMPARE(localizations.size(), toSet(localizations).size());
    QCOMPARE(toSet(localizations), toSet(expected));
    QCOMPARE(localizations.first(), QString("en"));
    // Which language AppKit's own words are in follows this list, not each framework's
    QVERIFY(!root.contains("CFBundleAllowMixedLocalizations"));
}

QTEST_GUILESS_MAIN(InfoPlistTests)

#include "tst_infoplisttests.moc"
