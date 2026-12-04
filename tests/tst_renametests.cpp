#include <QtTest>

#include "bomcontrolbar.h"
#include "bomcontrols.h"
#include "bomeditcontrols.h"
#include "bomrename.h"
#include "bomrenamewindow.h"
#include "bomtheme.h"
#include "bomtoast.h"
#include "mainwindow.h"
#include "qvapplication.h"

#include <QAbstractButton>
#include <QComboBox>
#include <QDir>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMenuBar>
#include <QClipboard>
#include <QMutex>
#include <QPainter>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QFontDatabase>
#include <QRegularExpression>
#ifdef Q_OS_UNIX
#  include <unistd.h>
#endif
#include <QSettings>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QTranslator>

#include <algorithm>

using BomRename::DateStyle;
using BomRename::Photo;
using BomRename::Preset;
using BomRename::Rule;

// Rename… (spec §6.15): the names a rule gives, clashes, renaming all or nothing (swaps and
// cycles, a failure halfway put back, Undo), and the window over a photo window. Only on copies
// the tests write in folders of their own, offscreen, settings in a temporary INI file.
class RenameTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();
    void cleanupTestCase();

    void eachRulesNames();
    void dateStyles();
    void numbers();
    void separatorsAndSanitising();
    void clashes();
    void singlePhoto();
    void swapAndCycle();
    void failureInFirstPhasePutsBack();
    void failureInSecondPhasePutsBack();
    void failureWhilePuttingBack();
    void strandedPhotoGetsAVisibleName();
    void originalsComeBackBeforeOtherNames();
    void renamesNeverReplace();
    void eachDirectionWithoutExclusiveRenames_data();
    void eachDirectionWithoutExclusiveRenames();
    void hardLinkVolumeNeverReplaces();
    void linkRemovesTheHiddenNameOnlyBesideThePhoto();
    void hiddenNameThatStaysIsRemovedAtTheEnd();
    void hiddenNameIsNeverThePhotosLastRemoved();
    void lookAlikeIsntTakenForThePhoto();
    void unseenMoveIsPutBack();
    void unseenMoveBackIsListed();
    void doneThoughSaidToFailGoesOn();
    void identityTellsWhereAPhotoIs();
    void eachMoveLooksFirst();
    void renumberingVolumeIsToldBySizeAndTime();
    void symbolicLinkIsRenamedItself_data();
    void symbolicLinkIsRenamedItself();
    void rollbackGivesNoPlaceItCantVouchFor();
    void rollbackLooksAgainAfterAFailedMove();
    void rollbackMovesOnlyThePhoto();
    void unstableFileIdsGoBySizeAndTime();
    void hiddenTemporaryIsReportedAndRecoverable();
    void checksBeforeRenaming();
    void checksPhotosKeepingTheirNames();
    void sanitisingEverywhere();
    void refusesNamesOutsideTheFolder();
    void caseSensitiveVolumes();
    void undoRestoresAll();

    void windowRenamesThisPhoto();
    void windowRenamesTheFolder();
    void windowBlocksClashes();
    void windowSaysWhatChangedSince();
    void windowKeepsNamesOnFailure();
    void windowListsTheFolderAsItIsNow();
    void windowChecksPhotosKeepingTheirNames();
    void windowStaysOpenWhenThePhotoIsGone();
    void windowReadsChangedThumbnailsAgain();
    void windowShowsWhereStrandedPhotosAre();
    void windowRecoveryListScrolls();
    void windowFollowsTheRecoveredPhoto();
    void windowNeverOpensAPlaceItCantVouchFor_data();
    void windowNeverOpensAPlaceItCantVouchFor();
    void windowUndoesOnARenumberingVolume();
    void windowLeavesSymbolicLinksInTheFolder();
    void windowRenamesALinkAsThisPhoto();
    void windowRefusesAReplacedPhoto();
    void windowReadsThumbnails();
    void windowGeometry_data();
    void windowGeometry();
    void koreanWords();
    void renderPreviews();

private:
    static void setOption(const QString &key, const QVariant &value);
    static void closeWindow(MainWindow *window);
    static MainWindow *showWindow(const QSize &size = QSize(900, 640));
    static QString shownPath(MainWindow *window);
    static bool waitForPhoto(MainWindow *window, const QString &path);
    static BomRenameWindow *renameWindow(MainWindow *window);
    static void checkListLines(BomRenameWindow *rename);
    static bool loadKorean(QTranslator &translator);
    static Photo photo(const QString &name, const QDateTime &taken, bool modified = false);
    static QStringList names(const BomRename::Preview &preview);
    static QStringList entries(const QString &folder);
    static QByteArray contentOf(const QString &path);
    // Another app moves the file at path on to movedOn and puts a file of its own at path
    static bool moveOnAndReplace(const QString &path, const QString &movedOn);
    // The hidden temporary names in folder
    static QStringList temporaries(const QString &folder);
    // What renaming does, for a rename function of the tests' own to pass a move on to: the
    // hidden name, the renaming's temporary one, is the target or the source
    static bool forward(const QString &from, const QString &to, QString *error);
    // As a volume that gives a renamed file another number: the move, then a copy with the same
    // time in its place
    static bool renumberingMove(const QString &from, const QString &to, QString *error);
    // Modification times a copy can be given exactly (whole milliseconds)
    static bool setExactTimes(const QStringList &paths);

    // count PNGs named name-1.png on in a folder of their own, each a different size and colour
    QStringList makeFolder(const QString &name, int count, const QString &stem = "photo");
    // The day each test photo was taken, by file name
    void setTaken(const QString &name, const QDateTime &when);
    // Read by the windows' reads, off the GUI thread
    QHash<QString, QDateTime> taken;
    QMutex takenLock;
    QTemporaryDir dataDir;
    int folders = 0;
};

void RenameTests::setOption(const QString &key, const QVariant &value)
{
    {
        QSettings settings;
        settings.beginGroup("options");
        if (value.isValid())
            settings.setValue(key, value);
        else
            settings.remove(key);
    }
    qvApp->getSettingsManager().loadSettings();
    QCoreApplication::processEvents();
}

void RenameTests::closeWindow(MainWindow *window)
{
    auto &actionManager = qvApp->getActionManager();
    const auto menus = window->findChildren<QMenu *>();
    for (const QMenu *menu : menus)
        actionManager.untrackClonedActions(menu);
    actionManager.untrackClonedActions(window->menuBar());
    qvApp->deleteFromLastActiveWindows(window);
    delete window;
}

MainWindow *RenameTests::showWindow(const QSize &size)
{
    auto *window = new MainWindow;
    window->resize(size);
    window->show();
    if (!QTest::qWaitForWindowExposed(window))
        return nullptr;
    window->findChild<BomControlBar *>()->setTimings(10000, 10000, 0);
    window->findChild<BomToast *>()->setFadeDuration(0);
    return window;
}

QString RenameTests::shownPath(MainWindow *window)
{
    return window->getCurrentFileDetails().fileInfo.absoluteFilePath();
}

bool RenameTests::waitForPhoto(MainWindow *window, const QString &path)
{
    return QTest::qWaitFor(
            [&]() {
                return window->getIsPixmapLoaded()
                        && shownPath(window) == QFileInfo(path).absoluteFilePath();
            },
            5000);
}

void RenameTests::checkListLines(BomRenameWindow *rename)
{
    // Six lines (or all, if fewer), or where the screen is short, as many from three up as fit;
    // and the window as high as what it shows needs, its wrapped notes too
    auto *list = rename->findChild<BomEdit::PreviewList *>("previewList");
    const int rows = int(list->rows().size());
    const int most = qMin(6, rows);
    QCOMPARE(list->height() % list->rowHeight(), 0);
    const int shown = list->height() / list->rowHeight();
    QVERIFY(shown <= most);
    QVERIFY(shown >= qMin(3, rows));
    const int room = rename->screen()->availableGeometry().height() - 80;
    if (shown < most)
        QVERIFY(rename->height() + list->rowHeight() > room);
    // A screen of 900 (BOM_RENAME_TALL_SCREEN, a ctest run of its own) has room for six
    if (qEnvironmentVariableIsSet("BOM_RENAME_TALL_SCREEN")) {
        QCOMPARE(rename->screen()->geometry().height(), 900);
        QCOMPARE(shown, most);
    }
    QLayout *layout = rename->layout();
    QCOMPARE(rename->height(),
             layout->hasHeightForWidth() ? layout->totalHeightForWidth(rename->width())
                                         : layout->totalSizeHint().height());
}

BomRenameWindow *RenameTests::renameWindow(MainWindow *window)
{
    (void)QTest::qWaitFor(
            [&]() {
                auto *found = window->findChild<BomRenameWindow *>();
                return found && found->isVisible();
            },
            2000);
    return window->findChild<BomRenameWindow *>();
}

bool RenameTests::loadKorean(QTranslator &translator)
{
    QString catalog = qEnvironmentVariable("BOM_RENDER_QM");
#ifdef KO_CATALOG_QM
    if (catalog.isEmpty())
        catalog = QStringLiteral(KO_CATALOG_QM);
#endif
    return !catalog.isEmpty() && translator.load(catalog);
}

Photo RenameTests::photo(const QString &name, const QDateTime &when, bool modified)
{
    Photo made = BomRename::photoAt(QStringLiteral("/nowhere/") + name);
    made.taken = when;
    made.takenIsModified = modified;
    made.read = true;
    made.dateRead = true;
    return made;
}

QStringList RenameTests::names(const BomRename::Preview &preview)
{
    QStringList list;
    for (const BomRename::Row &row : preview.rows)
        list << row.newName;
    return list;
}

QStringList RenameTests::entries(const QString &folder)
{
    return QDir(folder).entryList(
            QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name);
}

QByteArray RenameTests::contentOf(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool RenameTests::moveOnAndReplace(const QString &path, const QString &movedOn)
{
    if (!QFile::rename(path, movedOn))
        return false;
    QFile other(path);
    return other.open(QIODevice::WriteOnly) && other.write("another app's") == 13;
}

bool RenameTests::forward(const QString &from, const QString &to, QString *error)
{
    const bool intoHidden = QFileInfo(to).fileName().startsWith(QLatin1String(".bom-rename-"));
    return BomRename::renameWithoutReplacing(
            from, to, intoHidden ? BomRename::Temporary::Target : BomRename::Temporary::Source,
            error);
}

QStringList RenameTests::temporaries(const QString &folder)
{
    QStringList found;
    const QStringList names = entries(folder);
    for (const QString &name : names) {
        if (name.startsWith(QLatin1String(".bom-rename-")))
            found << QDir(folder).filePath(name);
    }
    return found;
}

QStringList RenameTests::makeFolder(const QString &name, int count, const QString &stem)
{
    const QString folder = dataDir.filePath(QStringLiteral("%1-%2").arg(name).arg(++folders));
    QDir().mkpath(folder);
    QStringList paths;
    for (int i = 0; i < count; ++i) {
        // Sizes of their own, so the files' contents tell them apart after renaming
        QImage image(QSize(64 + i, 48), QImage::Format_RGB32);
        image.fill(QColor::fromHsv((i * 67) % 360, 120, 210));
        const QString path =
                QDir(folder).filePath(QStringLiteral("%1-%2.png").arg(stem).arg(i + 1));
        if (!image.save(path))
            return {};
        paths << path;
    }
    return paths;
}

void RenameTests::initTestCase()
{
    // main() points QSettings at a temporary INI file before the application reads any settings
    QCOMPARE(QSettings::defaultFormat(), QSettings::IniFormat);
    QSettings settings;
    QVERIFY(!settings.fileName().contains("Library/Preferences"));
    QVERIFY(dataDir.isValid());
    // The photos' dates taken: what ImageIO would read on macOS
    BomRename::setDateReaderForTests([this](const QString &path) {
        QMutexLocker locker(&takenLock);
        return taken.value(QFileInfo(path).fileName());
    });
}

void RenameTests::setTaken(const QString &name, const QDateTime &when)
{
    QMutexLocker locker(&takenLock);
    taken.insert(name, when);
}

void RenameTests::init()
{
    {
        QSettings settings;
        settings.remove("options");
    }
    // There is no display to ask for a color space
    setOption("colorspaceconversion", 2);
    BomRename::setRenameFunctionForTests(nullptr);
}

void RenameTests::cleanup()
{
    BomRename::setRenameFunctionForTests(nullptr);
    BomRename::setRenameMethodForTests(BomRename::RenameMethod::Native);
    BomRename::setRenameStepForTests(nullptr);
    BomRename::setStableFileIdsForTests(-1);
    QList<QPointer<QWidget>> left;
    const auto widgets = QApplication::topLevelWidgets();
    for (QWidget *widget : widgets)
        left.append(widget);
    for (const QPointer<QWidget> &widget : left) {
        if (auto *window = qobject_cast<MainWindow *>(widget.data()))
            closeWindow(window);
    }
}

void RenameTests::cleanupTestCase()
{
    BomRename::setDateReaderForTests(nullptr);
}

void RenameTests::eachRulesNames()
{
    const QList<Photo> photos = {
        photo("IMG_4201.jpg", QDateTime(QDate(2026, 11, 28), QTime(9, 12, 4))),
        photo("IMG_4202.JPG", QDateTime(QDate(2026, 11, 29), QTime(10, 3, 55))),
        photo("Shot.2.png", QDateTime(QDate(2026, 11, 30), QTime(8, 47, 2))),
    };
    Rule rule;
    rule.words = QStringLiteral("제주 여행");

    rule.preset = Preset::DateNumber;
    BomRename::Preview preview = BomRename::preview(rule, photos, {});
    // The extension stays as it was, case and all; numbers in the photos' order
    QCOMPARE(names(preview),
             QStringList({ "2026-11-28_001.jpg", "2026-11-29_002.JPG", "2026-11-30_003.png" }));
    QCOMPARE(preview.changes, 3);
    QCOMPARE(preview.clashes, 0);
    QVERIFY(preview.numbered);

    rule.preset = Preset::Date;
    rule.dateStyle = DateStyle::WithTime;
    QCOMPARE(names(BomRename::preview(rule, photos, {})),
             QStringList({ "2026-11-28 09.12.04.jpg", "2026-11-29 10.03.55.JPG",
                           "2026-11-30 08.47.02.png" }));

    rule.preset = Preset::WordsNumber;
    QCOMPARE(names(BomRename::preview(rule, photos, {})),
             QStringList({ "제주 여행_001.jpg", "제주 여행_002.JPG", "제주 여행_003.png" }));

    rule.preset = Preset::DateName;
    rule.dateStyle = DateStyle::Compact;
    // The original name without its extension, dots inside it kept
    QCOMPARE(names(BomRename::preview(rule, photos, {})),
             QStringList(
                     { "20261128_IMG_4201.jpg", "20261129_IMG_4202.JPG", "20261130_Shot.2.png" }));

    // A photo without a date taken goes by its modification date, and says so
    QList<Photo> undated = photos;
    undated[1].takenIsModified = true;
    rule.preset = Preset::DateNumber;
    rule.dateStyle = DateStyle::Dashes;
    preview = BomRename::preview(rule, undated, {});
    QVERIFY(preview.usesModified);
    QVERIFY(preview.rows.at(1).usesModified);
    QVERIFY(!preview.rows.at(0).usesModified);
    // Words and a number use no date, so none is from a modification date
    rule.preset = Preset::WordsNumber;
    QVERIFY(!BomRename::preview(rule, undated, {}).usesModified);
}

void RenameTests::dateStyles()
{
    const QDateTime local(QDate(2026, 3, 7), QTime(15, 42, 10));
    QCOMPARE(BomRename::dateText(local, DateStyle::Dashes), QStringLiteral("2026-03-07"));
    QCOMPARE(BomRename::dateText(local, DateStyle::Compact), QStringLiteral("20260307"));
    QCOMPARE(BomRename::dateText(local, DateStyle::WithTime),
             QStringLiteral("2026-03-07 15.42.10"));
    QCOMPARE(BomRename::dateText(local, DateStyle::Short), QStringLiteral("260307"));

    // The clock time the camera recorded, whatever its offset or this computer's time zone: just
    // before midnight at +09:00 is still that day
    const QDateTime withOffset(QDate(2026, 11, 28), QTime(23, 30, 0), QTimeZone(9 * 3600));
    QCOMPARE(BomRename::dateText(withOffset, DateStyle::WithTime),
             QStringLiteral("2026-11-28 23.30.00"));
    const QDateTime floating(QDate(2026, 11, 28), QTime(0, 15, 0), QTimeZone::utc());
    QCOMPARE(BomRename::dateText(floating, DateStyle::Dashes), QStringLiteral("2026-11-28"));
}

void RenameTests::numbers()
{
    QList<Photo> photos;
    for (int i = 0; i < 12; ++i)
        photos << photo(QStringLiteral("P%1.jpg").arg(i),
                        QDateTime(QDate(2026, 1, 1), QTime(12, 0)));
    Rule rule;
    rule.preset = Preset::WordsNumber;
    rule.words = QStringLiteral("Trip");
    rule.start = 7;
    rule.digits = 2;
    QStringList list = names(BomRename::preview(rule, photos, {}));
    QCOMPARE(list.first(), QStringLiteral("Trip_07.jpg"));
    QCOMPARE(list.at(2), QStringLiteral("Trip_09.jpg"));
    QCOMPARE(list.at(3), QStringLiteral("Trip_10.jpg"));
    QCOMPARE(list.last(), QStringLiteral("Trip_18.jpg"));

    // One digit runs past 9; four pad with zeros; 0 can start
    rule.digits = 1;
    rule.start = 0;
    list = names(BomRename::preview(rule, photos, {}));
    QCOMPARE(list.first(), QStringLiteral("Trip_0.jpg"));
    QCOMPARE(list.last(), QStringLiteral("Trip_11.jpg"));
    rule.digits = 4;
    rule.start = 998;
    list = names(BomRename::preview(rule, photos, {}));
    QCOMPARE(list.first(), QStringLiteral("Trip_0998.jpg"));
    QCOMPARE(list.last(), QStringLiteral("Trip_1009.jpg"));
}

void RenameTests::separatorsAndSanitising()
{
    const QList<Photo> photos = {
        photo("a.jpg", QDateTime(QDate(2026, 11, 28), QTime(9, 0))),
        photo("b.jpg", QDateTime(QDate(2026, 11, 28), QTime(10, 0))),
    };
    Rule rule;
    rule.preset = Preset::WordsNumber;
    rule.words = QStringLiteral("Jeju");
    const QList<QPair<QString, QString>> separators = { { "_", "Jeju_001.jpg" },
                                                        { "-", "Jeju-001.jpg" },
                                                        { " ", "Jeju 001.jpg" },
                                                        { "", "Jeju001.jpg" } };
    for (const auto &separator : separators) {
        rule.separator = separator.first;
        QCOMPARE(BomRename::preview(rule, photos, {}).rows.first().newName, separator.second);
    }

    // "/" separates folders and ":" shows as "/" in Finder: both become "-"; no spaces at the ends
    // and no dots at the start (a hidden file)
    rule.separator = QStringLiteral("_");
    rule.words = QStringLiteral("  ..제주/여행: 첫날  ");
    QCOMPARE(BomRename::preview(rule, photos, {}).rows.first().newName,
             QStringLiteral("제주-여행- 첫날_001.jpg"));
    QCOMPARE(BomRename::sanitized(QStringLiteral(". . x")), QStringLiteral("x"));

    // No words: the number alone, and no separator before it
    rule.words = QStringLiteral("  ");
    QCOMPARE(BomRename::preview(rule, photos, {}).rows.first().newName, QStringLiteral("001.jpg"));
}

void RenameTests::clashes()
{
    const QDateTime day(QDate(2026, 11, 28), QTime(9, 0));
    const QList<Photo> photos = {
        photo("IMG_1.jpg", day),
        photo("IMG_2.jpg", day.addSecs(60)),
        photo("IMG_3.jpg", day.addDays(1)),
    };
    Rule rule;
    rule.preset = Preset::Date;
    rule.dateStyle = DateStyle::Dashes;
    BomRename::Preview preview = BomRename::preview(rule, photos, {});
    // Two the same day clash; the third doesn't
    QCOMPARE(preview.clashes, 2);
    QVERIFY(preview.rows.at(0).clashes && preview.rows.at(1).clashes);
    QVERIFY(!preview.rows.at(2).clashes);
    QVERIFY(!preview.numbered);
    // A number takes them apart
    rule.preset = Preset::DateNumber;
    QCOMPARE(BomRename::preview(rule, photos, {}).clashes, 0);

    // A file staying in the folder, in other letters' case, or a folder of that name
    rule.preset = Preset::Date;
    preview = BomRename::preview(rule, photos, { QStringLiteral("2026-11-29.JPG") });
    QCOMPARE(preview.clashes, 3);
    QVERIFY(preview.rows.at(2).clashes);
    preview = BomRename::preview(rule, { photos.at(2) }, { QStringLiteral("2026-11-29.jpg") });
    QCOMPARE(preview.clashes, 1);

    // Unicode forms are one name: a decomposed staying name clashes with a composed new one
    rule.preset = Preset::WordsNumber;
    rule.words = QString::fromUtf8("제주").normalized(QString::NormalizationForm_C);
    const QString decomposed =
            QString::fromUtf8("제주_001.jpg").normalized(QString::NormalizationForm_D);
    QVERIFY(decomposed != QString::fromUtf8("제주_001.jpg"));
    preview = BomRename::preview(rule, photos, { decomposed });
    QVERIFY(preview.rows.at(0).clashes);
    QCOMPARE(preview.clashes, 1);

    // A photo keeping its name, which another would take, clashes with it
    const QList<Photo> keeping = { photo("2026-11-28.jpg", day), photo("x.jpg", day) };
    rule.preset = Preset::Date;
    preview = BomRename::preview(rule, keeping, {});
    QVERIFY(!preview.rows.at(0).changes);
    QCOMPARE(preview.clashes, 2);

    // Taking another photo's name, which it gives up, is no clash (they swap), nor is a name the
    // same as its own but for case
    const QList<Photo> swapping = { photo("2.jpg", day), photo("1.jpg", day) };
    rule.preset = Preset::WordsNumber;
    rule.words = QString();
    rule.digits = 1;
    preview = BomRename::preview(rule, swapping, {});
    QCOMPARE(names(preview), QStringList({ "1.jpg", "2.jpg" }));
    QCOMPARE(preview.changes, 2);
    QCOMPARE(preview.clashes, 0);
    const QList<Photo> cased = { photo("Trip_001.jpg", day), photo("Trip_002.jpg", day) };
    rule.words = QStringLiteral("trip");
    rule.digits = 3;
    preview = BomRename::preview(rule, cased, {});
    QCOMPARE(preview.changes, 2);
    QCOMPARE(preview.clashes, 0);

    // A photo not read yet has no name to clash with
    QList<Photo> unread = photos;
    unread[1].dateRead = false;
    rule.preset = Preset::Date;
    preview = BomRename::preview(rule, unread, {});
    QVERIFY(preview.pending);
    QVERIFY(preview.rows.at(1).pending);
    QCOMPARE(preview.clashes, 0);
    QCOMPARE(preview.changes, 2);
    // Words don't need the date, only which file it is
    rule.preset = Preset::WordsNumber;
    QVERIFY(!BomRename::preview(rule, unread, {}).pending);
    unread[1].read = false;
    QVERIFY(BomRename::preview(rule, unread, {}).pending);
}

void RenameTests::singlePhoto()
{
    const QList<Photo> one = { photo("IMG_4203.jpg",
                                     QDateTime(QDate(2026, 11, 28), QTime(15, 42, 10))) };
    Rule rule;
    // One photo gets no number: the date alone
    BomRename::Preview preview = BomRename::preview(rule, one, {});
    QCOMPARE(names(preview), QStringList({ "2026-11-28.jpg" }));
    QVERIFY(!preview.numbered);
    rule.preset = Preset::WordsNumber;
    rule.words = QStringLiteral("Jeju");
    QCOMPARE(names(BomRename::preview(rule, one, {})), QStringList({ "Jeju.jpg" }));
    // unless asked for (the clash fix), then from the start number
    rule.addNumber = true;
    rule.start = 5;
    preview = BomRename::preview(rule, one, {});
    QCOMPARE(names(preview), QStringList({ "Jeju_005.jpg" }));
    QVERIFY(preview.numbered);
    // Nothing to name it with: it stays
    rule.addNumber = false;
    rule.words = QString();
    preview = BomRename::preview(rule, one, {});
    QCOMPARE(names(preview), QStringList({ "IMG_4203.jpg" }));
    QCOMPARE(preview.changes, 0);
}

void RenameTests::swapAndCycle()
{
    // Two that swap names, and three that go round: each file keeps its contents under its new name
    const QStringList paths = makeFolder("cycle", 3, "c");
    QHash<QString, QByteArray> contents;
    for (const QString &path : paths) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        contents.insert(path, file.readAll());
    }
    const auto changeOf = [](const QString &from, const QString &to) {
        return BomRename::Change{ from, to, QVImageCore::getFileVersion(from) };
    };
    const QString folder = QFileInfo(paths.first()).absolutePath();
    BomRename::Result result = BomRename::apply(
            { changeOf(paths.at(0), paths.at(1)), changeOf(paths.at(1), paths.at(0)) });
    QVERIFY(result.success);
    const auto contentAt = [](const QString &path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    };
    QCOMPARE(contentAt(paths.at(1)), contents.value(paths.at(0)));
    QCOMPARE(contentAt(paths.at(0)), contents.value(paths.at(1)));
    QCOMPARE(entries(folder), QStringList({ "c-1.png", "c-2.png", "c-3.png" }));

    // 1 → 2 → 3 → 1 (from the state after the swap)
    const QByteArray at1 = contentAt(paths.at(0));
    const QByteArray at2 = contentAt(paths.at(1));
    const QByteArray at3 = contentAt(paths.at(2));
    result = BomRename::apply({ changeOf(paths.at(0), paths.at(1)),
                                changeOf(paths.at(1), paths.at(2)),
                                changeOf(paths.at(2), paths.at(0)) });
    QVERIFY(result.success);
    QCOMPARE(contentAt(paths.at(1)), at1);
    QCOMPARE(contentAt(paths.at(2)), at2);
    QCOMPARE(contentAt(paths.at(0)), at3);
    // No temporary name left behind
    QCOMPARE(entries(folder), QStringList({ "c-1.png", "c-2.png", "c-3.png" }));

    // A name changed only in case, which on macOS is the same name
    const QString upper = QDir(folder).filePath("C-3.png");
    result = BomRename::apply({ changeOf(paths.at(2), upper) });
    QVERIFY(result.success);
    QCOMPARE(entries(folder), QStringList({ "C-3.png", "c-1.png", "c-2.png" }));
    QCOMPARE(contentAt(upper), at2);
}

void RenameTests::failureInFirstPhasePutsBack()
{
    const QStringList paths = makeFolder("first", 4);
    const QString folder = QFileInfo(paths.first()).absolutePath();
    const QStringList before = entries(folder);
    QList<BomRename::Change> changes;
    for (int i = 0; i < paths.size(); ++i)
        changes << BomRename::Change{ paths.at(i),
                                      QDir(folder).filePath(QStringLiteral("n%1.png").arg(i)),
                                      QVImageCore::getFileVersion(paths.at(i)) };
    // The third file can't be moved out of the way
    int calls = 0;
    BomRename::setRenameFunctionForTests(
            [&](const QString &from, const QString &to, QString *error) {
                ++calls;
                if (from == paths.at(2)) {
                    if (error)
                        *error = QStringLiteral("Operation not permitted");
                    return false;
                }
                return QFile::rename(from, to);
            });
    const BomRename::Result result = BomRename::apply(changes);
    QVERIFY(!result.success);
    QVERIFY(!result.changedSince);
    QVERIFY(!result.incomplete);
    QCOMPARE(result.path, paths.at(2));
    QCOMPARE(result.error, QStringLiteral("Operation not permitted"));
    // Two out of the way, the third refused, the two back
    QCOMPARE(calls, 5);
    QCOMPARE(entries(folder), before);
}

void RenameTests::failureInSecondPhasePutsBack()
{
    const QStringList paths = makeFolder("second", 4);
    const QString folder = QFileInfo(paths.first()).absolutePath();
    const QStringList before = entries(folder);
    QHash<QString, QByteArray> contents;
    for (const QString &path : paths) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        contents.insert(path, file.readAll());
    }
    // A swap and two new names; the last new name can't be taken
    QList<BomRename::Change> changes = {
        { paths.at(0), paths.at(1), QVImageCore::getFileVersion(paths.at(0)) },
        { paths.at(1), paths.at(0), QVImageCore::getFileVersion(paths.at(1)) },
        { paths.at(2), QDir(folder).filePath("x.png"), QVImageCore::getFileVersion(paths.at(2)) },
        { paths.at(3), QDir(folder).filePath("y.png"), QVImageCore::getFileVersion(paths.at(3)) },
    };
    BomRename::setRenameFunctionForTests(
            [&](const QString &from, const QString &to, QString *error) {
                Q_UNUSED(from)
                if (QFileInfo(to).fileName() == QLatin1String("y.png")) {
                    if (error)
                        *error = QStringLiteral("File name too long");
                    return false;
                }
                return QFile::rename(from, to);
            });
    const BomRename::Result result = BomRename::apply(changes);
    QVERIFY(!result.success);
    QVERIFY(!result.incomplete);
    QCOMPARE(result.path, paths.at(3));
    // Every file back under its own name, with its own contents
    QCOMPARE(entries(folder), before);
    for (const QString &path : paths) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), contents.value(path));
    }
}

void RenameTests::failureWhilePuttingBack()
{
    const QStringList paths = makeFolder("stuck", 2);
    const QString folder = QFileInfo(paths.first()).absolutePath();
    QList<BomRename::Change> changes = {
        { paths.at(0), QDir(folder).filePath("x.png"), QVImageCore::getFileVersion(paths.at(0)) },
        { paths.at(1), QDir(folder).filePath("y.png"), QVImageCore::getFileVersion(paths.at(1)) },
    };
    // The second new name fails, and so does putting the first back
    BomRename::setRenameFunctionForTests(
            [&](const QString &from, const QString &to, QString *error) {
                const QString target = QFileInfo(to).fileName();
                if (target == QLatin1String("y.png")
                    || QFileInfo(from).fileName() == QLatin1String("x.png")) {
                    if (error)
                        *error = QStringLiteral("Input/output error");
                    return false;
                }
                return QFile::rename(from, to);
            });
    const BomRename::Result result = BomRename::apply(changes);
    QVERIFY(!result.success);
    QVERIFY(result.incomplete);
    // The one that could go back did; the other stays under its new name, and says so
    QVERIFY(QFileInfo::exists(paths.at(1)));
    QVERIFY(QFileInfo::exists(QDir(folder).filePath("x.png")));
    QCOMPARE(result.left.size(), 1);
    QCOMPARE(result.left.first().original, paths.at(0));
    QCOMPARE(result.left.first().now, QDir(folder).filePath("x.png"));
    QCOMPARE(result.left.first().error, QStringLiteral("Input/output error"));
    QCOMPARE(entries(folder), QStringList({ "photo-2.png", "x.png" }));
}

void RenameTests::strandedPhotoGetsAVisibleName()
{
    // Another app takes a new name after the checks, and the name the photo had: the photo can go
    // back to neither, and is left under a visible name of its own, never a hidden one
    const QStringList paths = makeFolder("stranded", 2);
    const QString folder = QFileInfo(paths.first()).absolutePath();
    QByteArray second;
    {
        QFile file(paths.at(1));
        QVERIFY(file.open(QIODevice::ReadOnly));
        second = file.readAll();
    }
    const QList<BomRename::Change> changes = {
        { paths.at(0), QDir(folder).filePath("x.png"), QVImageCore::getFileVersion(paths.at(0)) },
        { paths.at(1), QDir(folder).filePath("y.png"), QVImageCore::getFileVersion(paths.at(1)) },
    };
    bool written = false;
    BomRename::setRenameFunctionForTests(
            [&](const QString &from, const QString &to, QString *error) {
                if (!written && QFileInfo(to).fileName() == QLatin1String("y.png")) {
                    written = true;
                    for (const QString &name : { "y.png", "photo-2.png" }) {
                        QFile other(QDir(folder).filePath(name));
                        if (!other.open(QIODevice::WriteOnly))
                            return false;
                        other.write("another app's");
                    }
                    if (error)
                        *error = QStringLiteral("File exists");
                    return false;
                }
                QFile file(from);
                const bool moved = file.rename(to);
                if (!moved && error)
                    *error = file.errorString();
                return moved;
            });
    const BomRename::Result result = BomRename::apply(changes);
    QVERIFY(!result.success);
    QVERIFY(result.incomplete);
    QCOMPARE(result.path, paths.at(1));
    QCOMPARE(result.left.size(), 1);
    QCOMPARE(result.left.first().original, paths.at(1));
    const QString visible = QDir(folder).filePath("photo-2 2.png");
    QCOMPARE(result.left.first().now, visible);
    QVERIFY(!result.left.first().error.isEmpty());
    // The first went back; the other app's files are as it wrote them; nothing hidden is left
    QCOMPARE(entries(folder),
             QStringList({ "photo-1.png", "photo-2 2.png", "photo-2.png", "y.png" }));
    QFile moved(visible);
    QVERIFY(moved.open(QIODevice::ReadOnly));
    QCOMPARE(moved.readAll(), second);
    QFile occupant(paths.at(1));
    QVERIFY(occupant.open(QIODevice::ReadOnly));
    QCOMPARE(occupant.readAll(), QByteArray("another app's"));
}

void RenameTests::originalsComeBackBeforeOtherNames()
{
    // A → X and B → A; another app takes X and the B it left as the second step starts. A can't
    // take X, so both go back: A to its free original name first, and only then B, which can't,
    // to a name of its own, never A's
    const QStringList paths = makeFolder("originals-first", 2);
    const QDir folder(QFileInfo(paths.first()).absolutePath());
    const QString taken = folder.filePath("taken.png");
    BomRename::setRenameFunctionForTests(
            [&](const QString &from, const QString &to, QString *error) {
                if (to == taken && !QFileInfo::exists(to)) {
                    if (!QFile::copy(from, to) || !QFile::copy(from, paths.last()))
                        return false;
                }
                return forward(from, to, error);
            });
    const BomRename::Result result = BomRename::apply(
            { { paths.first(), taken, QVImageCore::getFileVersion(paths.first()) },
              { paths.last(), paths.first(), QVImageCore::getFileVersion(paths.last()) } });
    QVERIFY(result.incomplete);
    QCOMPARE(result.left.size(), 1);
    QCOMPARE(result.left.first().original, paths.last());
    QCOMPARE(result.left.first().now, folder.filePath("photo-2 2.png"));
    QCOMPARE(entries(folder.absolutePath()),
             QStringList({ "photo-1.png", "photo-2 2.png", "photo-2.png", "taken.png" }));

    // The same, but A can't go back either (not for want of room): its original name stays free
    // and stays its own, so B still takes a name of its own, not A's
    const QStringList again = makeFolder("originals-reserved", 2);
    const QDir other(QFileInfo(again.first()).absolutePath());
    const QString otherTaken = other.filePath("taken.png");
    QString temporaryOfA;
    BomRename::setRenameFunctionForTests(
            [&](const QString &from, const QString &to, QString *error) {
                if (to == otherTaken && !QFileInfo::exists(to)) {
                    temporaryOfA = from;
                    if (!QFile::copy(from, to) || !QFile::copy(from, again.last()))
                        return false;
                }
                if (from == temporaryOfA && to == again.first()) {
                    if (error)
                        *error = QStringLiteral("Input/output error");
                    return false;
                }
                return forward(from, to, error);
            });
    const BomRename::Result reserved = BomRename::apply(
            { { again.first(), otherTaken, QVImageCore::getFileVersion(again.first()) },
              { again.last(), again.first(), QVImageCore::getFileVersion(again.last()) } });
    QCOMPARE(reserved.left.size(), 2);
    QVERIFY(!QFileInfo::exists(again.first()));
    QStringList now;
    for (const BomRename::Result::Left &left : reserved.left)
        now << QFileInfo(left.now).fileName();
    now.sort();
    QCOMPARE(now, QStringList({ "photo-1 2.png", "photo-2 2.png" }));
}

void RenameTests::renamesNeverReplace()
{
    // The rename itself never replaces a file, nor a link that points nowhere
    const QStringList paths = makeFolder("exclusive", 2);
    const QString folder = QFileInfo(paths.first()).absolutePath();
    const auto contentOf = [](const QString &path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    };
    const QByteArray first = contentOf(paths.first());
    const QByteArray second = contentOf(paths.last());
    QVERIFY(first != second);
    QString error;
    QVERIFY(!BomRename::renameWithoutReplacing(paths.first(), paths.last(),
                                               BomRename::Temporary::Target, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(contentOf(paths.first()), first);
    QCOMPARE(contentOf(paths.last()), second);
#ifdef Q_OS_UNIX
    // A symbolic link that points nowhere (on Windows QFile::link makes a .lnk shortcut instead)
    const QString dangling = QDir(folder).filePath("dangling.png");
    QVERIFY(QFile::link(QDir(folder).filePath("nowhere.png"), dangling));
    QVERIFY(!BomRename::renameWithoutReplacing(paths.first(), dangling,
                                               BomRename::Temporary::Target, &error));
    QVERIFY(QFileInfo(dangling).isSymLink());
#endif
    const QString free = QDir(folder).filePath("free.png");
    QVERIFY(BomRename::renameWithoutReplacing(paths.first(), free, BomRename::Temporary::Target,
                                              &error));
    QFile moved(free);
    QVERIFY(moved.open(QIODevice::ReadOnly));
    QCOMPARE(moved.readAll(), first);
    QVERIFY(!QFileInfo::exists(paths.first()));

    // Putting back after a failure skips names that are taken, never writing over them: "2" is
    // another app's, so the photo is "3"
    const QStringList again = makeFolder("exclusive-fallback", 2);
    const QDir other(QFileInfo(again.first()).absolutePath());
    bool written = false;
    BomRename::setRenameFunctionForTests(
            [&](const QString &from, const QString &to, QString *message) {
                if (!written && QFileInfo(to).fileName() == QLatin1String("y.png")) {
                    written = true;
                    for (const QString &name : { "y.png", "photo-2.png", "photo-2 2.png" }) {
                        QFile occupant(other.filePath(name));
                        if (!occupant.open(QIODevice::WriteOnly))
                            return false;
                        occupant.write("another app's");
                    }
                    if (message)
                        *message = QStringLiteral("File exists");
                    return false;
                }
                return forward(from, to, message);
            });
    const BomRename::Result result = BomRename::apply(
            { { again.at(0), other.filePath("x.png"), QVImageCore::getFileVersion(again.at(0)) },
              { again.at(1), other.filePath("y.png"), QVImageCore::getFileVersion(again.at(1)) } });
    QVERIFY(result.incomplete);
    QCOMPARE(result.left.size(), 1);
    QCOMPARE(result.left.first().now, other.filePath("photo-2 3.png"));
    for (const QString &name : { "y.png", "photo-2.png", "photo-2 2.png" }) {
        QFile occupant(other.filePath(name));
        QVERIFY(occupant.open(QIODevice::ReadOnly));
        QCOMPARE(occupant.readAll(), QByteArray("another app's"));
    }
    QCOMPARE(entries(other.absolutePath()),
             QStringList(
                     { "photo-1.png", "photo-2 2.png", "photo-2 3.png", "photo-2.png", "y.png" }));
}

void RenameTests::eachDirectionWithoutExclusiveRenames_data()
{
    // As on a volume with hard links but no one-step exclusive rename (NFS), or with neither
    // (FAT, exFAT, SMB); a photo going into the renaming's hidden temporary name, or out of it
    QTest::addColumn<int>("method");
    QTest::addColumn<bool>("outOfHidden");
    QTest::newRow("hard links, into the hidden name")
            << int(BomRename::RenameMethod::Link) << false;
    QTest::newRow("hard links, out of the hidden name")
            << int(BomRename::RenameMethod::Link) << true;
    QTest::newRow("neither, into the hidden name") << int(BomRename::RenameMethod::Look) << false;
    QTest::newRow("neither, out of the hidden name") << int(BomRename::RenameMethod::Look) << true;
}

void RenameTests::eachDirectionWithoutExclusiveRenames()
{
#ifndef Q_OS_UNIX
    QSKIP("Windows renames with MoveFileEx alone: no link or look to step into");
#else
    QFETCH(int, method);
    QFETCH(bool, outOfHidden);
    BomRename::setRenameMethodForTests(BomRename::RenameMethod(method));
    const BomRename::Temporary temporary =
            outOfHidden ? BomRename::Temporary::Source : BomRename::Temporary::Target;
    // A link (and the old name removed) only out of the hidden name, where there are hard links;
    // into it, and where there are none, a look and a rename
    const bool links =
            BomRename::RenameMethod(method) == BomRename::RenameMethod::Link && outOfHidden;
    const QStringList paths = makeFolder("direction", 4);
    const QDir folder(QFileInfo(paths.first()).absolutePath());
    QStringList steps;
    BomRename::setRenameStepForTests([&](BomRename::RenameStep step) {
        steps << QStringList({ "looked", "linked", "renamed" }).at(int(step));
    });
    QString error;
    // A plain move: the photo at its new name, its old one gone
    const QByteArray first = contentOf(paths.at(0));
    QVERIFY(BomRename::renameWithoutReplacing(paths.at(0), folder.filePath("x.png"), temporary,
                                              &error));
    QCOMPARE(contentOf(folder.filePath("x.png")), first);
    QVERIFY(!QFileInfo::exists(paths.at(0)));
    QCOMPARE(steps,
             links ? QStringList({ "looked", "linked", "renamed" })
                   : QStringList({ "looked", "renamed" }));
    // A name that is taken: refused, both as they were
    const QByteArray second = contentOf(paths.at(1));
    const QByteArray x = contentOf(folder.filePath("x.png"));
    QVERIFY(!BomRename::renameWithoutReplacing(paths.at(1), folder.filePath("x.png"), temporary,
                                               &error));
    QCOMPARE(contentOf(paths.at(1)), second);
    QCOMPARE(contentOf(folder.filePath("x.png")), x);
    // Another app's file appearing at the new name right before the system call: the link
    // refuses it. (A rename can't: the documented window, there only where the target is the
    // renaming's own hidden name, or on a volume with neither.)
    if (links) {
        BomRename::setRenameStepForTests([&](BomRename::RenameStep step) {
            if (step == BomRename::RenameStep::Looked) {
                QFile other(folder.filePath("y.png"));
                if (other.open(QIODevice::WriteOnly))
                    other.write("another app's");
            }
        });
        QVERIFY(!BomRename::renameWithoutReplacing(paths.at(1), folder.filePath("y.png"), temporary,
                                                   &error));
        QCOMPARE(contentOf(folder.filePath("y.png")), QByteArray("another app's"));
        QCOMPARE(contentOf(paths.at(1)), second);
    }
    // Another app moves the photo on right after and puts its own file at the new name: seen
    // and said
    const QString movedOn = folder.filePath("moved-on.png");
    const QByteArray third = contentOf(paths.at(2));
    BomRename::setRenameStepForTests([&](BomRename::RenameStep step) {
        if (step == BomRename::RenameStep::Renamed)
            moveOnAndReplace(folder.filePath("z.png"), movedOn);
    });
    QVERIFY(!BomRename::renameWithoutReplacing(paths.at(2), folder.filePath("z.png"), temporary,
                                               &error));
    QCOMPARE(error, BomRename::changedWhileRenamingText());
    QCOMPARE(contentOf(movedOn), third);
    QCOMPARE(contentOf(folder.filePath("z.png")), QByteArray("another app's"));
    if (!links)
        return;
    // The hidden name can't be removed after the link (here another app moved it aside): the
    // new name is the photo, so the move is done; the new name is never removed again
    const QByteArray fourth = contentOf(paths.at(3));
    const QString aside = folder.filePath("aside.png");
    BomRename::setRenameStepForTests([&](BomRename::RenameStep step) {
        if (step == BomRename::RenameStep::Linked)
            QFile::rename(paths.at(3), aside);
    });
    QVERIFY(BomRename::renameWithoutReplacing(paths.at(3), folder.filePath("w.png"), temporary,
                                              &error));
    QCOMPARE(contentOf(folder.filePath("w.png")), fourth);
    QCOMPARE(QVImageCore::getFileVersion(aside),
             QVImageCore::getFileVersion(folder.filePath("w.png")));
    // And where another app has put its own file at the new name by then, nothing is removed:
    // its file stays, and the photo keeps the name it has
    const QStringList more = makeFolder("direction-kept", 1);
    const QDir other(QFileInfo(more.first()).absolutePath());
    const QByteArray last = contentOf(more.first());
    const QString target = other.filePath("w.png");
    BomRename::setRenameStepForTests([&](BomRename::RenameStep step) {
        if (step == BomRename::RenameStep::Linked) {
            QFile::rename(more.first(), other.filePath("aside.png"));
            QFile::remove(target);
            QFile file(target);
            if (file.open(QIODevice::WriteOnly))
                file.write("another app's");
        }
    });
    QVERIFY(!BomRename::renameWithoutReplacing(more.first(), target, temporary, &error));
    QCOMPARE(contentOf(target), QByteArray("another app's"));
    QCOMPARE(contentOf(other.filePath("aside.png")), last);
    // And where the new name is the photo's only one by then (another app put its own file at
    // the hidden name), nothing is removed: that file stays, the photo is at the new name
    const QStringList only = makeFolder("direction-only", 1);
    const QDir onlyFolder(QFileInfo(only.first()).absolutePath());
    const QByteArray onlyPhoto = contentOf(only.first());
    BomRename::setRenameStepForTests([&](BomRename::RenameStep step) {
        if (step == BomRename::RenameStep::Linked) {
            QFile::remove(only.first());
            QFile file(only.first());
            if (file.open(QIODevice::WriteOnly))
                file.write("another app's");
        }
    });
    QVERIFY(!BomRename::renameWithoutReplacing(only.first(), onlyFolder.filePath("w.png"),
                                               temporary, &error));
    QCOMPARE(contentOf(only.first()), QByteArray("another app's"));
    QCOMPARE(contentOf(onlyFolder.filePath("w.png")), onlyPhoto);
#endif
}

void RenameTests::hardLinkVolumeNeverReplaces()
{
#ifndef Q_OS_UNIX
    QSKIP("Windows renames with MoveFileEx alone: no link or look to step into");
#else
    // As on a volume with hard links but no one-step exclusive rename (NFS): photos go into
    // their hidden temporary names by a look and a rename, and out of them to the names people
    // see by a link and the temporary name's removal, never by a rename that could replace
    BomRename::setRenameMethodForTests(BomRename::RenameMethod::Link);
    const QStringList paths = makeFolder("link-volume", 3);
    const QDir folder(QFileInfo(paths.first()).absolutePath());
    const QByteArray first = contentOf(paths.at(0));
    const QByteArray second = contentOf(paths.at(1));
    const QByteArray third = contentOf(paths.at(2));
    int links = 0;
    BomRename::setRenameStepForTests([&](BomRename::RenameStep step) {
        if (step == BomRename::RenameStep::Linked)
            ++links;
    });
    // A swap and a new name: one link for each move out of a hidden name
    BomRename::Result result = BomRename::apply(
            { { paths.at(0), paths.at(1), QVImageCore::getFileVersion(paths.at(0)) },
              { paths.at(1), paths.at(0), QVImageCore::getFileVersion(paths.at(1)) },
              { paths.at(2), folder.filePath("x.png"),
                QVImageCore::getFileVersion(paths.at(2)) } });
    QVERIFY(result.success);
    QCOMPARE(links, 3);
    QCOMPARE(contentOf(paths.at(1)), first);
    QCOMPARE(contentOf(paths.at(0)), second);
    QCOMPARE(contentOf(folder.filePath("x.png")), third);
    QCOMPARE(entries(folder.absolutePath()),
             QStringList({ "photo-1.png", "photo-2.png", "x.png" }));

    // Another app's file appears at a new name right before the photo's link to it: refused,
    // its file as it wrote it, every photo back under its own name
    const QStringList again = makeFolder("link-volume-refused", 2);
    const QDir other(QFileInfo(again.first()).absolutePath());
    const QString x = other.filePath("x.png");
    const QString y = other.filePath("y.png");
    const QByteArray againFirst = contentOf(again.at(0));
    const QByteArray againSecond = contentOf(again.at(1));
    bool written = false;
    BomRename::setRenameStepForTests([&](BomRename::RenameStep step) {
        if (step == BomRename::RenameStep::Looked && !written && QFileInfo::exists(x)
            && !QFileInfo::exists(y)) {
            QFile file(y);
            written = file.open(QIODevice::WriteOnly) && file.write("another app's") == 13;
        }
    });
    result = BomRename::apply({ { again.at(0), x, QVImageCore::getFileVersion(again.at(0)) },
                                { again.at(1), y, QVImageCore::getFileVersion(again.at(1)) } });
    QVERIFY(written);
    QVERIFY(!result.success);
    QVERIFY(!result.incomplete);
    QCOMPARE(result.path, again.at(1));
    QCOMPARE(contentOf(y), QByteArray("another app's"));
    QCOMPARE(contentOf(again.at(0)), againFirst);
    QCOMPARE(contentOf(again.at(1)), againSecond);
    QCOMPARE(entries(other.absolutePath()), QStringList({ "photo-1.png", "photo-2.png", "y.png" }));
#endif
}

void RenameTests::linkRemovesTheHiddenNameOnlyBesideThePhoto()
{
#ifndef Q_OS_UNIX
    QSKIP("Windows renames with MoveFileEx alone: no link to step into");
#else
    // On a volume with hard links but no exclusive rename, after the link out of the hidden name
    // another app removes the new name, or puts its own file there: the hidden name is the
    // photo's only one now, so nothing is removed, and the photo goes back to its own name
    BomRename::setRenameMethodForTests(BomRename::RenameMethod::Link);
    for (const bool replaced : { false, true }) {
        const QStringList paths = makeFolder(replaced ? "link-replaced" : "link-removed", 1);
        const QString folder = QFileInfo(paths.first()).absolutePath();
        const QString x = QDir(folder).filePath("x.png");
        const QByteArray first = contentOf(paths.first());
        bool done = false;
        BomRename::setRenameStepForTests([&](BomRename::RenameStep step) {
            if (step != BomRename::RenameStep::Linked || done || !QFileInfo::exists(x))
                return;
            done = QFile::remove(x);
            if (done && replaced) {
                QFile other(x);
                done = other.open(QIODevice::WriteOnly) && other.write("another app's") == 13;
            }
        });
        const BomRename::Result result = BomRename::apply(
                { { paths.first(), x, QVImageCore::getFileVersion(paths.first()) } });
        BomRename::setRenameStepForTests(nullptr);
        QVERIFY(done);
        QVERIFY(!result.success);
        QVERIFY(!result.incomplete);
        QVERIFY(result.left.isEmpty());
        QCOMPARE(result.path, paths.first());
        QCOMPARE(result.error, BomRename::changedWhileRenamingText());
        QCOMPARE(contentOf(paths.first()), first);
        QCOMPARE(entries(folder),
                 replaced ? QStringList({ "photo-1.png", "x.png" })
                          : QStringList({ "photo-1.png" }));
        if (replaced)
            QCOMPARE(contentOf(x), QByteArray("another app's"));
    }
#endif
}

void RenameTests::hiddenNameThatStaysIsRemovedAtTheEnd()
{
#ifndef Q_OS_UNIX
    QSKIP("Windows renames with MoveFileEx alone: no link to step into");
#else
    if (::geteuid() == 0)
        QSKIP("Folder permissions don't stop root");
    // After the link out of the hidden name, the hidden name can't be removed (here the folder
    // is read-only for a moment): the photo is at its new name, so the move is done, and the
    // hidden name, a second name of it, goes as renaming ends. Where it still can't, it is only
    // logged; the new name is never removed.
    BomRename::setRenameMethodForTests(BomRename::RenameMethod::Link);
    for (const bool lasting : { false, true }) {
        const QStringList paths = makeFolder(lasting ? "second-name-kept" : "second-name", 1);
        const QString folder = QFileInfo(paths.first()).absolutePath();
        const QString x = QDir(folder).filePath("x.png");
        const QByteArray first = contentOf(paths.first());
        const QFile::Permissions open = QFile::permissions(folder);
        const auto restore = qScopeGuard([&]() { QFile::setPermissions(folder, open); });
        bool locked = false;
        BomRename::setRenameStepForTests([&](BomRename::RenameStep step) {
            if (step == BomRename::RenameStep::Linked && !locked)
                locked =
                        QFile::setPermissions(folder,
                                              open
                                                      & ~(QFile::WriteOwner | QFile::WriteUser
                                                          | QFile::WriteGroup | QFile::WriteOther));
            else if (step == BomRename::RenameStep::Renamed && locked && !lasting)
                QFile::setPermissions(folder, open);
        });
        if (lasting)
            QTest::ignoreMessage(QtWarningMsg,
                                 QRegularExpression("couldn't remove the temporary name .*"
                                                    "\\.bom-rename-.* beside .*x\\.png"));
        const BomRename::Result result = BomRename::apply(
                { { paths.first(), x, QVImageCore::getFileVersion(paths.first()) } });
        BomRename::setRenameStepForTests(nullptr);
        QFile::setPermissions(folder, open);
        QVERIFY(locked);
        QVERIFY(result.success);
        QCOMPARE(contentOf(x), first);
        if (lasting) {
            // The hidden name still beside it, the same file
            const QStringList hidden = temporaries(folder);
            QCOMPARE(hidden.size(), 1);
            QCOMPARE(QVImageCore::getFileVersion(hidden.first()), QVImageCore::getFileVersion(x));
        } else {
            QCOMPARE(entries(folder), QStringList({ "x.png" }));
        }
    }
#endif
}

void RenameTests::hiddenNameIsNeverThePhotosLastRemoved()
{
#ifndef Q_OS_UNIX
    QSKIP("Windows renames with MoveFileEx alone: no link to step into");
#else
    if (::geteuid() == 0)
        QSKIP("Folder permissions don't stop root");
    // A → X, B → Y on a volume with hard links. A's hidden name can't be removed after its link
    // (the folder read-only for a moment), so it stays beside X; then another app removes X.
    // As renaming ends the hidden name is A's only one: it stays (only logged), A isn't lost
    BomRename::setRenameMethodForTests(BomRename::RenameMethod::Link);
    const QStringList paths = makeFolder("last-name", 2);
    const QString folder = QFileInfo(paths.first()).absolutePath();
    const QString x = QDir(folder).filePath("x.png");
    const QString y = QDir(folder).filePath("y.png");
    const QByteArray first = contentOf(paths.at(0));
    const QByteArray second = contentOf(paths.at(1));
    const QFile::Permissions open = QFile::permissions(folder);
    const auto restore = qScopeGuard([&]() { QFile::setPermissions(folder, open); });
    int stage = 0;
    BomRename::setRenameStepForTests([&](BomRename::RenameStep step) {
        if (stage == 0 && step == BomRename::RenameStep::Linked) {
            if (QFile::setPermissions(folder,
                                      open
                                              & ~(QFile::WriteOwner | QFile::WriteUser
                                                  | QFile::WriteGroup | QFile::WriteOther)))
                stage = 1;
        } else if (stage == 1 && step == BomRename::RenameStep::Renamed) {
            QFile::setPermissions(folder, open);
            stage = 2;
        } else if (stage == 2 && step == BomRename::RenameStep::Looked) {
            if (QFile::remove(x))
                stage = 3;
        }
    });
    QTest::ignoreMessage(QtWarningMsg,
                         QRegularExpression("couldn't remove the temporary name .*"
                                            "\\.bom-rename-.* beside .*x\\.png"));
    const BomRename::Result result =
            BomRename::apply({ { paths.at(0), x, QVImageCore::getFileVersion(paths.at(0)) },
                               { paths.at(1), y, QVImageCore::getFileVersion(paths.at(1)) } });
    BomRename::setRenameStepForTests(nullptr);
    QCOMPARE(stage, 3);
    QVERIFY(result.success);
    QCOMPARE(contentOf(y), second);
    const QStringList hidden = temporaries(folder);
    QCOMPARE(hidden.size(), 1);
    QCOMPARE(contentOf(hidden.first()), first);
#endif
}

void RenameTests::lookAlikeIsntTakenForThePhoto()
{
    // Where files are told by size and time (FAT, exFAT), two photos can look alike. A → B's name
    // and B → Y; Y can't be had, and A's own name is taken by another app meanwhile, so A goes
    // to another name. Its move to its new name, B's own and B back there, fails: B isn't taken
    // for A, and A is listed where it really is
    BomRename::setStableFileIdsForTests(0);
    const QStringList paths = makeFolder("look-alike", 2);
    const QString folder = QFileInfo(paths.first()).absolutePath();
    const QString a = paths.at(0);
    const QString b = paths.at(1);
    QVERIFY(QFile::remove(b));
    QVERIFY(QFile::copy(a, b));
    for (const QString &path : { a, b }) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadWrite));
        QVERIFY(file.setFileTime(QDateTime(QDate(2026, 11, 28), QTime(9, 0)),
                                 QFileDevice::FileModificationTime));
    }
    const QString y = QDir(folder).filePath("y.png");
    bool taken = false;
    BomRename::setRenameFunctionForTests(
            [&](const QString &from, const QString &to, QString *error) {
                if (to == y) {
                    if (error)
                        *error = QStringLiteral("File exists");
                    return false;
                }
                const bool moved = forward(from, to, error);
                if (moved && from == a && !taken) {
                    QFile other(a);
                    taken = other.open(QIODevice::WriteOnly) && other.write("another app's") == 13;
                }
                return moved;
            });
    const auto bInode = QVImageCore::getFileVersion(b);
    const BomRename::Result result =
            BomRename::apply({ { a, b, QVImageCore::getFileVersion(a) }, { b, y, bInode } });
    BomRename::setRenameFunctionForTests(nullptr);
    QVERIFY(taken);
    QVERIFY(result.incomplete);
    QCOMPARE(result.left.size(), 1);
    QCOMPARE(result.left.first().original, a);
    const QString visible = QDir(folder).filePath("photo-1 2.png");
    QCOMPARE(result.left.first().now, visible);
    // A there, B back under its own name (the same file it was), nothing hidden left
    QVERIFY(temporaries(folder).isEmpty());
    QCOMPARE(QVImageCore::getFileVersion(b).inode, bInode.inode);
    QCOMPARE(contentOf(a), QByteArray("another app's"));
    QCOMPARE(entries(folder), QStringList({ "photo-1 2.png", "photo-1.png", "photo-2.png" }));
}

void RenameTests::unseenMoveIsPutBack()
{
#ifndef Q_OS_UNIX
    QSKIP("Windows renames with MoveFileEx alone: no look after a rename to step into");
#else
    // A rename that went through, after which another app moved the photo on and put its own
    // file where it went (as on a volume without exclusive renames): the photo is at neither
    // name. Renaming counts it as moved: the others go back, it is listed with no place (never
    // "every photo keeps its name"), and the other app's file isn't moved to its name. In the
    // first step (to its temporary name) and in the second (to its new name); once more in the
    // first through a rename function of the tests' own, which says only whether it worked; and
    // in the first where the other app also puts a file of its own at the photo's old name.
    BomRename::setRenameMethodForTests(BomRename::RenameMethod::Look);
    for (int variant = 0; variant < 4; ++variant) {
        const bool secondStep = variant == 1;
        const bool oldNameTaken = variant == 3;
        if (variant == 2) {
            BomRename::setRenameFunctionForTests(
                    [](const QString &from, const QString &to, QString *error) {
                        return forward(from, to, error);
                    });
        }
        const QStringList paths = makeFolder(QStringLiteral("unseen-%1").arg(variant), 3);
        const QString folder = QFileInfo(paths.first()).absolutePath();
        const QDir dir(folder);
        const QString movedOn = dir.filePath("moved-on.png");
        const QByteArray first = contentOf(paths.at(0));
        const QByteArray second = contentOf(paths.at(1));
        const QByteArray third = contentOf(paths.at(2));
        const QStringList targets = { "x.png", "y.png", "z.png" };
        QList<BomRename::Change> changes;
        for (int i = 0; i < paths.size(); ++i) {
            changes << BomRename::Change{ paths.at(i), dir.filePath(targets.at(i)),
                                          QVImageCore::getFileVersion(paths.at(i)) };
        }
        // The second photo, right after it reaches its temporary name, or y.png
        QString replaced;
        BomRename::setRenameStepForTests([&](BomRename::RenameStep step) {
            if (step != BomRename::RenameStep::Renamed || !replaced.isEmpty())
                return;
            QString reached;
            if (secondStep) {
                if (QFileInfo::exists(dir.filePath("y.png")))
                    reached = dir.filePath("y.png");
            } else {
                for (const QString &path : temporaries(folder)) {
                    if (QFileInfo(path).completeBaseName().endsWith(QLatin1String("-1")))
                        reached = path;
                }
            }
            if (!reached.isEmpty() && moveOnAndReplace(reached, movedOn)) {
                replaced = reached;
                if (oldNameTaken) {
                    QFile other(paths.at(1));
                    if (other.open(QIODevice::WriteOnly))
                        other.write("another app's");
                }
            }
        });
        const BomRename::Result result = BomRename::apply(changes);
        QVERIFY(!replaced.isEmpty());
        QVERIFY(!result.success);
        QVERIFY(!result.changedSince);
        QVERIFY(result.incomplete);
        QCOMPARE(result.path, paths.at(1));
        QCOMPARE(result.error, BomRename::changedWhileRenamingText());
        QCOMPARE(result.left.size(), 1);
        QCOMPARE(result.left.first().original, paths.at(1));
        QVERIFY2(result.left.first().now.isEmpty(), qPrintable(result.left.first().now));
        QCOMPARE(result.left.first().error, BomRename::changedWhileRenamingText());
        QCOMPARE(BomRenameWindow::recoveryLine(result.left.first()),
                 QStringLiteral("photo-2.png → Location unknown (It changed while it was being "
                                "renamed)"));
        // The others back with their own contents; the photo where the other app put it; the
        // other app's file where it wrote it, not under the photo's name
        QCOMPARE(contentOf(paths.at(0)), first);
        QCOMPARE(contentOf(paths.at(2)), third);
        QCOMPARE(contentOf(movedOn), second);
        QCOMPARE(contentOf(replaced), QByteArray("another app's"));
        QStringList expected = { "moved-on.png", "photo-1.png", "photo-3.png" };
        expected << QFileInfo(replaced).fileName();
        if (oldNameTaken) {
            QCOMPARE(contentOf(paths.at(1)), QByteArray("another app's"));
            expected << QFileInfo(paths.at(1)).fileName();
        } else {
            QVERIFY(!QFileInfo::exists(paths.at(1)));
        }
        expected.sort();
        QCOMPARE(entries(folder), expected);
        BomRename::setRenameFunctionForTests(nullptr);
    }
#endif
}

void RenameTests::unseenMoveBackIsListed()
{
#ifndef Q_OS_UNIX
    QSKIP("Windows renames with MoveFileEx alone: no look after a rename to step into");
#else
    // A → X, B → Y, on a volume without exclusive renames. Another app takes Y just before B gets
    // there, so both go back; right after A is back under its own name, the other app moves it
    // on and puts its own file there. A isn't taken to be back: it is listed with no place
    BomRename::setRenameMethodForTests(BomRename::RenameMethod::Look);
    const QStringList paths = makeFolder("unseen-back", 2);
    const QDir folder(QFileInfo(paths.first()).absolutePath());
    const QString x = folder.filePath("x.png");
    const QString y = folder.filePath("y.png");
    const QString movedOn = folder.filePath("moved-on.png");
    const QByteArray first = contentOf(paths.at(0));
    const QByteArray second = contentOf(paths.at(1));
    bool blocked = false;
    bool replaced = false;
    BomRename::setRenameStepForTests([&](BomRename::RenameStep step) {
        if (step != BomRename::RenameStep::Renamed)
            return;
        if (!blocked && QFileInfo::exists(x)) {
            QFile other(y);
            blocked = other.open(QIODevice::WriteOnly) && other.write("in the way") == 10;
        } else if (blocked && !replaced && QFileInfo::exists(paths.at(0))) {
            replaced = moveOnAndReplace(paths.at(0), movedOn);
        }
    });
    const BomRename::Result result =
            BomRename::apply({ { paths.at(0), x, QVImageCore::getFileVersion(paths.at(0)) },
                               { paths.at(1), y, QVImageCore::getFileVersion(paths.at(1)) } });
    QVERIFY(blocked);
    QVERIFY(replaced);
    QVERIFY(result.incomplete);
    QCOMPARE(result.path, paths.at(1));
    QCOMPARE(result.left.size(), 1);
    QCOMPARE(result.left.first().original, paths.at(0));
    QVERIFY2(result.left.first().now.isEmpty(), qPrintable(result.left.first().now));
    QCOMPARE(result.left.first().error, BomRename::changedWhileRenamingText());
    // B back; A where the other app put it; its files as it wrote them; nothing hidden left
    QCOMPARE(contentOf(paths.at(1)), second);
    QCOMPARE(contentOf(movedOn), first);
    QCOMPARE(contentOf(paths.at(0)), QByteArray("another app's"));
    QCOMPARE(contentOf(y), QByteArray("in the way"));
    QCOMPARE(entries(folder.absolutePath()),
             QStringList({ "moved-on.png", "photo-1.png", "photo-2.png", "y.png" }));
#endif
}

void RenameTests::doneThoughSaidToFailGoesOn()
{
    // A volume (a network one) can do a rename and still say it failed: where the photo is is
    // what is seen, and it is seen at the name it went to, so the renaming goes on. In the first
    // step (to its temporary name) and in the second (to its new name).
    for (const bool secondStep : { false, true }) {
        const QStringList paths = makeFolder(secondStep ? "said-second" : "said-first", 2);
        const QString folder = QFileInfo(paths.first()).absolutePath();
        const QDir dir(folder);
        const QString x = dir.filePath("x.png");
        const QString y = dir.filePath("y.png");
        const QByteArray first = contentOf(paths.at(0));
        const QByteArray second = contentOf(paths.at(1));
        bool done = false;
        BomRename::setRenameFunctionForTests(
                [&](const QString &from, const QString &to, QString *error) {
                    const bool itsMove = secondStep ? to == y : from == paths.at(1);
                    if (itsMove && !done) {
                        done = forward(from, to, nullptr);
                        if (error)
                            *error = QStringLiteral("Input/output error");
                        return false;
                    }
                    return forward(from, to, error);
                });
        const BomRename::Result result =
                BomRename::apply({ { paths.at(0), x, QVImageCore::getFileVersion(paths.at(0)) },
                                   { paths.at(1), y, QVImageCore::getFileVersion(paths.at(1)) } });
        BomRename::setRenameFunctionForTests(nullptr);
        QVERIFY(done);
        QVERIFY(result.success);
        QVERIFY(result.left.isEmpty());
        QCOMPARE(entries(folder), QStringList({ "x.png", "y.png" }));
        QCOMPARE(contentOf(x), first);
        QCOMPARE(contentOf(y), second);
    }
}

void RenameTests::identityTellsWhereAPhotoIs()
{
    // A move that says it failed, after which another app put its own file at the name the
    // photo left: that name isn't the photo, the one it went to is, and the photo is taken to be
    // there. Forward (into its temporary name: the renaming goes on, the other app's file stays
    // where it wrote it) and back (from a new name to its temporary one: it then gets its own
    // name back, and the other app's file stays)
    for (const bool back : { false, true }) {
        const QStringList paths = makeFolder(back ? "identity-back" : "identity-forward", 2);
        const QString folder = QFileInfo(paths.first()).absolutePath();
        const QDir dir(folder);
        const QString x = dir.filePath("x.png");
        const QString y = dir.filePath("y.png");
        const QByteArray first = contentOf(paths.at(0));
        const QByteArray second = contentOf(paths.at(1));
        // The name the move left, filled
        QString left;
        BomRename::setRenameFunctionForTests(
                [&](const QString &from, const QString &to, QString *error) {
                    if (back && to == y) {
                        if (error)
                            *error = QStringLiteral("File exists");
                        return false;
                    }
                    const bool itsMove = back ? from == x : from == paths.at(1);
                    if (itsMove && left.isEmpty() && forward(from, to, nullptr)) {
                        QFile other(from);
                        if (other.open(QIODevice::WriteOnly) && other.write("another app's") == 13)
                            left = from;
                        if (error)
                            *error = QStringLiteral("Input/output error");
                        return false;
                    }
                    return forward(from, to, error);
                });
        const BomRename::Result result =
                BomRename::apply({ { paths.at(0), x, QVImageCore::getFileVersion(paths.at(0)) },
                                   { paths.at(1), y, QVImageCore::getFileVersion(paths.at(1)) } });
        BomRename::setRenameFunctionForTests(nullptr);
        QVERIFY(!left.isEmpty());
        QCOMPARE(contentOf(left), QByteArray("another app's"));
        QVERIFY(result.left.isEmpty());
        QVERIFY(!result.incomplete);
        QVERIFY(temporaries(folder).isEmpty());
        if (back) {
            // y couldn't be had, so both went back: A from its temporary name, where it was seen
            QVERIFY(!result.success);
            QCOMPARE(result.error, QStringLiteral("File exists"));
            QCOMPARE(contentOf(paths.at(0)), first);
            QCOMPARE(contentOf(paths.at(1)), second);
            QCOMPARE(entries(folder), QStringList({ "photo-1.png", "photo-2.png", "x.png" }));
        } else {
            QVERIFY(result.success);
            QCOMPARE(contentOf(x), first);
            QCOMPARE(contentOf(y), second);
            QCOMPARE(entries(folder), QStringList({ "photo-2.png", "x.png", "y.png" }));
        }
    }
}

void RenameTests::eachMoveLooksFirst()
{
    // A → X, B → Y. While A moves out of the way, another app moves B on and puts its own file at
    // B's name. B is looked at right before its own move: it isn't as it was, so nothing more is
    // renamed, A goes back, and the other app's file isn't taken for B (not moved anywhere)
    const QStringList paths = makeFolder("looks-first", 2);
    const QString folder = QFileInfo(paths.first()).absolutePath();
    const QDir dir(folder);
    const QString movedOn = dir.filePath("moved-on.png");
    const QByteArray first = contentOf(paths.at(0));
    const QByteArray second = contentOf(paths.at(1));
    bool replaced = false;
    BomRename::setRenameFunctionForTests(
            [&](const QString &from, const QString &to, QString *error) {
                const bool moved = forward(from, to, error);
                if (from == paths.at(0) && !replaced)
                    replaced = moveOnAndReplace(paths.at(1), movedOn);
                return moved;
            });
    const BomRename::Result result = BomRename::apply(
            { { paths.at(0), dir.filePath("x.png"), QVImageCore::getFileVersion(paths.at(0)) },
              { paths.at(1), dir.filePath("y.png"), QVImageCore::getFileVersion(paths.at(1)) } });
    BomRename::setRenameFunctionForTests(nullptr);
    QVERIFY(replaced);
    QVERIFY(!result.success);
    QVERIFY(result.changedSince);
    QVERIFY(!result.incomplete);
    QCOMPARE(result.path, paths.at(1));
    QCOMPARE(contentOf(paths.at(0)), first);
    QCOMPARE(contentOf(paths.at(1)), QByteArray("another app's"));
    QCOMPARE(contentOf(movedOn), second);
    QCOMPARE(entries(folder), QStringList({ "moved-on.png", "photo-1.png", "photo-2.png" }));
}

bool RenameTests::renumberingMove(const QString &from, const QString &to, QString *error)
{
    if (!forward(from, to, error))
        return false;
    const QString copy = QFileInfo(to).dir().filePath(QStringLiteral("renumbering.tmp"));
    const QDateTime time = QFileInfo(to).lastModified();
    if (!QFile::copy(to, copy))
        return false;
    {
        QFile file(copy);
        if (!file.open(QIODevice::ReadWrite)
            || !file.setFileTime(time, QFileDevice::FileModificationTime))
            return false;
    }
    return QFile::remove(to) && QFile::rename(copy, to);
}

bool RenameTests::setExactTimes(const QStringList &paths)
{
    for (const QString &path : paths) {
        QFile file(path);
        if (!file.open(QIODevice::ReadWrite)
            || !file.setFileTime(QDateTime(QDate(2026, 11, 28), QTime(9, 0)),
                                 QFileDevice::FileModificationTime))
            return false;
    }
    return true;
}

void RenameTests::renumberingVolumeIsToldBySizeAndTime()
{
    // A volume that gives a renamed file another number without saying so (it isn't FAT or
    // exFAT): after the first move into a hidden name of the renaming's own, the photo is there
    // with its size and time under another number, and from then on photos are told by those,
    // so the renaming goes through instead of losing track of every photo. Its Undo checks each
    // file as it was seen at its new name, the same way: it goes through at once, and refuses a
    // file that really changed since.
    const QStringList paths = makeFolder("renumbering", 3);
    const QString folder = QFileInfo(paths.first()).absolutePath();
    const QDir dir(folder);
    QVERIFY(setExactTimes(paths));
    QList<BomRename::Change> changes;
    QList<QByteArray> contents;
    for (int i = 0; i < paths.size(); ++i) {
        changes << BomRename::Change{ paths.at(i), dir.filePath(QStringLiteral("n%1.png").arg(i)),
                                      QVImageCore::getFileVersion(paths.at(i)) };
        contents << contentOf(paths.at(i));
    }
    // Every move gives the file another number: a copy, with the same time, in its place
    int renumbered = 0;
    BomRename::setRenameFunctionForTests(
            [&](const QString &from, const QString &to, QString *error) {
                const bool moved = renumberingMove(from, to, error);
                renumbered += moved ? 1 : 0;
                return moved;
            });
    const BomRename::Result result = BomRename::apply(changes);
    QCOMPARE(renumbered, 6);
    QVERIFY(result.success);
    for (int i = 0; i < paths.size(); ++i)
        QCOMPARE(contentOf(changes.at(i).to), contents.at(i));
    QCOMPARE(entries(folder), QStringList({ "n0.png", "n1.png", "n2.png" }));
    // What its Undo checks: each file as seen at its new name (another number), by size and time
    QVERIFY(result.bySizeAndTime);
    QCOMPARE(result.renamed.size(), changes.size());
    QList<BomRename::Change> done = changes;
    for (int i = 0; i < done.size(); ++i) {
        QCOMPARE(result.renamed.at(i), QVImageCore::getFileVersion(changes.at(i).to));
        QVERIFY(result.renamed.at(i).inode != changes.at(i).version.inode);
        done[i].version = result.renamed.at(i);
    }

    // Undone at once, even where the volume has given the files yet other numbers by then (as
    // some do when a file is looked up again): every name back, told by size and time as before
    for (const BomRename::Change &change : changes) {
        const QString copy = dir.filePath(QStringLiteral("renumbering.tmp"));
        const QDateTime time = QFileInfo(change.to).lastModified();
        QVERIFY(QFile::copy(change.to, copy));
        {
            QFile file(copy);
            QVERIFY(file.open(QIODevice::ReadWrite));
            QVERIFY(file.setFileTime(time, QFileDevice::FileModificationTime));
        }
        QVERIFY(QFile::remove(change.to) && QFile::rename(copy, change.to));
    }
    const BomRename::Result undone =
            BomRename::apply(BomRename::reversed(done), {}, result.bySizeAndTime);
    QVERIFY(undone.success);
    QCOMPARE(entries(folder), QStringList({ "photo-1.png", "photo-2.png", "photo-3.png" }));
    for (int i = 0; i < paths.size(); ++i)
        QCOMPARE(contentOf(paths.at(i)), contents.at(i));

    // Renamed again, then one of them really changes: its Undo refuses, and nothing moves
    for (int i = 0; i < changes.size(); ++i)
        changes[i].version = QVImageCore::getFileVersion(paths.at(i));
    const BomRename::Result again = BomRename::apply(changes);
    QVERIFY(again.success);
    done = changes;
    for (int i = 0; i < done.size(); ++i)
        done[i].version = again.renamed.at(i);
    {
        QFile file(changes.at(1).to);
        QVERIFY(file.open(QIODevice::Append));
        file.write("more");
    }
    const BomRename::Result refused =
            BomRename::apply(BomRename::reversed(done), {}, again.bySizeAndTime);
    BomRename::setRenameFunctionForTests(nullptr);
    QVERIFY(!refused.success);
    QVERIFY(refused.changedSince);
    QCOMPARE(refused.path, changes.at(1).to);
    QCOMPARE(entries(folder), QStringList({ "n0.png", "n1.png", "n2.png" }));
}

void RenameTests::symbolicLinkIsRenamedItself_data()
{
    QTest::addColumn<int>("method");
    QTest::newRow("exclusive rename") << int(BomRename::RenameMethod::Native);
    QTest::newRow("hard links") << int(BomRename::RenameMethod::Link);
    QTest::newRow("neither") << int(BomRename::RenameMethod::Look);
}

void RenameTests::symbolicLinkIsRenamedItself()
{
#ifndef Q_OS_UNIX
    QSKIP("Symbolic links made by the test are Unix ones (QFile::link makes a shortcut on "
          "Windows)");
#else
    // A symbolic link renamed is the link, told by its own entry (not what it points to, which
    // may change meanwhile without it changing), moved as itself under every way of renaming
    // (a hard link of the link, not of its target), and put back by Undo
    QFETCH(int, method);
    BomRename::setRenameMethodForTests(BomRename::RenameMethod(method));
    const QStringList paths = makeFolder("link-itself", 1);
    const QDir folder(QFileInfo(paths.first()).absolutePath());
    const QString link = folder.filePath("link.png");
    const QString x = folder.filePath("x.png");
    QVERIFY(QFile::link(QStringLiteral("photo-1.png"), link));
    const QVImageCore::FileVersion entry = BomRename::entryVersion(link);
    QVERIFY(entry.size >= 0);
    QVERIFY(entry.inode != QVImageCore::getFileVersion(link).inode);
    // What it points to rewritten: the link itself is as it was, so it is renamed
    {
        QFile file(paths.first());
        QVERIFY(file.open(QIODevice::Append));
        file.write("more");
    }
    const QByteArray target = contentOf(paths.first());
    const BomRename::Result result = BomRename::apply({ { link, x, entry } });
    QVERIFY(result.success);
    QVERIFY(QFileInfo(x).isSymLink());
    QCOMPARE(QFile::symLinkTarget(x), paths.first());
    QVERIFY(!QFileInfo(paths.first()).isSymLink());
    QCOMPARE(contentOf(paths.first()), target);
    QCOMPARE(entries(folder.absolutePath()), QStringList({ "photo-1.png", "x.png" }));
    // Undo, by the link as seen at its new name
    QCOMPARE(result.renamed.size(), 1);
    const BomRename::Result undone =
            BomRename::apply({ { x, link, result.renamed.first() } }, {}, result.bySizeAndTime);
    QVERIFY(undone.success);
    QVERIFY(QFileInfo(link).isSymLink());
    QCOMPARE(QFile::symLinkTarget(link), paths.first());
    QCOMPARE(entries(folder.absolutePath()), QStringList({ "link.png", "photo-1.png" }));
#endif
}

void RenameTests::rollbackGivesNoPlaceItCantVouchFor()
{
    // A → X, B → Y. After A reached X, another app moves it on to Z and puts its own file at X,
    // then Y can't be had. X isn't A any more: A is listed with no place, X is left alone
    const QStringList paths = makeFolder("vouch", 2);
    const QDir folder(QFileInfo(paths.first()).absolutePath());
    const QString x = folder.filePath("x.png");
    const QString z = folder.filePath("z.png");
    QByteArray first;
    {
        QFile file(paths.first());
        QVERIFY(file.open(QIODevice::ReadOnly));
        first = file.readAll();
    }
    BomRename::setRenameFunctionForTests(
            [&](const QString &from, const QString &to, QString *error) {
                if (QFileInfo(to).fileName() == QLatin1String("y.png")) {
                    if (!QFile::rename(x, z))
                        return false;
                    QFile other(x);
                    if (!other.open(QIODevice::WriteOnly))
                        return false;
                    other.write("another app's");
                    if (error)
                        *error = QStringLiteral("File exists");
                    return false;
                }
                return forward(from, to, error);
            });
    const BomRename::Result result =
            BomRename::apply({ { paths.at(0), x, QVImageCore::getFileVersion(paths.at(0)) },
                               { paths.at(1), folder.filePath("y.png"),
                                 QVImageCore::getFileVersion(paths.at(1)) } });
    QVERIFY(result.incomplete);
    QCOMPARE(result.left.size(), 1);
    QCOMPARE(result.left.first().original, paths.at(0));
    QVERIFY(result.left.first().now.isEmpty());
    QCOMPARE(result.left.first().error, BomRename::changedWhileRenamingText());
    QCOMPARE(BomRenameWindow::recoveryLine(result.left.first()),
             QStringLiteral("photo-1.png → Location unknown (It changed while it was being "
                            "renamed)"));
    // The other app's file as it wrote it; the photo where it put it; B back
    QFile other(x);
    QVERIFY(other.open(QIODevice::ReadOnly));
    QCOMPARE(other.readAll(), QByteArray("another app's"));
    QFile moved(z);
    QVERIFY(moved.open(QIODevice::ReadOnly));
    QCOMPARE(moved.readAll(), first);
    QVERIFY(QFileInfo::exists(paths.at(1)));
}

void RenameTests::rollbackLooksAgainAfterAFailedMove()
{
    // A → X, B → Y. Y can't be had, and moving A back from X fails: meanwhile another app moved
    // A on and put its own file at X. X was A when looked at before the move, but isn't after:
    // A is listed with no place, not at X
    const QStringList paths = makeFolder("look-again", 2);
    const QDir folder(QFileInfo(paths.first()).absolutePath());
    const QString x = folder.filePath("x.png");
    const QString y = folder.filePath("y.png");
    const QString movedOn = folder.filePath("moved-on.png");
    const QByteArray first = contentOf(paths.at(0));
    bool replaced = false;
    BomRename::setRenameFunctionForTests(
            [&](const QString &from, const QString &to, QString *error) {
                if (to == y) {
                    if (error)
                        *error = QStringLiteral("File exists");
                    return false;
                }
                if (from == x) {
                    replaced = moveOnAndReplace(x, movedOn);
                    if (error)
                        *error = QStringLiteral("Input/output error");
                    return false;
                }
                return forward(from, to, error);
            });
    const BomRename::Result result =
            BomRename::apply({ { paths.at(0), x, QVImageCore::getFileVersion(paths.at(0)) },
                               { paths.at(1), y, QVImageCore::getFileVersion(paths.at(1)) } });
    QVERIFY(replaced);
    QVERIFY(result.incomplete);
    QCOMPARE(result.left.size(), 1);
    QCOMPARE(result.left.first().original, paths.at(0));
    QVERIFY2(result.left.first().now.isEmpty(), qPrintable(result.left.first().now));
    QCOMPARE(result.left.first().error, BomRename::changedWhileRenamingText());
    // The other app's file as it wrote it; the photo where it put it; B back
    QCOMPARE(contentOf(x), QByteArray("another app's"));
    QCOMPARE(contentOf(movedOn), first);
    QVERIFY(QFileInfo::exists(paths.at(1)));
    QCOMPARE(entries(folder.absolutePath()),
             QStringList({ "moved-on.png", "photo-2.png", "x.png" }));
}

void RenameTests::rollbackMovesOnlyThePhoto()
{
    // A → X, B → Y. While B waits under its temporary name, another app moves it on and puts its
    // own file there; then Y can't be had. Putting back moves only photos: the other app's file
    // isn't given B's name, and B is listed with no place, not as having its name back
    const QStringList paths = makeFolder("only-the-photo", 2);
    const QDir folder(QFileInfo(paths.first()).absolutePath());
    const QString y = folder.filePath("y.png");
    const QString movedOn = folder.filePath("moved-on.png");
    const QByteArray second = contentOf(paths.at(1));
    QString replaced;
    BomRename::setRenameFunctionForTests(
            [&](const QString &from, const QString &to, QString *error) {
                if (to == y) {
                    if (moveOnAndReplace(from, movedOn))
                        replaced = from;
                    if (error)
                        *error = QStringLiteral("File exists");
                    return false;
                }
                return forward(from, to, error);
            });
    const BomRename::Result result = BomRename::apply(
            { { paths.at(0), folder.filePath("x.png"), QVImageCore::getFileVersion(paths.at(0)) },
              { paths.at(1), y, QVImageCore::getFileVersion(paths.at(1)) } });
    QVERIFY(!replaced.isEmpty());
    QVERIFY(result.incomplete);
    QCOMPARE(result.left.size(), 1);
    QCOMPARE(result.left.first().original, paths.at(1));
    QVERIFY2(result.left.first().now.isEmpty(), qPrintable(result.left.first().now));
    QCOMPARE(result.left.first().error, BomRename::changedWhileRenamingText());
    // A back; B's name free; B where the other app put it; its file under the name it wrote
    QVERIFY(QFileInfo::exists(paths.at(0)));
    QVERIFY(!QFileInfo::exists(paths.at(1)));
    QCOMPARE(contentOf(movedOn), second);
    QCOMPARE(contentOf(replaced), QByteArray("another app's"));
    QCOMPARE(temporaries(folder.absolutePath()), QStringList(replaced));

    // The same, where B is moved on and replaced while its move back to its own name fails: the
    // other app's file isn't moved to another name of B's either
    const QStringList again = makeFolder("only-the-photo-again", 2);
    const QDir other(QFileInfo(again.first()).absolutePath());
    const QString otherY = other.filePath("y.png");
    const QString otherMovedOn = other.filePath("moved-on.png");
    const QByteArray otherSecond = contentOf(again.at(1));
    QString otherReplaced;
    BomRename::setRenameFunctionForTests(
            [&](const QString &from, const QString &to, QString *error) {
                if (to == otherY) {
                    if (error)
                        *error = QStringLiteral("File exists");
                    return false;
                }
                if (to == again.at(1)) {
                    if (moveOnAndReplace(from, otherMovedOn))
                        otherReplaced = from;
                    if (error)
                        *error = QStringLiteral("Input/output error");
                    return false;
                }
                return forward(from, to, error);
            });
    const BomRename::Result moveBack = BomRename::apply(
            { { again.at(0), other.filePath("x.png"), QVImageCore::getFileVersion(again.at(0)) },
              { again.at(1), otherY, QVImageCore::getFileVersion(again.at(1)) } });
    QVERIFY(!otherReplaced.isEmpty());
    QCOMPARE(moveBack.left.size(), 1);
    QCOMPARE(moveBack.left.first().original, again.at(1));
    QVERIFY2(moveBack.left.first().now.isEmpty(), qPrintable(moveBack.left.first().now));
    QCOMPARE(contentOf(otherMovedOn), otherSecond);
    QCOMPARE(contentOf(otherReplaced), QByteArray("another app's"));
    QStringList expected = { "moved-on.png", "photo-1.png", QFileInfo(otherReplaced).fileName() };
    expected.sort();
    QCOMPARE(entries(other.absolutePath()), expected);
}

void RenameTests::unstableFileIdsGoBySizeAndTime()
{
    // Where a volume renumbers a renamed file (FAT, exFAT), a file is told by its size and time
    const QStringList paths = makeFolder("unstable", 2);
    const QString folder = QFileInfo(paths.first()).absolutePath();
    QVERIFY(BomRename::hasStableFileIds(folder));
    QVImageCore::FileVersion renumbered = QVImageCore::getFileVersion(paths.first());
    renumbered.inode += 1;
    QVERIFY(!BomRename::isUnchanged(paths.first(), renumbered, true));
    QVERIFY(!BomRename::isSameFile(paths.first(), renumbered, true));
    QVERIFY(BomRename::isUnchanged(paths.first(), renumbered, false));
    QVERIFY(BomRename::isSameFile(paths.first(), renumbered, false));
    // A changed file is changed either way
    {
        QFile file(paths.first());
        QVERIFY(file.open(QIODevice::Append));
        file.write("more");
    }
    QVERIFY(!BomRename::isUnchanged(paths.first(), renumbered, false));
    QVERIFY(!BomRename::isSameFile(paths.first(), renumbered, false));

    // A rename and its Undo go by size and time there: the Undo, which checks the renamed files
    // against their versions from before, goes ahead even though the numbers would differ
    BomRename::setStableFileIdsForTests(0);
    QVERIFY(!BomRename::hasStableFileIds(folder));
    QList<BomRename::Change> changes = {
        { paths.at(0), QDir(folder).filePath("a.png"), QVImageCore::getFileVersion(paths.at(0)) },
        { paths.at(1), QDir(folder).filePath("b.png"), QVImageCore::getFileVersion(paths.at(1)) },
    };
    for (BomRename::Change &change : changes)
        change.version.inode += 1;
    QVERIFY(BomRename::apply(changes).success);
    QVERIFY(BomRename::apply(BomRename::reversed(changes)).success);
    QCOMPARE(entries(folder), QStringList({ "photo-1.png", "photo-2.png" }));
    BomRename::setStableFileIdsForTests(-1);
    // With file numbers kept, the same renumbered versions are refused
    QVERIFY(BomRename::apply(changes).changedSince);
}

void RenameTests::hiddenTemporaryIsReportedAndRecoverable()
{
    // Where no visible name can be had, the photo stays under its hidden temporary name: the
    // result says which, so it can be found and recovered
    const QStringList paths = makeFolder("hidden", 2);
    const QString folder = QFileInfo(paths.first()).absolutePath();
    QByteArray second;
    {
        QFile file(paths.at(1));
        QVERIFY(file.open(QIODevice::ReadOnly));
        second = file.readAll();
    }
    const QList<BomRename::Change> changes = {
        { paths.at(0), QDir(folder).filePath("x.png"), QVImageCore::getFileVersion(paths.at(0)) },
        { paths.at(1), QDir(folder).filePath("y.png"), QVImageCore::getFileVersion(paths.at(1)) },
    };
    // The second photo's temporary file can't be moved at all
    BomRename::setRenameFunctionForTests([&](const QString &from, const QString &to,
                                             QString *error) {
        const QString name = QFileInfo(from).completeBaseName();
        if (name.startsWith(QLatin1String(".bom-rename-")) && name.endsWith(QLatin1String("-1"))) {
            if (error)
                *error = QStringLiteral("Operation not permitted");
            return false;
        }
        return QFile::rename(from, to);
    });
    const BomRename::Result result = BomRename::apply(changes);
    QVERIFY(!result.success);
    QVERIFY(result.incomplete);
    QCOMPARE(result.left.size(), 1);
    const BomRename::Result::Left left = result.left.first();
    QCOMPARE(left.original, paths.at(1));
    QVERIFY(QFileInfo(left.now).fileName().startsWith(QLatin1String(".bom-rename-")));
    // Still a photo of its kind there
    QCOMPARE(QFileInfo(left.now).suffix(), QStringLiteral("png"));
    QCOMPARE(QFileInfo(left.now).absolutePath(), folder);
    QCOMPARE(left.error, QStringLiteral("Operation not permitted"));
    QVERIFY(QFileInfo::exists(paths.at(0)));
    // It is there, whole, and comes back to its name from where the result says it is
    BomRename::setRenameFunctionForTests(nullptr);
    {
        QFile hidden(left.now);
        QVERIFY(hidden.open(QIODevice::ReadOnly));
        QCOMPARE(hidden.readAll(), second);
    }
    QVERIFY(QFile::rename(left.now, left.original));
    QCOMPARE(entries(folder), QStringList({ "photo-1.png", "photo-2.png" }));
}

void RenameTests::sanitisingEverywhere()
{
    // Every system's folder separators and the characters Windows doesn't allow become "-", on
    // every system, and control characters go
    QCOMPARE(BomRename::sanitized(QStringLiteral("Exports\\Trip/Day:1")),
             QStringLiteral("Exports-Trip-Day-1"));
    QCOMPARE(BomRename::sanitized(QStringLiteral("a*b?c\"d<e>f|g")),
             QStringLiteral("a-b-c-d-e-f-g"));
    QCOMPARE(BomRename::sanitized(QStringLiteral("tab\there\nnew")), QStringLiteral("tabherenew"));
    QVERIFY(BomRename::isFileName(QStringLiteral("2026-11-28_001.jpg")));
    QVERIFY(!BomRename::isFileName(QStringLiteral("Exports/Trip.jpg")));
    QVERIFY(!BomRename::isFileName(QStringLiteral("..")));
    QVERIFY(!BomRename::isFileName(QString()));

    // The original name is made fit too ("IMG:001.jpg" is a name on macOS)
    const QList<Photo> photos = { photo("IMG:001.jpg", QDateTime(QDate(2026, 11, 28), QTime(9, 0))),
                                  photo("a\\b.jpg", QDateTime(QDate(2026, 11, 28), QTime(9, 1))) };
    Rule rule;
    rule.preset = Preset::DateName;
    const BomRename::Preview preview = BomRename::preview(rule, photos, {});
    QCOMPARE(names(preview), QStringList({ "2026-11-28_IMG-001.jpg", "2026-11-28_a-b.jpg" }));
    // And words that would reach into a folder stay one name
    rule.preset = Preset::WordsNumber;
    rule.words = QStringLiteral("Exports\\Trip");
    QCOMPARE(BomRename::preview(rule, photos, {}).rows.first().newName,
             QStringLiteral("Exports-Trip_001.jpg"));
}

void RenameTests::refusesNamesOutsideTheFolder()
{
    const QStringList paths = makeFolder("outside", 2);
    const QString folder = QFileInfo(paths.first()).absolutePath();
    QVERIFY(QDir(folder).mkdir("Exports"));
    const QStringList before = entries(folder);
    // A name with a folder in it, and a name in another folder: nothing moves
    for (const QString &target :
         { QDir(folder).filePath("Exports/Trip.png"), dataDir.filePath("elsewhere.png") }) {
        const BomRename::Result result = BomRename::apply(
                { { paths.at(0), target, QVImageCore::getFileVersion(paths.at(0)) },
                  { paths.at(1), QDir(folder).filePath("b.png"),
                    QVImageCore::getFileVersion(paths.at(1)) } });
        QVERIFY(!result.success);
        QVERIFY(result.invalidName);
        QCOMPARE(result.path, target);
        QCOMPARE(entries(folder), before);
    }
    QVERIFY(QDir(QDir(folder).filePath("Exports")).isEmpty());
}

void RenameTests::checksPhotosKeepingTheirNames()
{
    // A photo the preview showed keeping its name is checked too: gone or changed, nothing is
    // renamed
    const QStringList paths = makeFolder("keeping", 2);
    const QString folder = QFileInfo(paths.first()).absolutePath();
    const QList<BomRename::Change> changes = { { paths.at(0), QDir(folder).filePath("x.png"),
                                                 QVImageCore::getFileVersion(paths.at(0)) } };
    const QList<BomRename::Change> unchanged = { { paths.at(1), paths.at(1),
                                                   QVImageCore::getFileVersion(paths.at(1)) } };
    {
        QFile file(paths.at(1));
        QVERIFY(file.open(QIODevice::Append));
        file.write("more");
    }
    BomRename::Result result = BomRename::apply(changes, unchanged);
    QVERIFY(result.changedSince);
    QCOMPARE(result.path, paths.at(1));
    QVERIFY(QFile::remove(paths.at(1)));
    result = BomRename::apply(changes, unchanged);
    QVERIFY(result.changedSince);
    QCOMPARE(entries(folder), QStringList({ "photo-1.png" }));
    // Without it in the preview, the rename goes ahead
    QVERIFY(BomRename::apply(changes, {}).success);
    QCOMPARE(entries(folder), QStringList({ "x.png" }));
}

void RenameTests::caseSensitiveVolumes()
{
    // Only a photo's own entry gives its name up: where a volume tells case apart, "TRIP.JPG"
    // staying beside the photo "trip.jpg" keeps the name "Trip.jpg" taken
    QCOMPARE(BomRename::withoutEntries({ "trip.jpg", "TRIP.JPG", "x.jpg" }, { "trip.jpg" }),
             QStringList({ "TRIP.JPG", "x.jpg" }));
    QCOMPARE(BomRename::withoutEntries({ "TRIP.JPG", "x.jpg" }, { "trip.jpg" }),
             QStringList({ "x.jpg" }));
    const QString decomposed =
            QString::fromUtf8("제주.jpg").normalized(QString::NormalizationForm_D);
    QCOMPARE(BomRename::withoutEntries({ decomposed }, { QString::fromUtf8("제주.jpg") }),
             QStringList());
    const QList<Photo> trip = { photo("trip.jpg", QDateTime(QDate(2026, 11, 28), QTime(9, 0))) };
    Rule rule;
    rule.preset = Preset::WordsNumber;
    rule.words = QStringLiteral("Trip");
    const BomRename::Preview preview = BomRename::preview(
            rule, trip, BomRename::withoutEntries({ "trip.jpg", "TRIP.JPG" }, { "trip.jpg" }));
    QCOMPARE(preview.rows.first().newName, QStringLiteral("Trip.jpg"));
    QCOMPARE(preview.clashes, 1);

    // On such a volume (Linux, case-sensitive APFS), the files themselves
    const QString folder = dataDir.filePath(QStringLiteral("case-%1").arg(++folders));
    QVERIFY(QDir().mkpath(folder));
    {
        QFile lower(QDir(folder).filePath("trip.jpg"));
        QVERIFY(lower.open(QIODevice::WriteOnly));
        lower.write("lower");
    }
    if (QFileInfo::exists(QDir(folder).filePath("TRIP.JPG")))
        QSKIP("This volume ignores case");
    {
        QFile upper(QDir(folder).filePath("TRIP.JPG"));
        QVERIFY(upper.open(QIODevice::WriteOnly));
        upper.write("upper");
    }
    Photo onDisk = BomRename::photoAt(QDir(folder).filePath("trip.jpg"));
    BomRename::readPhoto(onDisk, false);
    QCOMPARE(BomRename::otherNames(folder, { onDisk }), QStringList({ "TRIP.JPG" }));
    const BomRename::Result result = BomRename::apply(
            { { onDisk.path, QDir(folder).filePath("Trip.jpg"), onDisk.version } });
    QVERIFY(result.changedSince);
    QCOMPARE(entries(folder), QStringList({ "TRIP.JPG", "trip.jpg" }));
}

void RenameTests::checksBeforeRenaming()
{
    // Gone
    QStringList paths = makeFolder("gone", 2);
    QString folder = QFileInfo(paths.first()).absolutePath();
    QList<BomRename::Change> changes = {
        { paths.at(0), QDir(folder).filePath("x.png"), QVImageCore::getFileVersion(paths.at(0)) },
        { paths.at(1), QDir(folder).filePath("y.png"), QVImageCore::getFileVersion(paths.at(1)) },
    };
    QVERIFY(QFile::remove(paths.at(1)));
    BomRename::Result result = BomRename::apply(changes);
    QVERIFY(!result.success);
    QVERIFY(result.changedSince);
    QCOMPARE(result.path, paths.at(1));
    QCOMPARE(entries(folder), QStringList({ "photo-1.png" }));

    // Changed since: written again
    paths = makeFolder("changed", 2);
    folder = QFileInfo(paths.first()).absolutePath();
    changes = {
        { paths.at(0), QDir(folder).filePath("x.png"), QVImageCore::getFileVersion(paths.at(0)) },
        { paths.at(1), QDir(folder).filePath("y.png"), QVImageCore::getFileVersion(paths.at(1)) },
    };
    {
        QFile file(paths.at(0));
        QVERIFY(file.open(QIODevice::Append));
        file.write("more");
    }
    result = BomRename::apply(changes);
    QVERIFY(result.changedSince);
    QCOMPARE(result.path, paths.at(0));
    QCOMPARE(entries(folder), QStringList({ "photo-1.png", "photo-2.png" }));

    // A new name taken since by another file (in other letters' case)
    changes[0].version = QVImageCore::getFileVersion(paths.at(0));
    {
        QFile file(QDir(folder).filePath("Y.PNG"));
        QVERIFY(file.open(QIODevice::WriteOnly));
    }
    result = BomRename::apply(changes);
    QVERIFY(result.changedSince);
    QCOMPARE(QFileInfo(result.path).fileName(), QStringLiteral("y.png"));
    QCOMPARE(entries(folder), QStringList({ "Y.PNG", "photo-1.png", "photo-2.png" }));
}

void RenameTests::undoRestoresAll()
{
    const QStringList paths = makeFolder("undo", 3);
    const QString folder = QFileInfo(paths.first()).absolutePath();
    QList<BomRename::Change> changes = {
        { paths.at(0), paths.at(1), QVImageCore::getFileVersion(paths.at(0)) },
        { paths.at(1), QDir(folder).filePath("b.png"), QVImageCore::getFileVersion(paths.at(1)) },
        { paths.at(2), paths.at(0), QVImageCore::getFileVersion(paths.at(2)) },
    };
    const qint64 size0 = QFileInfo(paths.at(0)).size();
    const qint64 size1 = QFileInfo(paths.at(1)).size();
    const qint64 size2 = QFileInfo(paths.at(2)).size();
    QVERIFY(BomRename::apply(changes).success);
    QCOMPARE(entries(folder), QStringList({ "b.png", "photo-1.png", "photo-2.png" }));
    QVERIFY(BomRename::apply(BomRename::reversed(changes)).success);
    QCOMPARE(entries(folder), QStringList({ "photo-1.png", "photo-2.png", "photo-3.png" }));
    QCOMPARE(QFileInfo(paths.at(0)).size(), size0);
    QCOMPARE(QFileInfo(paths.at(1)).size(), size1);
    QCOMPARE(QFileInfo(paths.at(2)).size(), size2);
}

void RenameTests::windowRenamesThisPhoto()
{
    const QStringList paths = makeFolder("this", 3);
    setTaken("photo-2.png", QDateTime(QDate(2026, 11, 28), QTime(9, 14, 31)));
    MainWindow *window = showWindow();
    QVERIFY(window);
    window->openFile(paths.at(1));
    QVERIFY(waitForPhoto(window, paths.at(1)));

    window->rename();
    BomRenameWindow *rename = renameWindow(window);
    QVERIFY(rename);
    // This photo, the date taken without a number
    QVERIFY(!rename->isFolderScope());
    QVERIFY(rename->offersFolder());
    QCOMPARE(rename->preview().rows.size(), 1);
    QCOMPARE(rename->preview().rows.first().newName, QStringLiteral("2026-11-28.png"));
    auto *mainButton = rename->findChild<QPushButton *>("renameButton");
    QVERIFY(mainButton->isEnabled());
    QCOMPARE(mainButton->text(), QStringLiteral("Rename"));
    // The number rows aren't there for one photo
    QVERIFY(!rename->findChild<QSpinBox *>("start")->isVisibleTo(rename));
    mainButton->click();

    // Renamed; the window follows the photo to its new name, the folder lists it, the note offers
    // Undo
    const QString renamed = QFileInfo(paths.at(1)).absoluteDir().filePath("2026-11-28.png");
    QTRY_VERIFY(!window->findChild<BomRenameWindow *>());
    QVERIFY(QFileInfo::exists(renamed));
    QVERIFY(!QFileInfo::exists(paths.at(1)));
    QVERIFY(waitForPhoto(window, renamed));
    QCOMPARE(window->getCurrentFileDetails().folderFileInfoList.size(), 3);
    QCOMPARE(window->getCurrentFileDetails().loadedIndexInFolder, 0);
    auto *toast = window->findChild<BomToast *>();
    QTRY_VERIFY(toast->isShowing());
    QCOMPARE(toast->text(), QStringLiteral("Renamed"));
    QCOMPARE(toast->actionText(), QStringLiteral("Undo"));

    toast->actionButton()->click();
    QTRY_VERIFY(QFileInfo::exists(paths.at(1)));
    QVERIFY(!QFileInfo::exists(renamed));
    QVERIFY(waitForPhoto(window, paths.at(1)));
    QCOMPARE(window->getCurrentFileDetails().loadedIndexInFolder, 1);
    closeWindow(window);
}

void RenameTests::windowRenamesTheFolder()
{
    const QStringList paths = makeFolder("folder", 4, "IMG");
    const QString folder = QFileInfo(paths.first()).absolutePath();
    setTaken("IMG-1.png", QDateTime(QDate(2026, 11, 28), QTime(9, 12, 4)));
    setTaken("IMG-2.png", QDateTime(QDate(2026, 11, 28), QTime(9, 14, 31)));
    // IMG-3 says nothing: its modification date
    setTaken("IMG-4.png", QDateTime(QDate(2026, 11, 30), QTime(8, 47, 2)));
    const QDate modified = QFileInfo(paths.at(2)).lastModified().date();
    MainWindow *window = showWindow();
    QVERIFY(window);
    window->openFile(paths.at(2));
    QVERIFY(waitForPhoto(window, paths.at(2)));

    window->rename();
    BomRenameWindow *rename = renameWindow(window);
    QVERIFY(rename);
    rename->setFolderScope(true);
    QTRY_VERIFY(!rename->isReading());
    QTRY_VERIFY(!rename->preview().pending);
    const QStringList expected = { "2026-11-28_001.png", "2026-11-28_002.png",
                                   modified.toString("yyyy-MM-dd") + "_003.png",
                                   "2026-11-30_004.png" };
    QCOMPARE(names(rename->preview()), expected);
    QVERIFY(rename->preview().usesModified);
    auto *notes = rename->findChild<QLabel *>("notes");
    QVERIFY(notes->isVisibleTo(rename));
    QVERIFY(notes->text().contains(QStringLiteral("date they were changed")));
    QVERIFY(notes->text().contains(QStringLiteral("photo order")));
    auto *mainButton = rename->findChild<QPushButton *>("renameButton");
    QCOMPARE(mainButton->text(), QStringLiteral("Rename 4"));
    QCOMPARE(rename->findChild<QLabel *>("count")->text(), QStringLiteral("4 will change"));
    mainButton->click();

    QTRY_VERIFY(!window->findChild<BomRenameWindow *>());
    QStringList sorted = expected;
    sorted.sort();
    QCOMPARE(entries(folder), sorted);
    // The photo showing followed (the third), and the folder lists the new names
    QVERIFY(waitForPhoto(window, QDir(folder).filePath(expected.at(2))));
    QStringList listed;
    for (const auto &file : window->getCurrentFileDetails().folderFileInfoList)
        listed << file.fileName;
    QCOMPARE(listed, sorted);
    auto *toast = window->findChild<BomToast *>();
    QTRY_VERIFY(toast->isShowing());
    QCOMPARE(toast->text(), QStringLiteral("Renamed 4 Photos"));

    // Undo puts every name back and follows the photo
    toast->actionButton()->click();
    QTRY_COMPARE(entries(folder),
                 QStringList({ "IMG-1.png", "IMG-2.png", "IMG-3.png", "IMG-4.png" }));
    QVERIFY(waitForPhoto(window, paths.at(2)));
    closeWindow(window);
}

void RenameTests::windowBlocksClashes()
{
    const QStringList paths = makeFolder("clash", 3);
    const QString folder = QFileInfo(paths.first()).absolutePath();
    for (const QString &name : { "photo-1.png", "photo-2.png", "photo-3.png" })
        setTaken(name, QDateTime(QDate(2026, 11, 28), QTime(9, 0)));
    MainWindow *window = showWindow();
    QVERIFY(window);
    window->openFile(paths.at(0));
    QVERIFY(waitForPhoto(window, paths.at(0)));
    window->rename();
    BomRenameWindow *rename = renameWindow(window);
    QVERIFY(rename);
    rename->setFolderScope(true);
    rename->choosePreset(Preset::Date);
    QTRY_VERIFY(!rename->preview().pending);
    // The time to the second is the same too: all three clash
    QCOMPARE(rename->preview().clashes, 3);
    auto *mainButton = rename->findChild<QPushButton *>("renameButton");
    QVERIFY(!mainButton->isEnabled());
    auto *problem = rename->findChild<QLabel *>("problem");
    QVERIFY(problem->isVisibleTo(rename));
    QCOMPARE(problem->text(), QStringLiteral("3 photos would get the same name."));
    auto *addNumber = rename->findChild<QPushButton *>("addNumber");
    QVERIFY(addNumber->isVisibleTo(rename));
    auto *list = rename->findChild<BomEdit::PreviewList *>("previewList");
    QVERIFY(list->rows().first().state == BomEdit::PreviewList::State::Clashes);

    // The fix adds a number after the names and changes nothing else: the rule, its date with
    // the time; the rename can go
    addNumber->click();
    QVERIFY(rename->rule().preset == Preset::Date);
    QVERIFY(rename->rule().dateStyle == DateStyle::WithTime);
    QCOMPARE(rename->preview().rows.first().newName, QStringLiteral("2026-11-28 09.00.00_001.png"));
    QCOMPARE(rename->preview().rows.last().newName, QStringLiteral("2026-11-28 09.00.00_003.png"));
    QCOMPARE(rename->preview().clashes, 0);
    QVERIFY(mainButton->isEnabled());
    QVERIFY(!problem->isVisibleTo(rename));

    // A single photo whose name is taken: the fix numbers it
    rename->setFolderScope(false);
    rename->choosePreset(Preset::DateNumber);
    {
        QFile file(QDir(folder).filePath("2026-11-28.png"));
        QVERIFY(file.open(QIODevice::WriteOnly));
    }
    rename->reject();
    QTRY_VERIFY(!window->findChild<BomRenameWindow *>());
    window->rename();
    rename = renameWindow(window);
    QCOMPARE(rename->preview().rows.first().newName, QStringLiteral("2026-11-28.png"));
    QCOMPARE(rename->preview().clashes, 1);
    addNumber = rename->findChild<QPushButton *>("addNumber");
    QVERIFY(addNumber->isVisibleTo(rename));
    addNumber->click();
    QCOMPARE(rename->preview().rows.first().newName, QStringLiteral("2026-11-28_001.png"));
    QCOMPARE(rename->preview().clashes, 0);
    QVERIFY(rename->findChild<QSpinBox *>("start")->isVisibleTo(rename));
    closeWindow(window);
}

void RenameTests::windowSaysWhatChangedSince()
{
    const QStringList paths = makeFolder("since", 3);
    const QString folder = QFileInfo(paths.first()).absolutePath();
    MainWindow *window = showWindow();
    QVERIFY(window);
    window->openFile(paths.at(0));
    QVERIFY(waitForPhoto(window, paths.at(0)));
    window->rename();
    BomRenameWindow *rename = renameWindow(window);
    rename->setFolderScope(true);
    rename->choosePreset(Preset::WordsNumber);
    QTRY_VERIFY(!rename->preview().pending);
    // Another app writes one of them again meanwhile
    {
        QFile file(paths.at(2));
        QVERIFY(file.open(QIODevice::Append));
        file.write("more");
    }
    rename->findChild<QPushButton *>("renameButton")->click();
    // Nothing renamed; the window says so and reads the folder again
    QCOMPARE(entries(folder), QStringList({ "photo-1.png", "photo-2.png", "photo-3.png" }));
    QVERIFY(window->findChild<BomRenameWindow *>());
    auto *problem = rename->findChild<QLabel *>("problem");
    QVERIFY(problem->isVisibleTo(rename));
    QVERIFY(problem->text().contains(QStringLiteral("nothing was renamed")));
    QVERIFY(!window->findChild<BomToast *>()->isShowing());
    // Read again, it renames
    QTRY_VERIFY(!rename->preview().pending);
    rename->findChild<QPushButton *>("renameButton")->click();
    QTRY_VERIFY(!window->findChild<BomRenameWindow *>());
    QCOMPARE(entries(folder).size(), 3);
    QVERIFY(entries(folder).first().endsWith(QStringLiteral("_001.png")));
    closeWindow(window);
}

void RenameTests::windowKeepsNamesOnFailure()
{
    const QStringList paths = makeFolder("refused", 3);
    const QString folder = QFileInfo(paths.first()).absolutePath();
    MainWindow *window = showWindow();
    QVERIFY(window);
    window->openFile(paths.at(1));
    QVERIFY(waitForPhoto(window, paths.at(1)));
    window->rename();
    BomRenameWindow *rename = renameWindow(window);
    rename->setFolderScope(true);
    rename->choosePreset(Preset::WordsNumber);
    QTRY_VERIFY(!rename->preview().pending);
    // The last photo can't take its new name
    BomRename::setRenameFunctionForTests(
            [](const QString &from, const QString &to, QString *error) {
                if (QFileInfo(to).fileName().endsWith(QLatin1String("_003.png"))) {
                    if (error)
                        *error = QStringLiteral("Permission denied");
                    return false;
                }
                return QFile::rename(from, to);
            });
    rename->findChild<QPushButton *>("renameButton")->click();
    QCOMPARE(entries(folder), QStringList({ "photo-1.png", "photo-2.png", "photo-3.png" }));
    auto *problem = rename->findChild<QLabel *>("problem");
    QVERIFY(problem->isVisibleTo(rename));
    QCOMPARE(problem->text(),
             QStringLiteral("Couldn't rename “photo-3.png” (Permission denied). Every photo keeps "
                            "its name."));
    // The photo stays shown under its name
    QVERIFY(waitForPhoto(window, paths.at(1)));
    QVERIFY(!window->findChild<BomToast *>()->isShowing());
    // Changing the rule clears what went wrong
    rename->findChild<BomEdit::TextField *>("words")->edit()->setText(QStringLiteral("Jeju"));
    QVERIFY(!problem->isVisibleTo(rename));
    closeWindow(window);
}

void RenameTests::windowListsTheFolderAsItIsNow()
{
    // Photos added to the folder after the photo was opened are in the folder's scope, also
    // where the photo was alone when it was opened
    const QStringList paths = makeFolder("added", 1);
    const QString folder = QFileInfo(paths.first()).absolutePath();
    MainWindow *window = showWindow();
    QVERIFY(window);
    window->openFile(paths.first());
    QVERIFY(waitForPhoto(window, paths.first()));
    QCOMPARE(window->getCurrentFileDetails().folderFileInfoList.size(), 1);
    QVERIFY(QFile::copy(paths.first(), QDir(folder).filePath("photo-2.png")));
    QVERIFY(QFile::copy(paths.first(), QDir(folder).filePath("photo-3.png")));
    window->rename();
    BomRenameWindow *rename = renameWindow(window);
    QVERIFY(rename);
    QVERIFY(rename->offersFolder());
    rename->setFolderScope(true);
    QTRY_VERIFY(!rename->preview().pending);
    QCOMPARE(rename->preview().rows.size(), 3);
    QCOMPARE(rename->preview().rows.last().oldName, QStringLiteral("photo-3.png"));
    // The window's list as the app has it now too
    QCOMPARE(window->getCurrentFileDetails().folderFileInfoList.size(), 3);

    // One more after a rename that didn't happen: in the list made again
    QVERIFY(QFile::copy(paths.first(), QDir(folder).filePath("photo-4.png")));
    QVERIFY(QFile::remove(QDir(folder).filePath("photo-3.png")));
    rename->findChild<QPushButton *>("renameButton")->click();
    QVERIFY(rename->isVisible());
    QTRY_VERIFY(!rename->preview().pending);
    QStringList listed;
    for (const BomRename::Row &row : rename->preview().rows)
        listed << row.oldName;
    QCOMPARE(listed, QStringList({ "photo-1.png", "photo-2.png", "photo-4.png" }));
    closeWindow(window);
}

void RenameTests::windowChecksPhotosKeepingTheirNames()
{
    // The folder: one photo already named by the rule, which keeps its name; it goes after the
    // list was made, so the list no longer is the folder: nothing is renamed
    const QStringList paths = makeFolder("keeping-window", 2);
    const QString folder = QFileInfo(paths.first()).absolutePath();
    setTaken("photo-1.png", QDateTime(QDate(2026, 11, 28), QTime(9, 0)));
    setTaken("2026-11-29 09.00.00.png", QDateTime(QDate(2026, 11, 29), QTime(9, 0)));
    const QString staying = QDir(folder).filePath("2026-11-29 09.00.00.png");
    QVERIFY(QFile::rename(paths.last(), staying));
    MainWindow *window = showWindow();
    QVERIFY(window);
    window->openFile(paths.first());
    QVERIFY(waitForPhoto(window, paths.first()));
    window->rename();
    BomRenameWindow *rename = renameWindow(window);
    QVERIFY(rename);
    rename->setFolderScope(true);
    rename->choosePreset(Preset::Date);
    QTRY_VERIFY(!rename->preview().pending);
    QCOMPARE(rename->preview().rows.size(), 2);
    QCOMPARE(rename->preview().changes, 1);
    QVERIFY(QFile::remove(staying));
    rename->findChild<QPushButton *>("renameButton")->click();
    QCOMPARE(entries(folder), QStringList({ "photo-1.png" }));
    QVERIFY(rename->isVisible());
    QVERIFY(rename->findChild<QLabel *>("problem")->text().contains("nothing was renamed"));
    QVERIFY(!window->findChild<BomToast *>()->isShowing());
    closeWindow(window);
}

void RenameTests::windowStaysOpenWhenThePhotoIsGone()
{
    // Another app takes the photo away while the window is open: the window says why nothing was
    // renamed, and stays to say it
    const QStringList paths = makeFolder("gone-shown", 2);
    const QString folder = QFileInfo(paths.first()).absolutePath();
    MainWindow *window = showWindow();
    QVERIFY(window);
    window->openFile(paths.first());
    QVERIFY(waitForPhoto(window, paths.first()));
    window->rename();
    BomRenameWindow *rename = renameWindow(window);
    QVERIFY(rename);
    QVERIFY(QFile::remove(paths.first()));
    rename->findChild<QPushButton *>("renameButton")->click();
    QCOMPARE(entries(folder), QStringList({ "photo-2.png" }));
    QCoreApplication::processEvents();
    QVERIFY(rename->isVisible());
    QVERIFY(rename->isPhotoGone());
    auto *problem = rename->findChild<QLabel *>("problem");
    QVERIFY(problem->isVisibleTo(rename));
    QVERIFY(problem->text().contains(QStringLiteral("nothing was renamed")));
    // This photo has nothing left to rename; the folder's others still can be
    QVERIFY(!rename->findChild<QPushButton *>("renameButton")->isEnabled());
    QVERIFY(rename->offersFolder());
    rename->setFolderScope(true);
    QTRY_VERIFY(!rename->preview().pending);
    QCOMPARE(rename->preview().rows.size(), 1);
    QCOMPARE(rename->preview().rows.first().oldName, QStringLiteral("photo-2.png"));
    closeWindow(window);
}

void RenameTests::windowReadsChangedThumbnailsAgain()
{
    // A photo replaced by another app shows its new picture once the list is made again
    const QStringList paths = makeFolder("replaced", 2);
    MainWindow *window = showWindow();
    QVERIFY(window);
    window->openFile(paths.first());
    QVERIFY(waitForPhoto(window, paths.first()));
    window->rename();
    BomRenameWindow *rename = renameWindow(window);
    rename->setFolderScope(true);
    rename->choosePreset(Preset::WordsNumber);
    QTRY_VERIFY(!rename->preview().pending);
    auto *list = rename->findChild<BomEdit::PreviewList *>("previewList");
    QTRY_VERIFY(!list->thumbnailFor(list->rows().at(1)).isNull());
    const QString oldKey = list->rows().at(1).thumbnailKey;
    const QRgb oldColour = list->thumbnailFor(list->rows().at(1)).pixel(4, 4);
    {
        QImage image(QSize(80, 60), QImage::Format_RGB32);
        image.fill(QColor("#102030"));
        QVERIFY(image.save(paths.at(1)));
    }
    // The rename finds it changed and makes the list again
    rename->findChild<QPushButton *>("renameButton")->click();
    QTRY_VERIFY(!rename->preview().pending);
    QVERIFY(list->rows().at(1).thumbnailKey != oldKey);
    QTRY_VERIFY(!list->thumbnailFor(list->rows().at(1)).isNull());
    const QRgb newColour = list->thumbnailFor(list->rows().at(1)).pixel(4, 4);
    QVERIFY(newColour != oldColour);
    QCOMPARE(QColor(newColour).name(), QStringLiteral("#102030"));
    closeWindow(window);
}

void RenameTests::windowShowsWhereStrandedPhotosAre()
{
    // A failure that can't put the photo showing back: the window lists where it is, and the
    // photo window follows it there
    const QStringList paths = makeFolder("stranded-window", 2);
    const QString folder = QFileInfo(paths.first()).absolutePath();
    MainWindow *window = showWindow();
    QVERIFY(window);
    window->openFile(paths.at(1));
    QVERIFY(waitForPhoto(window, paths.at(1)));
    window->rename();
    BomRenameWindow *rename = renameWindow(window);
    rename->setFolderScope(true);
    rename->choosePreset(Preset::WordsNumber);
    QTRY_VERIFY(!rename->preview().pending);
    // The second photo's temporary file can't be moved at all
    BomRename::setRenameFunctionForTests([](const QString &from, const QString &to,
                                            QString *error) {
        const QString name = QFileInfo(from).completeBaseName();
        if (name.startsWith(QLatin1String(".bom-rename-")) && name.endsWith(QLatin1String("-1"))) {
            if (error)
                *error = QStringLiteral("Operation not permitted");
            return false;
        }
        return QFile::rename(from, to);
    });
    rename->findChild<QPushButton *>("renameButton")->click();
    BomRename::setRenameFunctionForTests(nullptr);
    QVERIFY(rename->isVisible());
    const QString text = rename->findChild<QLabel *>("problem")->text();
    QVERIFY2(text.contains(QStringLiteral("couldn't get their names back")), qPrintable(text));
    // Where it is, in the list under the reason
    auto *recovery = rename->findChild<QPlainTextEdit *>("recovery");
    QVERIFY(recovery->isVisibleTo(rename));
    const QString list = recovery->toPlainText();
    QVERIFY2(list.startsWith(QStringLiteral("photo-2.png → .bom-rename-")), qPrintable(list));
    QVERIFY2(list.endsWith(QStringLiteral("(Operation not permitted)")), qPrintable(list));
    // The photo window shows it where it is
    QString hidden;
    const QStringList now = entries(folder);
    for (const QString &name : now) {
        if (name.startsWith(QLatin1String(".bom-rename-")))
            hidden = QDir(folder).filePath(name);
    }
    QVERIFY(!hidden.isEmpty());
    QVERIFY(waitForPhoto(window, hidden));
    QVERIFY(!window->findChild<BomToast *>()->isShowing());
    // Changing the rule takes the list away with the reason
    rename->findChild<BomEdit::TextField *>("words")->edit()->setText(QStringLiteral("Jeju"));
    QVERIFY(!recovery->isVisibleTo(rename));
    closeWindow(window);
}

void RenameTests::windowRecoveryListScrolls()
{
    // Forty photos a failed rename couldn't put back: the list shows a few lines and scrolls, the
    // window stays on the screen with its buttons, and the whole list can be selected and copied
    const QStringList paths = makeFolder("recovery-height", 40);
    MainWindow *window = showWindow();
    QVERIFY(window);
    window->openFile(paths.first());
    QVERIFY(waitForPhoto(window, paths.first()));
    window->rename();
    BomRenameWindow *rename = renameWindow(window);
    rename->setFolderScope(true);
    rename->choosePreset(Preset::WordsNumber);
    QTRY_VERIFY(!rename->preview().pending);
    BomRename::setRenameFunctionForTests(
            [](const QString &from, const QString &to, QString *error) {
                if (QFileInfo(from).fileName().startsWith(QLatin1String(".bom-rename-"))) {
                    if (error)
                        *error = QStringLiteral("Operation not permitted");
                    return false;
                }
                return QFile::rename(from, to);
            });
    rename->findChild<QPushButton *>("renameButton")->click();
    BomRename::setRenameFunctionForTests(nullptr);
    QCoreApplication::processEvents();
    auto *recovery = rename->findChild<QPlainTextEdit *>("recovery");
    QVERIFY(recovery->isVisibleTo(rename));
    QCOMPARE(recovery->toPlainText().count(QStringLiteral(" → ")), 40);
    QCOMPARE(recovery->blockCount(), 40);
    // At most eight lines high, at least three; the rest scrolls
    const int line = recovery->fontMetrics().lineSpacing();
    QVERIFY(recovery->height() <= 8 * line + 2 * int(recovery->document()->documentMargin()) + 2);
    QVERIFY(recovery->height() >= 3 * line);
    QVERIFY(recovery->verticalScrollBar()->maximum() > 0);
    // The window on the screen, its buttons in it
    QVERIFY2(rename->height() <= rename->screen()->availableGeometry().height(),
             qPrintable(QStringLiteral("%1 px on a screen of %2")
                                .arg(rename->height())
                                .arg(rename->screen()->availableGeometry().height())));
    for (const char *name : { "renameButton", "cancelButton", "copyList" }) {
        QWidget *button = rename->findChild<QPushButton *>(name);
        QVERIFY(button->isVisibleTo(rename));
        QVERIFY(rename->rect().contains(QRect(button->mapTo(rename, QPoint()), button->size())));
    }
    // Selectable, and copied whole
    QVERIFY(recovery->textInteractionFlags() & Qt::TextSelectableByMouse);
    QVERIFY(recovery->textInteractionFlags() & Qt::TextSelectableByKeyboard);
    QGuiApplication::clipboard()->clear();
    rename->findChild<QPushButton *>("copyList")->click();
    QCOMPARE(QGuiApplication::clipboard()->text(), recovery->toPlainText());
    QCOMPARE(QGuiApplication::clipboard()->text().split(QLatin1Char('\n')).size(), 40);
    closeWindow(window);
}

void RenameTests::windowFollowsTheRecoveredPhoto()
{
    // Another app takes both the new name and the photo's own while it moves: the photo is left
    // as "photo-1 2.png", the photo window shows it there, and "This Photo" is that file, not the
    // other app's at the old name
    const QStringList paths = makeFolder("retry-recovered", 1);
    const QString original = paths.first();
    const QDir folder(QFileInfo(original).absolutePath());
    const QString recovered = folder.filePath("photo-1 2.png");
    MainWindow *window = showWindow();
    QVERIFY(window);
    window->openFile(original);
    QVERIFY(waitForPhoto(window, original));
    window->rename();
    BomRenameWindow *rename = renameWindow(window);
    QVERIFY(rename);
    QCOMPARE(rename->preview().rows.size(), 1);
    const QString target = folder.filePath(rename->preview().rows.first().newName);
    BomRename::setRenameFunctionForTests(
            [&](const QString &from, const QString &to, QString *error) {
                if (to == target && !QFileInfo::exists(to)) {
                    for (const QString &path : { target, original }) {
                        QFile other(path);
                        if (!other.open(QIODevice::WriteOnly))
                            return false;
                        other.write("another app's");
                    }
                }
                return forward(from, to, error);
            });
    rename->findChild<QPushButton *>("renameButton")->click();
    BomRename::setRenameFunctionForTests(nullptr);
    QVERIFY(waitForPhoto(window, recovered));
    QVERIFY(rename->isVisible());
    QVERIFY(!rename->isPhotoGone());
    QCOMPARE(rename->preview().rows.size(), 1);
    QCOMPARE(rename->preview().rows.first().path, recovered);
    QCOMPARE(rename->preview().rows.first().oldName, QStringLiteral("photo-1 2.png"));
    // The other app's files are as it wrote them
    for (const QString &path : { target, original }) {
        QFile other(path);
        QVERIFY(other.open(QIODevice::ReadOnly));
        QCOMPARE(other.readAll(), QByteArray("another app's"));
    }
    closeWindow(window);
}

void RenameTests::windowNeverOpensAPlaceItCantVouchFor_data()
{
    // When another app moves the photo showing on from the new name it reached and puts its own
    // file there: before putting back starts, while it is being moved back (which then fails),
    // or right after its rename (where renames look after, without exclusive ones)
    QTest::addColumn<int>("when");
    QTest::newRow("before putting back") << 0;
    QTest::newRow("while moving it back") << 1;
    QTest::newRow("right after its rename") << 2;
}

void RenameTests::windowNeverOpensAPlaceItCantVouchFor()
{
    // The photo showing reached its new name, then another app moved it on and put its own file
    // there, and the rename failed: the list says its place is unknown, the photo window doesn't
    // open the other app's file, and "This Photo" isn't that file either
    QFETCH(int, when);
#ifndef Q_OS_UNIX
    if (when == 2)
        QSKIP("Windows renames with MoveFileEx alone: no look after a rename to step into");
#endif
    const QStringList paths = makeFolder("vouch-window", 2);
    const QDir folder(QFileInfo(paths.first()).absolutePath());
    MainWindow *window = showWindow();
    QVERIFY(window);
    window->openFile(paths.first());
    QVERIFY(waitForPhoto(window, paths.first()));
    window->rename();
    BomRenameWindow *rename = renameWindow(window);
    rename->setFolderScope(true);
    rename->choosePreset(Preset::WordsNumber);
    QTRY_VERIFY(!rename->preview().pending);
    const QString x = folder.filePath(rename->preview().rows.first().newName);
    const QString y = folder.filePath(rename->preview().rows.last().newName);
    const QString movedOn = folder.filePath("moved-on.png");
    bool replaced = false;
    if (when == 2) {
        BomRename::setRenameMethodForTests(BomRename::RenameMethod::Look);
        BomRename::setRenameStepForTests([&](BomRename::RenameStep step) {
            if (step == BomRename::RenameStep::Renamed && !replaced && QFileInfo::exists(x))
                replaced = moveOnAndReplace(x, movedOn);
        });
    } else {
        BomRename::setRenameFunctionForTests(
                [&](const QString &from, const QString &to, QString *error) {
                    if (to == y) {
                        if (when == 0)
                            replaced = moveOnAndReplace(x, movedOn);
                        if (error)
                            *error = QStringLiteral("File exists");
                        return false;
                    }
                    if (when == 1 && from == x) {
                        replaced = moveOnAndReplace(x, movedOn);
                        if (error)
                            *error = QStringLiteral("Input/output error");
                        return false;
                    }
                    return forward(from, to, error);
                });
    }
    rename->findChild<QPushButton *>("renameButton")->click();
    BomRename::setRenameFunctionForTests(nullptr);
    BomRename::setRenameStepForTests(nullptr);
    BomRename::setRenameMethodForTests(BomRename::RenameMethod::Native);
    QVERIFY(replaced);
    QVERIFY(rename->isVisible());
    const QString problem = rename->findChild<QLabel *>("problem")->text();
    QVERIFY2(problem.contains(QStringLiteral("couldn't get their names back")),
             qPrintable(problem));
    const QString list = rename->findChild<QPlainTextEdit *>("recovery")->toPlainText();
    QCOMPARE(list,
             QStringLiteral("photo-1.png → Location unknown (It changed while it was being "
                            "renamed)"));
    // Given a moment to open something, the photo window still shows the photo where it was
    QTest::qWait(200);
    QCOMPARE(shownPath(window), QFileInfo(paths.first()).absoluteFilePath());
    QVERIFY(rename->isPhotoGone());
    rename->setFolderScope(false);
    QCOMPARE(rename->preview().rows.size(), 0);
    QVERIFY(!rename->findChild<QPushButton *>("renameButton")->isEnabled());
    // The other app's file as it wrote it, the photo where it put it, the other photo back
    QCOMPARE(contentOf(x), QByteArray("another app's"));
    QVERIFY(QFileInfo::exists(movedOn));
    QVERIFY(QFileInfo::exists(paths.at(1)));
    closeWindow(window);
}

void RenameTests::windowUndoesOnARenumberingVolume()
{
    // Renamed through the window on a volume that gives renamed files other numbers, then undone
    // from its note at once: the names come back, as the Undo checks the files as the renaming
    // left them, and the way it told them apart
    const QStringList paths = makeFolder("renumbering-window", 2);
    QVERIFY(setExactTimes(paths));
    const QString folder = QFileInfo(paths.first()).absolutePath();
    const QString renamed = QDir(folder).filePath("renamed.png");
    MainWindow *window = showWindow();
    QVERIFY(window);
    window->openFile(paths.first());
    QVERIFY(waitForPhoto(window, paths.first()));
    window->rename();
    BomRenameWindow *rename = renameWindow(window);
    QVERIFY(rename);
    rename->choosePreset(Preset::WordsNumber);
    rename->findChild<BomEdit::TextField *>("words")->edit()->setText(QStringLiteral("renamed"));
    QTRY_VERIFY(!rename->preview().pending);
    BomRename::setRenameFunctionForTests(&RenameTests::renumberingMove);
    rename->findChild<QPushButton *>("renameButton")->click();
    QVERIFY(waitForPhoto(window, renamed));
    auto *toast = window->findChild<BomToast *>();
    QTRY_VERIFY(toast->isShowing());
    toast->actionButton()->click();
    QVERIFY(waitForPhoto(window, paths.first()));
    BomRename::setRenameFunctionForTests(nullptr);
    QVERIFY(!window->findChild<QMessageBox *>("undoRenameError"));
    QCOMPARE(entries(folder), QStringList({ "photo-1.png", "photo-2.png" }));
    closeWindow(window);
}

void RenameTests::windowLeavesSymbolicLinksInTheFolder()
{
#ifndef Q_OS_UNIX
    QSKIP("Symbolic links made by the test are Unix ones (QFile::link makes a shortcut on "
          "Windows)");
#else
    // a.png → b.png beside b.png and c.png: the folder's photos are the files; the link isn't
    // renamed with them (nor left under a hidden name), and its name stays taken
    const QStringList paths = makeFolder("links-folder", 3);
    const QDir folder(QFileInfo(paths.first()).absolutePath());
    // photo-1.png → photo-2.png, listed first
    QVERIFY(QFile::remove(paths.at(0)));
    QVERIFY(QFile::link(QStringLiteral("photo-2.png"), paths.at(0)));
    const QByteArray second = contentOf(paths.at(1));
    const QByteArray third = contentOf(paths.at(2));
    MainWindow *window = showWindow();
    QVERIFY(window);
    window->openFile(paths.at(1));
    QVERIFY(waitForPhoto(window, paths.at(1)));
    window->rename();
    BomRenameWindow *rename = renameWindow(window);
    QVERIFY(rename);
    // The link's name is taken: this photo can't have it
    rename->choosePreset(Preset::WordsNumber);
    rename->findChild<BomEdit::TextField *>("words")->edit()->setText(QStringLiteral("photo-1"));
    QTRY_VERIFY(!rename->preview().pending);
    QCOMPARE(rename->preview().rows.first().newName, QStringLiteral("photo-1.png"));
    QCOMPARE(rename->preview().clashes, 1);
    // The folder: the two files, not the link
    QVERIFY(rename->offersFolder());
    rename->setFolderScope(true);
    rename->findChild<BomEdit::TextField *>("words")->edit()->setText(QStringLiteral("x"));
    QTRY_VERIFY(!rename->preview().pending);
    QStringList listed;
    for (const BomRename::Row &row : rename->preview().rows)
        listed << row.oldName;
    QCOMPARE(listed, QStringList({ "photo-2.png", "photo-3.png" }));
    rename->findChild<QPushButton *>("renameButton")->click();
    QVERIFY(waitForPhoto(window, folder.filePath("x_001.png")));
    QCOMPARE(entries(folder.absolutePath()),
             QStringList({ "photo-1.png", "x_001.png", "x_002.png" }));
    QVERIFY(QFileInfo(paths.at(0)).isSymLink());
    QCOMPARE(QFile::symLinkTarget(paths.at(0)), folder.filePath("photo-2.png"));
    QCOMPARE(contentOf(folder.filePath("x_001.png")), second);
    QCOMPARE(contentOf(folder.filePath("x_002.png")), third);
    QVERIFY(temporaries(folder.absolutePath()).isEmpty());
    closeWindow(window);
#endif
}

void RenameTests::windowRenamesALinkAsThisPhoto()
{
#ifndef Q_OS_UNIX
    QSKIP("Symbolic links made by the test are Unix ones (QFile::link makes a shortcut on "
          "Windows)");
#else
    // This photo opened through a symbolic link: the link is what is renamed (and put back by
    // Undo), told by its own entry; what it points to stays as it is
    const QStringList paths = makeFolder("link-subject", 2);
    const QDir folder(QFileInfo(paths.first()).absolutePath());
    const QString link = folder.filePath("link.png");
    QVERIFY(QFile::link(QStringLiteral("photo-1.png"), link));
    const QByteArray first = contentOf(paths.at(0));
    MainWindow *window = showWindow();
    QVERIFY(window);
    window->openFile(link);
    QVERIFY(waitForPhoto(window, link));
    window->rename();
    BomRenameWindow *rename = renameWindow(window);
    QVERIFY(rename);
    QCOMPARE(rename->preview().rows.size(), 1);
    QCOMPARE(rename->preview().rows.first().oldName, QStringLiteral("link.png"));
    rename->choosePreset(Preset::WordsNumber);
    rename->findChild<BomEdit::TextField *>("words")->edit()->setText(QStringLiteral("renamed"));
    QTRY_VERIFY(!rename->preview().pending);
    rename->findChild<QPushButton *>("renameButton")->click();
    const QString renamed = folder.filePath("renamed.png");
    QVERIFY(waitForPhoto(window, renamed));
    QVERIFY(QFileInfo(renamed).isSymLink());
    QCOMPARE(QFile::symLinkTarget(renamed), paths.at(0));
    QVERIFY(!QFileInfo(paths.at(0)).isSymLink());
    QCOMPARE(contentOf(paths.at(0)), first);
    QCOMPARE(entries(folder.absolutePath()),
             QStringList({ "photo-1.png", "photo-2.png", "renamed.png" }));
    // Undo: the link under its own name again
    auto *toast = window->findChild<BomToast *>();
    QTRY_VERIFY(toast->isShowing());
    toast->actionButton()->click();
    QVERIFY(waitForPhoto(window, link));
    QVERIFY(QFileInfo(link).isSymLink());
    QCOMPARE(QFile::symLinkTarget(link), paths.at(0));
    QCOMPARE(entries(folder.absolutePath()),
             QStringList({ "link.png", "photo-1.png", "photo-2.png" }));
    closeWindow(window);
#endif
}

void RenameTests::windowRefusesAReplacedPhoto()
{
    // Another app puts another file at the photo's name (a new file, as a save that replaces
    // does): the rename is refused, and "This Photo" doesn't become the other file
    const QStringList paths = makeFolder("replaced-subject", 2);
    const QString folder = QFileInfo(paths.first()).absolutePath();
    MainWindow *window = showWindow();
    QVERIFY(window);
    window->openFile(paths.first());
    QVERIFY(waitForPhoto(window, paths.first()));
    window->rename();
    BomRenameWindow *rename = renameWindow(window);
    QVERIFY(rename);
    QCOMPARE(rename->preview().changes, 1);
    // Same size, same modification time, another file
    const QFileInfo before(paths.first());
    const QString replacement = QDir(folder).filePath("replacement.tmp");
    QVERIFY(QFile::copy(paths.first(), replacement));
    {
        QFile file(replacement);
        QVERIFY(file.open(QIODevice::ReadWrite));
        QVERIFY(file.setFileTime(before.lastModified(), QFileDevice::FileModificationTime));
    }
    QVERIFY(QFile::remove(paths.first()));
    QVERIFY(QFile::rename(replacement, paths.first()));
    QCOMPARE(QFileInfo(paths.first()).size(), before.size());
    rename->findChild<QPushButton *>("renameButton")->click();
    QCOMPARE(entries(folder), QStringList({ "photo-1.png", "photo-2.png" }));
    QVERIFY(rename->isVisible());
    QVERIFY(rename->findChild<QLabel *>("problem")->text().contains("nothing was renamed"));
    QVERIFY(rename->isPhotoGone());
    QCOMPARE(rename->preview().rows.size(), 0);
    QVERIFY(!rename->findChild<QPushButton *>("renameButton")->isEnabled());
    closeWindow(window);
}

void RenameTests::windowReadsThumbnails()
{
    const QStringList paths = makeFolder("thumbs", 8);
    MainWindow *window = showWindow();
    QVERIFY(window);
    window->openFile(paths.at(0));
    QVERIFY(waitForPhoto(window, paths.at(0)));
    window->rename();
    BomRenameWindow *rename = renameWindow(window);
    rename->setFolderScope(true);
    QTRY_VERIFY(!rename->preview().pending);
    auto *list = rename->findChild<BomEdit::PreviewList *>("previewList");
    QVERIFY(list->hasThumbnails());
    QCOMPARE(list->rowHeight(), 40);
    checkListLines(rename);
    // The lines showing ask for their thumbnails, which come back off the GUI thread
    QTRY_VERIFY(!list->thumbnailFor(list->rows().at(0)).isNull());
    QTRY_COMPARE(list->thumbnailsPending(), 0);
    const QImage thumb = list->thumbnailFor(list->rows().at(0));
    QCOMPARE(thumb.width(), thumb.height());
    QVERIFY(thumb.width() >= 28);
    // Lines further down aren't read until they show
    QVERIFY(!list->isThumbnailRequested(list->rows().at(7)));
    closeWindow(window);
}

void RenameTests::windowGeometry_data()
{
    QTest::addColumn<QString>("language");
    QTest::addColumn<int>("appearance");
    QTest::addColumn<bool>("wideType");
    for (const QString &language : { QStringLiteral("en"), QStringLiteral("ko") }) {
        for (const int appearance : { 1, 2 })
            QTest::addRow("%s-%s", qPrintable(language), appearance == 1 ? "light" : "dark")
                    << language << appearance << false;
    }
    // Wider type than macOS's, as Linux's DejaVu Sans: the words and their fix needn't fit on
    // one line
    QTest::addRow("en-light-wide-type") << QStringLiteral("en") << 1 << true;
}

void RenameTests::windowGeometry()
{
    QFETCH(QString, language);
    QFETCH(int, appearance);
    QFETCH(bool, wideType);
    const QFont appFont = QApplication::font();
    const auto restoreFont = qScopeGuard([&]() { QApplication::setFont(appFont); });
    if (wideType) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        const QStringList families = QFontDatabase::families();
#else
        const QStringList families = QFontDatabase().families();
#endif
        QString wide;
        for (const QString &family : { QStringLiteral("DejaVu Sans"), QStringLiteral("Verdana") }) {
            if (wide.isEmpty() && families.contains(family))
                wide = family;
        }
        if (wide.isEmpty())
            QSKIP("Neither DejaVu Sans nor Verdana here");
        QFont font = appFont;
        font.setFamily(wide);
        QApplication::setFont(font);
    }
    QTranslator translator;
    if (language == QLatin1String("ko")) {
        if (!loadKorean(translator))
            QSKIP("No Korean catalog in this build");
        QCoreApplication::installTranslator(&translator);
    }
    setOption("appearance", appearance);
    const QStringList paths = makeFolder("geometry", 9, "IMG_42");
    for (int i = 0; i < paths.size(); ++i)
        setTaken(QFileInfo(paths.at(i)).fileName(), QDateTime(QDate(2026, 11, 28), QTime(9, i, 0)));
    MainWindow *window = showWindow();
    QVERIFY(window);
    window->openFile(paths.at(3));
    QVERIFY(waitForPhoto(window, paths.at(3)));
    window->rename();
    BomRenameWindow *rename = renameWindow(window);
    QVERIFY(rename);

    const auto check = [&]() {
        QCoreApplication::processEvents();
        QCOMPARE(rename->width(), 520);
        // Every control shown lies inside the window, and labels have room for their words
        const auto widgets = rename->findChildren<QWidget *>();
        for (QWidget *widget : widgets) {
            if (!widget->isVisibleTo(rename) || widget->parentWidget() == nullptr)
                continue;
            const QRect area(widget->mapTo(rename, QPoint(0, 0)), widget->size());
            QVERIFY2(rename->rect().contains(area),
                     qPrintable(widget->objectName() + " " + widget->metaObject()->className()));
            if (auto *label = qobject_cast<QLabel *>(widget)) {
                if (!label->wordWrap() && !label->text().isEmpty())
                    QVERIFY2(label->width() >= label->sizeHint().width(),
                             qPrintable(label->text()));
                // Wrapping ones, the height their lines need
                if (label->wordWrap() && !label->text().isEmpty())
                    QVERIFY2(label->height() >= label->heightForWidth(label->width()),
                             qPrintable(label->text()));
            }
            if (auto *button = qobject_cast<QPushButton *>(widget))
                QVERIFY2(button->width() >= button->sizeHint().width(), qPrintable(button->text()));
        }
        auto *scope = rename->findChild<BomEdit::Segmented *>("scope");
        QVERIFY(scope->width() >= scope->sizeHint().width());
        // Thumbnail lines: 40 high, the 28 thumbnail centred in each, the names after it
        auto *list = rename->findChild<BomEdit::PreviewList *>("previewList");
        QCOMPARE(list->rowHeight(), 40);
        const QRect row(0, 0, list->viewport()->width(), list->rowHeight());
        for (const auto state :
             { BomEdit::PreviewList::State::Changes, BomEdit::PreviewList::State::Clashes }) {
            const BomEdit::PreviewList::RowLayout layout = list->rowLayout(row, state);
            QCOMPARE(layout.thumbnail.size(), QSizeF(28, 28));
            QCOMPARE(layout.thumbnail.top(), 6.0);
            QVERIFY(layout.oldText.left() >= layout.thumbnail.right() + 8);
            QVERIFY(layout.arrow.left() >= layout.oldText.right());
            QVERIFY(layout.newText.left() >= layout.arrow.right());
            QVERIFY(layout.newText.width() >= 120);
            QVERIFY(QRectF(row).contains(layout.newText));
            if (state == BomEdit::PreviewList::State::Clashes) {
                QVERIFY(QRectF(row).contains(layout.tag));
                QVERIFY(layout.tag.left() >= layout.newText.right());
                QVERIFY(layout.tag.width() >= QFontMetricsF(BomTheme::font(list, 11, 600))
                                                      .horizontalAdvance(list->clashTag()));
            }
        }
    };
    check();
    QCOMPARE(rename->findChild<BomEdit::PreviewList *>("previewList")->height(), 40);
    checkListLines(rename);
    rename->setFolderScope(true);
    QTRY_VERIFY(!rename->preview().pending);
    check();
    checkListLines(rename);
    rename->choosePreset(Preset::WordsNumber);
    check();
    checkListLines(rename);
    rename->choosePreset(Preset::Date);
    QMetaObject::invokeMethod(rename->findChild<QComboBox *>("dateStyle"), "activated",
                              Q_ARG(int, 0));
    QCOMPARE(rename->preview().clashes, 9);
    check();
    checkListLines(rename);
    // The fix after the words, clear of them, level with their first line (the same centre)
    auto *problem = rename->findChild<QLabel *>("problem");
    auto *fix = rename->findChild<QPushButton *>("addNumber");
    QVERIFY(fix->isVisibleTo(rename));
    QVERIFY(fix->geometry().left() > problem->geometry().right());
    {
        const QRect area = problem->contentsRect();
        const QFontMetrics metrics(problem->font());
        const int block = problem->wordWrap()
                ? metrics.boundingRect(area, int(Qt::TextWordWrap | problem->alignment()),
                                       problem->text())
                          .height()
                : metrics.height();
        const int top = (problem->alignment() & Qt::AlignTop)
                ? area.top()
                : area.top() + (area.height() - block) / 2;
        const qreal firstLine = problem->y() + top + metrics.height() / 2.0;
        const qreal fixCentre = fix->y() + fix->height() / 2.0;
        QVERIFY2(qAbs(firstLine - fixCentre) <= 1.0,
                 qPrintable(QStringLiteral("first line at %1, fix at %2 (%3)")
                                    .arg(firstLine)
                                    .arg(fixCentre)
                                    .arg(problem->wordWrap() ? "wrapped" : "one line")));
    }
    if (language == QLatin1String("ko")) {
        QCOMPARE(rename->windowTitle(), QString::fromUtf8("이름 바꾸기"));
        QCOMPARE(rename->findChild<QLabel *>("problem")->text(),
                 QString::fromUtf8("이름이 겹치는 사진이 9장 있어요."));
    }
    closeWindow(window);
    setOption("appearance", QVariant());
    if (language == QLatin1String("ko"))
        QCoreApplication::removeTranslator(&translator);
}

void RenameTests::koreanWords()
{
    QTranslator translator;
    if (!loadKorean(translator))
        QSKIP("No Korean catalog in this build");
    QCoreApplication::installTranslator(&translator);
    const QString renamed = MainWindow::renamedText(1);
    const QString renamedMany = MainWindow::renamedText(10);
    const QString undo = MainWindow::undoText();
    const QString rename = QCoreApplication::translate("BomRenameWindow", "Rename");
    const QString renameMany =
            QCoreApplication::translate("BomRenameWindow", "Rename %n", nullptr, 10);
    const QString scope =
            QCoreApplication::translate("BomRenameWindow", "All %n in Folder", nullptr, 10);
    const QString willChange =
            QCoreApplication::translate("BomRenameWindow", "%n will change", nullptr, 10);
    const QString sameName = QCoreApplication::translate("BomRenameWindow", "Same name");
    const QString addNumber = QCoreApplication::translate("BomRenameWindow", "Add a Number");
    const QString cancel = QCoreApplication::translate("BomRenameWindow", "Cancel");
    const QString copyList = QCoreApplication::translate("BomRenameWindow", "Copy List");
    const QString unknown = BomRenameWindow::locationUnknownText();
    const QString changed = BomRename::changedWhileRenamingText();
    QCoreApplication::removeTranslator(&translator);
    QCOMPARE(copyList, QString::fromUtf8("목록 복사"));
    QCOMPARE(unknown, QString::fromUtf8("위치를 확인할 수 없음"));
    QCOMPARE(changed, QString::fromUtf8("이름을 바꾸는 사이에 바뀌었어요"));
    // Appendix A
    QCOMPARE(renamed, QString::fromUtf8("이름을 바꿨어요"));
    QCOMPARE(renamedMany, QString::fromUtf8("사진 10장의 이름을 바꿨어요"));
    QCOMPARE(undo, QString::fromUtf8("실행 취소"));
    QCOMPARE(rename, QString::fromUtf8("이름 바꾸기"));
    QCOMPARE(renameMany, QString::fromUtf8("10장 이름 바꾸기"));
    QCOMPARE(scope, QString::fromUtf8("폴더의 사진 10장"));
    QCOMPARE(willChange, QString::fromUtf8("10장이 바뀌어요"));
    QCOMPARE(sameName, QString::fromUtf8("같은 이름"));
    QCOMPARE(addNumber, QString::fromUtf8("번호 붙이기"));
    QCOMPARE(cancel, QString::fromUtf8("취소"));
}

void RenameTests::renderPreviews()
{
    // Off by default: BOM_RENAME_RENDER_DIR=<folder> writes the window for one photo, the folder,
    // a clash and words, in English and Korean, light and dark, at 2x. Run with QT_FONT_DPI=72, as
    // the design's points are pixels on macOS. The photos are drawn here, never real ones.
    const QString outputDir = qEnvironmentVariable("BOM_RENAME_RENDER_DIR");
    if (outputDir.isEmpty())
        QSKIP("Set BOM_RENAME_RENDER_DIR to write preview images");
    QVERIFY(QDir().mkpath(outputDir));
    // BOM_RENAME_RENDER_FONT=<family>: in another type, as another system's (Linux's DejaVu Sans)
    const QFont appFont = QApplication::font();
    const auto restoreFont = qScopeGuard([&]() { QApplication::setFont(appFont); });
    const QString family = qEnvironmentVariable("BOM_RENAME_RENDER_FONT");
    if (!family.isEmpty()) {
        QFont font = appFont;
        font.setFamily(family);
        QApplication::setFont(font);
    }

    const QString folder = dataDir.filePath(QStringLiteral("제주 여행"));
    QVERIFY(QDir().mkpath(folder));
    // Made-up scenes: sky, sea, hills and a sun in colours of their own
    const QList<QPair<QString, QString>> scenes = {
        { "IMG_4201.jpg", "2026-11-28 09:12:04" },
        { "IMG_4202.jpg", "2026-11-28 09:14:31" },
        { "IMG_4203.jpg", "2026-11-28 15:42:10" },
        { "IMG_4204.jpg", "2026-11-29 10:03:55" },
        { "IMG_4205.jpg", "2026-11-29 10:05:12" },
        { "IMG_4206.jpg", "2026-11-29 18:21:40" },
        { "IMG_4207.jpg", "2026-11-30 08:47:02" },
        { "IMG_4208.jpg", "2026-11-30 12:30:18" },
        { "IMG_4209.jpg", QString() },
        { QString::fromUtf8("스크린샷 2026-11-30 오후 3.05.12.png"), QString() },
    };
    QStringList paths;
    for (int i = 0; i < scenes.size(); ++i) {
        QImage image(1200, 800, QImage::Format_RGB32);
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        QLinearGradient sky(0, 0, 0, 800);
        sky.setColorAt(0, QColor::fromHsv((200 + i * 23) % 360, 90, 230));
        sky.setColorAt(0.6, QColor::fromHsv((20 + i * 31) % 360, 60, 245));
        painter.fillRect(image.rect(), sky);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor::fromHsv((40 + i * 17) % 360, 90, 250));
        painter.drawEllipse(QPointF(300 + i * 70, 260), 90, 90);
        painter.setBrush(QColor::fromHsv((110 + i * 19) % 360, 110, 140));
        painter.drawEllipse(QRectF(-300 + i * 40, 520, 1400, 700));
        painter.end();
        const QString path = QDir(folder).filePath(scenes.at(i).first);
        QVERIFY(image.save(path));
        paths << path;
        if (!scenes.at(i).second.isEmpty())
            setTaken(scenes.at(i).first,
                     QDateTime::fromString(scenes.at(i).second, "yyyy-MM-dd HH:mm:ss"));
    }
    std::sort(paths.begin(), paths.end());

    const auto save = [&](QWidget *widget, const QString &name) {
        QCoreApplication::processEvents();
        QImage image(widget->size() * 2, QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(2);
        image.fill(Qt::transparent);
        widget->render(&image);
        QVERIFY(image.save(QDir(outputDir).filePath(name + QStringLiteral(".png"))));
    };

    for (const QString &language : { QStringLiteral("ko"), QStringLiteral("en") }) {
        QTranslator translator;
        if (language == QLatin1String("ko")) {
            if (!loadKorean(translator))
                continue;
            QCoreApplication::installTranslator(&translator);
        }
        for (const int appearance : { 1, 2 }) {
            setOption("appearance", appearance);
            const QString stem = QStringLiteral("rename-%1-%2-")
                                         .arg(language, appearance == 1 ? "light" : "dark");
            const auto open = [&]() {
                auto *made = new BomRenameWindow(nullptr, QDir(folder).filePath("IMG_4203.jpg"),
                                                 [paths]() { return paths; }, {});
                made->show();
                return made;
            };
            const auto waitAndSave = [&](BomRenameWindow *made, const QString &state) {
                QTRY_VERIFY(!made->preview().pending);
                auto *list = made->findChild<BomEdit::PreviewList *>("previewList");
                QCoreApplication::processEvents();
                QTRY_VERIFY(list->thumbnailsPending() == 0);
                save(made, stem + state);
            };
            BomRenameWindow *made = open();
            waitAndSave(made, "photo");
            made->setFolderScope(true);
            waitAndSave(made, "folder");
            made->choosePreset(Preset::Date);
            QMetaObject::invokeMethod(made->findChild<QComboBox *>("dateStyle"), "activated",
                                      Q_ARG(int, 0));
            made->findChild<QComboBox *>("dateStyle")->setCurrentIndex(0);
            waitAndSave(made, "collision");
            if (appearance == 1) {
                made->choosePreset(Preset::WordsNumber);
                waitAndSave(made, "text");
            }
            made->close();
            QCoreApplication::processEvents();

            // A rename that couldn't put the folder's photos back: the list of where they are, on
            // copies of their own
            const QString copies = dataDir.filePath(
                    QStringLiteral("recovery-%1-%2").arg(language).arg(appearance));
            QVERIFY(QDir().mkpath(copies));
            QStringList copied;
            const QStringList &originals = paths;
            for (const QString &path : originals) {
                const QString copy = QDir(copies).filePath(QFileInfo(path).fileName());
                QVERIFY(QFile::copy(path, copy));
                copied << copy;
            }
            auto *failing = new BomRenameWindow(
                    nullptr, QDir(copies).filePath("IMG_4203.jpg"), [copied]() { return copied; },
                    [](const QList<BomRename::Change> &changes,
                       const QList<BomRename::Change> &unchanged) {
                        return BomRename::apply(changes, unchanged);
                    });
            failing->show();
            failing->setFolderScope(true);
            failing->choosePreset(Preset::WordsNumber);
            QTRY_VERIFY(!failing->preview().pending);
            BomRename::setRenameFunctionForTests(
                    [](const QString &from, const QString &to, QString *error) {
                        if (QFileInfo(from).fileName().startsWith(QLatin1String(".bom-rename-"))) {
                            if (error)
                                *error = QStringLiteral("Operation not permitted");
                            return false;
                        }
                        return forward(from, to, error);
                    });
            failing->findChild<QPushButton *>("renameButton")->click();
            BomRename::setRenameFunctionForTests(nullptr);
            waitAndSave(failing, "recovery");
            failing->close();
            QCoreApplication::processEvents();
        }
        if (language == QLatin1String("ko"))
            QCoreApplication::removeTranslator(&translator);
    }
    setOption("appearance", QVariant());
}

int main(int argc, char *argv[])
{
    // Settings go to a temporary INI file, never to the app's real settings
    QTemporaryDir settingsDir;
    if (!settingsDir.isValid())
        return 1;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
    QVApplication app(argc, argv);
    RenameTests renameTests;
    return QTest::qExec(&renameTests, argc, argv);
}

#include "tst_renametests.moc"
