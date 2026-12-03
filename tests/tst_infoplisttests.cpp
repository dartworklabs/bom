#include <QtTest>

#include "defaultapp.h"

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
};

} // namespace

// The Info.plist the build makes for macOS (spec §6.9): what Bom is a viewer of, and at what rank
class InfoPlistTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void everyTypeIsAViewerAtAlternate();
    void concreteTypesAreTheDefaultAppList();
    void broadImageTypeStandsAlone();
    void earlierExtensionsStillOpen();

private:
    QVariantList documentTypes;
};

void InfoPlistTests::initTestCase()
{
    QFile file(QStringLiteral(INFO_PLIST));
    QVERIFY2(file.open(QIODevice::ReadOnly), INFO_PLIST);
    QXmlStreamReader xml(&file);
    QVERIFY(xml.readNextStartElement());
    QCOMPARE(xml.name().toString(), QString("plist"));
    QVERIFY(xml.readNextStartElement());
    const QVariantMap root = readValue(xml).toMap();
    QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
    documentTypes = root.value("CFBundleDocumentTypes").toList();
    QVERIFY(!documentTypes.isEmpty());
}

void InfoPlistTests::everyTypeIsAViewerAtAlternate()
{
    for (const QVariant &value : documentTypes) {
        const QVariantMap type = value.toMap();
        QCOMPARE(type.value("CFBundleTypeRole").toString(), QString("Viewer"));
        // Bom never takes a type from the app that opens it unless the user says so
        QCOMPARE(type.value("LSHandlerRank").toString(), QString("Alternate"));
        // LaunchServices ignores the extensions of a dictionary that lists types
        QVERIFY(!(type.contains("LSItemContentTypes") && type.contains("CFBundleTypeExtensions")));
        QVERIFY(type.contains("LSItemContentTypes") || type.contains("CFBundleTypeExtensions"));
    }
}

void InfoPlistTests::concreteTypesAreTheDefaultAppList()
{
    // One dictionary lists the concrete types, the same as "Open Photos with Bom" asks for
    QStringList declared;
    for (const QVariant &value : documentTypes) {
        const QStringList types = strings(value.toMap().value("LSItemContentTypes"));
        if (!types.contains("public.image"))
            declared << types;
    }
    const QStringList asked = DefaultApp::photoContentTypes();
    QCOMPARE(declared, asked);
    QVERIFY(!declared.contains("com.apple.pict"));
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

QTEST_GUILESS_MAIN(InfoPlistTests)

#include "tst_infoplisttests.moc"
