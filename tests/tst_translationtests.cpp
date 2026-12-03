#include <QtTest>

#include "settingsmanager.h"

#include <QTemporaryDir>
#include <QTranslator>

// Qt's own translation, loaded beside Bom's where the app ships it: Qt Base's catalog first, as
// the aggregate qt_<language> fails when a catalog it names is missing
class TranslationTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void qtBaseCatalogAlone();
    void aggregateMissingDependency();
    void ownQtCatalogWithoutQtBase();
    void qtBaseCatalogFirst();
    void nothingUsable();

private:
    // A directory holding copies of the given stand-in catalogs ("qtbase/qtbase_ko.qm" etc.)
    static bool makeCatalogDir(const QTemporaryDir &dir, const QStringList &catalogs);

    static QString cancel(const QTranslator &translator)
    {
        return translator.translate("QPlatformTheme", "Cancel");
    }
};

void TranslationTests::initTestCase()
{
#ifndef QT_CATALOGS_DIR
    QSKIP("Built without lrelease, so there are no stand-in Qt catalogs");
#endif
}

bool TranslationTests::makeCatalogDir(const QTemporaryDir &dir, const QStringList &catalogs)
{
#ifdef QT_CATALOGS_DIR
    for (const QString &catalog : catalogs) {
        const QString source = QStringLiteral(QT_CATALOGS_DIR "/") + catalog;
        if (!QFile::copy(source, dir.filePath(QFileInfo(catalog).fileName())))
            return false;
    }
    return dir.isValid();
#else
    Q_UNUSED(dir)
    Q_UNUSED(catalogs)
    return false;
#endif
}

void TranslationTests::qtBaseCatalogAlone()
{
    QTemporaryDir dir;
    QVERIFY(makeCatalogDir(dir, { "qtbase/qtbase_ko.qm" }));

    QTranslator translator;
    QVERIFY(SettingsManager::loadQtTranslation(translator, QLocale("ko"), dir.path()));
    QCOMPARE(cancel(translator), QString("취소"));
    QCOMPARE(translator.translate("QFileDialog", "Look in:"), QString("찾아보기:"));
}

void TranslationTests::aggregateMissingDependency()
{
    // Qt 6.8's qt_ko names Qt Base and Qt Multimedia; here Multimedia's is missing
    QTemporaryDir dir;
    QVERIFY(makeCatalogDir(dir, { "aggregate/qt_ko.qm", "qtbase/qtbase_ko.qm" }));

    // The aggregate alone doesn't load
    QTranslator aggregate;
    QVERIFY(!aggregate.load(QLocale("ko"), "qt", "_", dir.path()));

    QTranslator translator;
    QVERIFY(SettingsManager::loadQtTranslation(translator, QLocale("ko"), dir.path()));
    QCOMPARE(cancel(translator), QString("취소"));
}

void TranslationTests::ownQtCatalogWithoutQtBase()
{
    QTemporaryDir dir;
    QVERIFY(makeCatalogDir(dir, { "single/qt_ko.qm" }));

    QTranslator translator;
    QVERIFY(SettingsManager::loadQtTranslation(translator, QLocale("ko"), dir.path()));
    QCOMPARE(cancel(translator), QString("취소 (qt_ko)"));
}

void TranslationTests::qtBaseCatalogFirst()
{
    // Both load, and they translate Cancel differently: Qt Base's answers
    QTemporaryDir dir;
    QVERIFY(makeCatalogDir(dir, { "single/qt_ko.qm", "qtbase/qtbase_ko.qm" }));
    QTranslator qt;
    QVERIFY(qt.load(QLocale("ko"), "qt", "_", dir.path()));
    QCOMPARE(cancel(qt), QString("취소 (qt_ko)"));

    QTranslator translator;
    QVERIFY(SettingsManager::loadQtTranslation(translator, QLocale("ko"), dir.path()));
    QCOMPARE(cancel(translator), QString("취소"));
}

void TranslationTests::nothingUsable()
{
    // An aggregate with nothing it names, another language's catalog, or nothing at all
    QTemporaryDir dir;
    QVERIFY(makeCatalogDir(dir, { "aggregate/qt_ko.qm" }));
    QTranslator translator;
    QVERIFY(!SettingsManager::loadQtTranslation(translator, QLocale("ko"), dir.path()));

    QTemporaryDir other;
    QVERIFY(makeCatalogDir(other, { "qtbase/qtbase_ko.qm" }));
    QVERIFY(!SettingsManager::loadQtTranslation(translator, QLocale("ja"), other.path()));

    QTemporaryDir empty;
    QVERIFY(!SettingsManager::loadQtTranslation(translator, QLocale("ko"), empty.path()));
}

QTEST_GUILESS_MAIN(TranslationTests)

#include "tst_translationtests.moc"
