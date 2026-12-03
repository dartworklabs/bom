#include <QtTest>

#include "bompillbutton.h"
#include "bomtheme.h"
#include "qvaboutdialog.h"
#include "qvapplication.h"
#include "updatechecker.h"

#include <QDesktopServices>
#include <QDirIterator>
#include <QFontMetricsF>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QSettings>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTranslator>

#include <memory>

namespace {

#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
// An UpdateChecker that takes a finished reply from the test, as UpdateCheckerTests does
class TestUpdateChecker : public UpdateChecker
{
public:
    using UpdateChecker::readReply;
};

// A finished reply that serves a fixed body
class FakeReply : public QNetworkReply
{
public:
    explicit FakeReply(const QByteArray &body) : data(body)
    {
        open(QIODevice::ReadOnly);
        setFinished(true);
    }

    void abort() override { }

protected:
    qint64 readData(char *buffer, qint64 maxSize) override
    {
        const qint64 count = qMin<qint64>(maxSize, data.size() - position);
        memcpy(buffer, data.constData() + position, count);
        position += count;
        return count;
    }

private:
    QByteArray data;
    qint64 position = 0;
};

// What the update check finds when GitHub answers with this body
QVersionNumber checkedVersion(const QByteArray &body)
{
    TestUpdateChecker checker;
    FakeReply reply(body);
    checker.readReply(&reply);
    return checker.getLatestVersion();
}
#endif // QV_DISABLE_ONLINE_VERSION_CHECK

// Stands in for a language whose words run long: every About string three times over, without
// sentence ends
class LongTranslator : public QTranslator
{
public:
    QString translate(const char *context, const char *sourceText, const char *disambiguation,
                      int n) const override
    {
        Q_UNUSED(disambiguation)
        Q_UNUSED(n)
        if (qstrcmp(context, "QVAboutDialog") != 0)
            return {};
        QString text = QString::fromUtf8(sourceText);
        text.remove(QLatin1Char('.'));
        return text + QLatin1Char(' ') + text + QLatin1Char(' ') + text;
    }

    bool isEmpty() const override { return false; }
};

// Stands in for Korean: the version and the last credit in Hangul, which takes a fallback font
// whose ascent differs from the system font's
class HangulTranslator : public QTranslator
{
public:
    QString translate(const char *context, const char *sourceText, const char *disambiguation,
                      int n) const override
    {
        Q_UNUSED(disambiguation)
        Q_UNUSED(n)
        if (qstrcmp(context, "QVAboutDialog") != 0)
            return {};
        const QString source = QString::fromUtf8(sourceText);
        if (source == QLatin1String("Version %1"))
            return QStringLiteral("버전 %1");
        if (source.startsWith(QLatin1String("GPL-3.0")))
            return QStringLiteral("GPL-3.0 · © 2018–2025 jurplel과 qView "
                                  "기여자들");
        return {};
    }

    bool isEmpty() const override { return false; }
};

// Counts the paint events a widget gets
class PaintCounter : public QObject
{
public:
    int paints = 0;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        Q_UNUSED(watched)
        if (event->type() == QEvent::Paint)
            ++paints;
        return false;
    }
};

} // namespace

// Records the web pages the app asks to open instead of opening them
class UrlSpy : public QObject
{
    Q_OBJECT

public:
    QList<QUrl> urls;

public slots:
    void open(const QUrl &url) { urls.append(url); }
};

// The About window (spec §6.5): its fixed layout, what the version line says in each update state,
// where its pills and link go, the open source notices, and no Lato font left
class AboutTests : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();

    void windowKeepsItsSize();
    void layoutMatchesDesign();
    void inkIsCentred();
    void textSitsOnItsBaselines_data();
    void textSitsOnItsBaselines();
    void versionStates_data();
    void versionStates();
    void disabledCheckShowsOnlyVersion();
    void pillsOpenTheirTargets();
    void keyboardReachesEverything();
    void closesFromKeyboard();
    void latoIsGone();
    void noticesListBundledComponents();
    void noticesWindowFollowsTheme();
    void themeSwitchRepaints();
    void creditsBreakBetweenSentences();
    void longTranslationsStayInside();
    void renderPreviews();

private:
    static void setOption(const QString &key, const QVariant &value);
    static QColor colorAt(const QImage &image, const QPointF &point);
    static QImage renderTwice(QWidget *widget);
    // The leftmost and rightmost columns in a band of the image that differ from the canvas
    static QPair<qreal, qreal> inkExtent(const QImage &image, const QRect &band,
                                         const QColor &canvas);
    // The top and bottom rows of a band of the image that differ from the canvas
    static QPair<qreal, qreal> inkRows(const QImage &image, const QRect &band,
                                       const QColor &canvas);

    QPointer<QVAboutDialog> makeDialog(const QVersionNumber &latest = QVersionNumber());

    UrlSpy urlSpy;
    QList<QPointer<QVAboutDialog>> dialogs;
};

void AboutTests::setOption(const QString &key, const QVariant &value)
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

QColor AboutTests::colorAt(const QImage &image, const QPointF &point)
{
    const qreal ratio = image.devicePixelRatio();
    return image.pixelColor(qFloor(point.x() * ratio), qFloor(point.y() * ratio));
}

QImage AboutTests::renderTwice(QWidget *widget)
{
    QImage image(widget->size() * 2, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(2);
    image.fill(Qt::transparent);
    widget->render(&image);
    return image;
}

QPair<qreal, qreal> AboutTests::inkExtent(const QImage &image, const QRect &band,
                                          const QColor &canvas)
{
    const qreal ratio = image.devicePixelRatio();
    const QRect pixels(qFloor(band.left() * ratio), qFloor(band.top() * ratio),
                       qCeil(band.width() * ratio), qCeil(band.height() * ratio));
    int left = image.width();
    int right = -1;
    for (int y = pixels.top(); y <= pixels.bottom(); ++y) {
        for (int x = pixels.left(); x <= pixels.right(); ++x) {
            const QColor color = image.pixelColor(x, y);
            const int difference = qAbs(color.red() - canvas.red())
                    + qAbs(color.green() - canvas.green()) + qAbs(color.blue() - canvas.blue());
            if (difference > 24) {
                left = qMin(left, x);
                right = qMax(right, x);
            }
        }
    }
    return { left / ratio, (right + 1) / ratio };
}

QPair<qreal, qreal> AboutTests::inkRows(const QImage &image, const QRect &band,
                                        const QColor &canvas)
{
    const qreal ratio = image.devicePixelRatio();
    const QRect pixels(qFloor(band.left() * ratio), qFloor(band.top() * ratio),
                       qCeil(band.width() * ratio), qCeil(band.height() * ratio));
    int top = image.height();
    int bottom = -1;
    for (int y = pixels.top(); y <= pixels.bottom(); ++y) {
        for (int x = pixels.left(); x <= pixels.right(); ++x) {
            const QColor color = image.pixelColor(x, y);
            const int difference = qAbs(color.red() - canvas.red())
                    + qAbs(color.green() - canvas.green()) + qAbs(color.blue() - canvas.blue());
            if (difference > 24) {
                top = qMin(top, y);
                bottom = qMax(bottom, y);
            }
        }
    }
    return { top / ratio, (bottom + 1) / ratio };
}

QPointer<QVAboutDialog> AboutTests::makeDialog(const QVersionNumber &latest)
{
    // A null version is "still checking": unlike the default, it doesn't start a check online
    QPointer<QVAboutDialog> dialog = new QVAboutDialog(latest);
    dialogs.append(dialog);
    return dialog;
}

void AboutTests::initTestCase()
{
    // main() points QSettings at a temporary INI file before the application reads any settings
    QCOMPARE(QSettings::defaultFormat(), QSettings::IniFormat);
    QSettings settings;
    QCOMPARE(settings.format(), QSettings::IniFormat);
    QVERIFY(!settings.fileName().contains("Library/Preferences"));

    QDesktopServices::setUrlHandler(QStringLiteral("https"), &urlSpy, "open");
    QDesktopServices::setUrlHandler(QStringLiteral("http"), &urlSpy, "open");
}

void AboutTests::init()
{
    {
        QSettings settings;
        settings.remove("options");
    }
    setOption("appearance", 1);
    urlSpy.urls.clear();
}

void AboutTests::cleanup()
{
    const QList<QPointer<QVAboutDialog>> made = dialogs;
    dialogs.clear();
    for (const QPointer<QVAboutDialog> &dialog : made)
        delete dialog.data();
}

void AboutTests::windowKeepsItsSize()
{
    auto dialog = makeDialog();
    QCOMPARE(dialog->size(), QSize(360, 430));
    QCOMPARE(dialog->minimumSize(), QSize(360, 430));
    QCOMPARE(dialog->maximumSize(), QSize(360, 430));
    QVERIFY(!(dialog->windowFlags() & Qt::WindowContextHelpButtonHint));
    QCOMPARE(dialog->windowTitle(), QStringLiteral("About Bom"));

    dialog->show();
    QVERIFY(QTest::qWaitForWindowExposed(dialog));
    dialog->resize(500, 600);
    QCoreApplication::processEvents();
    QCOMPARE(dialog->size(), QSize(360, 430));
}

void AboutTests::layoutMatchesDesign()
{
    auto dialog = makeDialog(QVersionNumber(1, 0));

    // The flower: 96, centred, 50 from the top
    QCOMPARE(dialog->iconRect(), QRect(132, 50, 96, 96));

    // The wordmark: 34 high, 26 below the flower, centred, at the shape Comfortaa gives "bom"
    const QRectF wordmark = dialog->wordmarkRect();
    QCOMPARE(wordmark.height(), 34.0);
    QCOMPARE(wordmark.top(), 172.0);
    QVERIFY(qAbs(wordmark.center().x() - 180) < 0.001);
    QVERIFY(qAbs(wordmark.width() / wordmark.height() - 2127.0 / 825.0) < 0.001);

    // The version line: centred across the window less its 24 margins (its baseline, 30 below
    // the wordmark, is checked in textSitsOnItsBaselines)
    QLabel *version = dialog->versionLabel();
    QCOMPARE(version->geometry().left(), 24);
    QCOMPARE(version->geometry().width(), 312);
    QVERIFY(version->alignment() & Qt::AlignHCenter);
    QCOMPARE(version->font().pointSizeF(), 13.0);
    QCOMPARE(version->font().weight(), BomTheme::font(13, 400).weight());

    // The pills: grey, 32 high, 13pt text with 15 each side, 22 below the version's last baseline,
    // 10 apart and centred together, or one above the other if they don't fit side by side
    auto *repository = static_cast<BomPillButton *>(dialog->repositoryButton());
    auto *notices = static_cast<BomPillButton *>(dialog->noticesButton());
    const int extraVersionHeight = version->height() - version->heightForWidth(QWIDGETSIZE_MAX);
    QCOMPARE(repository->geometry().top(), 258 + extraVersionHeight);
    for (BomPillButton *pill : { repository, notices }) {
        QCOMPARE(pill->height(), 32);
        const QFontMetricsF metrics(BomTheme::font(pill, 13, 600, -0.005));
        QCOMPARE(pill->width(), qMin(312, qCeil(metrics.horizontalAdvance(pill->text()) + 30)));
    }
    if (notices->y() == repository->y()) {
        QCOMPARE(notices->x() - repository->geometry().right() - 1, 10);
        const qreal middle = (repository->x() + notices->geometry().right() + 1) / 2.0;
        QVERIFY(qAbs(middle - 180) <= 0.5);
    } else {
        QCOMPARE(notices->y(), repository->geometry().bottom() + 1 + 10);
        QVERIFY(qAbs(repository->geometry().center().x() + 0.5 - 180) <= 0.5);
        QVERIFY(qAbs(notices->geometry().center().x() + 0.5 - 180) <= 0.5);
    }

    // The credits: small and muted, a line every 18 (or the font's line height, where that is
    // more; the last baseline, 26 above the bottom, is checked in textSitsOnItsBaselines)
    const QList<QLabel *> credits = dialog->creditLabels();
    QVERIFY(credits.size() >= 2);
    for (int i = 0; i < credits.size(); ++i) {
        QLabel *line = credits.at(i);
        QCOMPARE(line->font().pointSizeF(), 12.0);
        QCOMPARE(line->geometry().left(), 24);
        QCOMPARE(line->geometry().width(), 312);
        const QFontMetricsF metrics(line->font(), line);
        if (i > 0)
            QCOMPARE(line->y() - credits.at(i - 1)->y(), qMax(18, qCeil(metrics.height())));
        QCOMPARE(line->palette().color(QPalette::WindowText), BomTheme::palette().muted);
    }
    QCOMPARE(version->palette().color(QPalette::WindowText), BomTheme::palette().muted);

    // Top to bottom, nothing touches
    QVERIFY(dialog->iconRect().bottom() < wordmark.top());
    QVERIFY(wordmark.bottom() < version->y());
    QVERIFY(version->geometry().bottom() < repository->y());
    QVERIFY(qMax(repository->geometry().bottom(), notices->geometry().bottom())
            < credits.first()->y());
}

void AboutTests::inkIsCentred()
{
    // What shows, not only the boxes: the flower with its shadow, the wordmark's letters, the
    // version and each line of the credits are centred in the window, each pill's words in it
    auto dialog = makeDialog(QVersionNumber(1, 0));
    const QImage image = renderTwice(dialog);
    const QColor canvas = BomTheme::palette().canvas;

    QList<QPair<QString, QRect>> bands = {
        { "icon", QRect(0, 40, 360, 120) },
        { "wordmark", dialog->wordmarkRect().toAlignedRect().adjusted(-40, 0, 40, 0) },
        { "version", dialog->versionLabel()->geometry() },
    };
    const QList<QLabel *> credits = dialog->creditLabels();
    for (int i = 0; i < credits.size(); ++i)
        bands.append({ QStringLiteral("credit %1").arg(i), credits.at(i)->geometry() });
    for (const auto &band : bands) {
        const QPair<qreal, qreal> extent = inkExtent(image, band.second, canvas);
        QVERIFY2(extent.second > extent.first, qPrintable(band.first));
        const qreal middle = (extent.first + extent.second) / 2;
        QVERIFY2(qAbs(middle - 180) <= 1,
                 qPrintable(QStringLiteral("%1 centred at %2").arg(band.first).arg(middle)));
    }

    for (QAbstractButton *pill : { dialog->repositoryButton(), dialog->noticesButton() }) {
        const QRect inside = pill->geometry().adjusted(12, 6, -12, -6);
        const QPair<qreal, qreal> extent = inkExtent(image, inside, BomTheme::palette().soft);
        const qreal middle = (extent.first + extent.second) / 2;
        QVERIFY2(qAbs(middle - pill->geometry().center().x() - 0.5) <= 1,
                 qPrintable(QStringLiteral("%1 at %2").arg(pill->text()).arg(middle)));
    }
}

void AboutTests::textSitsOnItsBaselines_data()
{
    QTest::addColumn<bool>("hangul");
    QTest::newRow("latin") << false;
    QTest::newRow("hangul") << true;
}

void AboutTests::textSitsOnItsBaselines()
{
    // The version line's baseline is 30 below the wordmark (236), the last credit's 26 above the
    // bottom (404), whatever font the words need: each shows exactly where the same words drawn
    // straight on that baseline do
    QFETCH(bool, hangul);
    HangulTranslator translator;
    if (hangul)
        QCoreApplication::installTranslator(&translator);
    auto dialog = makeDialog();
    if (hangul)
        QCoreApplication::removeTranslator(&translator);
    QCOMPARE(dialog->versionText().startsWith(QStringLiteral("버전")), hangul);

    const QImage image = renderTwice(dialog);
    const QColor canvas = BomTheme::palette().canvas;
    const QList<QPair<QLabel *, qreal>> lines = {
        { dialog->versionLabel(), 236 },
        { dialog->creditLabels().last(), qreal(dialog->height() - 26) },
    };
    for (const auto &line : lines) {
        QLabel *label = line.first;
        QImage reference(image.size(), QImage::Format_ARGB32_Premultiplied);
        reference.setDevicePixelRatio(2);
        reference.fill(canvas);
        {
            QPainter painter(&reference);
            painter.setFont(label->font());
            painter.setPen(BomTheme::palette().muted);
            painter.drawText(QPointF(24, line.second),
                             label->accessibleName().isEmpty() ? label->text()
                                                               : label->accessibleName());
        }
        // From above the tallest letters to below the descenders, clear of the line above
        const QRect band(0, qFloor(line.second) - 14, 360, 19);
        const QPair<qreal, qreal> shown = inkRows(image, band, canvas);
        const QPair<qreal, qreal> expected = inkRows(reference, band, canvas);
        QVERIFY2(qAbs(shown.first - expected.first) <= 0.5
                         && qAbs(shown.second - expected.second) <= 0.5,
                 qPrintable(QStringLiteral("%1: rows %2-%3, drawn on the baseline %4-%5")
                                    .arg(label->objectName())
                                    .arg(shown.first)
                                    .arg(shown.second)
                                    .arg(expected.first)
                                    .arg(expected.second)));
    }
}

void AboutTests::versionStates_data()
{
    QTest::addColumn<QByteArray>("reply");
    QTest::addColumn<QString>("text");
    QTest::addColumn<bool>("link");

#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
    const QString current = QStringLiteral(QV_VERSION_STRING);
    // A null reply stands for a check that hasn't come back yet
    QTest::newRow("checking") << QByteArray() << QStringLiteral("Version %1").arg(current) << false;
    QTest::newRow("up to date") << QByteArray(
            R"({"tag_name":"v)" QV_VERSION_STRING
            R"("})") << QStringLiteral("Version %1 \u00B7 You're up to date").arg(current)
                                << false;
    QTest::newRow("newer")
            << QByteArray(R"({"tag_name":"v99.10"})")
            << QStringLiteral("Version %1 \u00B7 Version 99.10 is available").arg(current) << true;
    QTest::newRow("failed") << QByteArray(
            "<html>") << QStringLiteral("Version %1 \u00B7 Couldn't check for updates").arg(current)
                            << false;
#endif
}

void AboutTests::versionStates()
{
#ifdef QV_DISABLE_ONLINE_VERSION_CHECK
    QSKIP("This build has no update check");
#else
    QFETCH(QByteArray, reply);
    QFETCH(QString, text);
    QFETCH(bool, link);

    const QVersionNumber latest = reply.isNull() ? QVersionNumber() : checkedVersion(reply);
    // Opened with what the check found, and told later, as QVApplication does. A failed check
    // only arrives later: opened with it, the window checks again (online), which is not for here.
    const bool failed = latest == UpdateChecker::errorVersion();
    for (int told = failed ? 1 : 0; told < 2; ++told) {
        QPointer<QVAboutDialog> dialog;
        if (told) {
            dialog = makeDialog();
            QCOMPARE(dialog->versionText(), QStringLiteral("Version " QV_VERSION_STRING));
            dialog->setLatestVersion(latest);
        } else {
            dialog = makeDialog(latest);
        }
        QCOMPARE(dialog->getLatestVersion(), latest);
        QCOMPARE(dialog->versionText(), text);
        QCOMPARE(dialog->versionLabel()->accessibleName(), text);

        // Only a newer release makes a link, to the releases page, that the keyboard can reach
        QLabel *label = dialog->versionLabel();
        QCOMPARE(label->text().contains(QStringLiteral("<a ")), link);
        QCOMPARE(bool(label->textInteractionFlags() & Qt::LinksAccessibleByKeyboard), link);
        QCOMPARE(bool(label->focusPolicy() & Qt::TabFocus), link);
        if (link) {
            QVERIFY(label->text().contains(QVAboutDialog::releasesUrl().toString()));
            // In ink, not a link colour
            QVERIFY(label->text().contains(BomTheme::palette().ink.name()));
            emit label->linkActivated(QVAboutDialog::releasesUrl().toString());
            QCOMPARE(urlSpy.urls.value(0),
                     QUrl("https://github.com/dartworklabs/bom/releases/latest"));
            urlSpy.urls.clear();
        }
    }
#endif
}

void AboutTests::disabledCheckShowsOnlyVersion()
{
#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
    QSKIP("Only for builds with -DQV_DISABLE_ONLINE_VERSION_CHECK=ON");
#else
    // Whatever it is given, even the default that would start a check elsewhere
    auto plain = new QVAboutDialog();
    dialogs.append(plain);
    QCOMPARE(plain->versionText(), QStringLiteral("Version " QV_VERSION_STRING));
    for (const QVersionNumber &latest :
         { QVersionNumber(), QVersionNumber(-1), QVersionNumber(1, 0), QVersionNumber(99, 0) }) {
        auto dialog = makeDialog(latest);
        QCOMPARE(dialog->versionText(), QStringLiteral("Version " QV_VERSION_STRING));
        dialog->setLatestVersion(QVersionNumber(99, 1));
        QCOMPARE(dialog->versionText(), QStringLiteral("Version " QV_VERSION_STRING));
        QVERIFY(!dialog->versionLabel()->text().contains(QStringLiteral("<a ")));
    }
#endif
}

void AboutTests::pillsOpenTheirTargets()
{
    auto dialog = makeDialog(QVersionNumber(1, 0));
    dialog->show();
    QVERIFY(QTest::qWaitForWindowExposed(dialog));

    QAbstractButton *repository = dialog->repositoryButton();
    QCOMPARE(repository->text(), QStringLiteral("GitHub"));
    QTest::mouseClick(repository, Qt::LeftButton, {}, repository->rect().center());
    QCOMPARE(urlSpy.urls, QList<QUrl>{ QUrl("https://github.com/dartworklabs/bom") });

    // The notices open in a window of their own, without going online
    QAbstractButton *noticesPill = dialog->noticesButton();
    QCOMPARE(noticesPill->text(), QStringLiteral("Open Source Notices"));
    QVERIFY(!dialog->noticesWindow());
    QTest::mouseClick(noticesPill, Qt::LeftButton, {}, noticesPill->rect().center());
    QDialog *notices = dialog->noticesWindow();
    QVERIFY(notices);
    QVERIFY(notices->isVisible());
    QCOMPARE(notices->windowTitle(), QStringLiteral("Open Source Notices"));
    QCOMPARE(urlSpy.urls.size(), 1);

    // Pressing it again brings the same window back
    QTest::mouseClick(noticesPill, Qt::LeftButton, {}, noticesPill->rect().center());
    QCOMPARE(dialog->noticesWindow(), notices);

    // Links in the notices open in the browser
    auto *browser = notices->findChild<QTextBrowser *>();
    QVERIFY(browser);
    QVERIFY(!browser->openLinks());
    emit browser->anchorClicked(QUrl("https://www.qt.io"));
    QCOMPARE(urlSpy.urls.last(), QUrl("https://www.qt.io"));
}

void AboutTests::keyboardReachesEverything()
{
    if (QGuiApplication::styleHints()->tabFocusBehavior() != Qt::TabFocusAllControls)
        QSKIP("Tab reaches buttons only when the system lets it");

    auto dialog = makeDialog(QVersionNumber(99, 0));
    dialog->show();
    dialog->activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(dialog));

    QLabel *version = dialog->versionLabel();
    auto *repository = static_cast<BomPillButton *>(dialog->repositoryButton());
    auto *notices = static_cast<BomPillButton *>(dialog->noticesButton());
    QCOMPARE(repository->accessibleName(), QStringLiteral("GitHub"));
    QCOMPARE(notices->accessibleName(), QStringLiteral("Open Source Notices"));
    QCOMPARE(version->accessibleName(), dialog->versionText());

    // Nothing is picked when it opens, so Return doesn't open a page
    QVERIFY(!repository->hasFocus());
    QVERIFY(!notices->hasFocus());
    QTest::keyClick(dialog, Qt::Key_Return);
    QVERIFY(urlSpy.urls.isEmpty());
    QVERIFY(dialog->isVisible());

#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
    // Tab goes to the release link first, in one step, and Return opens the releases page;
    // Shift-Tab from the first pill comes back to it
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
    QCOMPARE(QApplication::focusWidget(), version);
    QTest::keyClick(version, Qt::Key_Return);
    QCOMPARE(urlSpy.urls, QList<QUrl>{ QVAboutDialog::releasesUrl() });
    QTest::keyClick(version, Qt::Key_Tab);
    QVERIFY(repository->hasFocus());
    QTest::keyClick(repository, Qt::Key_Backtab, Qt::ShiftModifier);
    QCOMPARE(QApplication::focusWidget(), version);
    QTest::keyClick(version, Qt::Key_Return);
    QCOMPARE(urlSpy.urls.size(), 2);
    QTest::keyClick(version, Qt::Key_Tab);
#else
    // No update check, no link: Tab goes straight to the pills
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
#endif

    // Then each pill, with a focus ring
    QVERIFY(repository->hasFocus());
    QVERIFY(repository->showsFocusRing());
    QTest::keyClick(repository, Qt::Key_Return);
    QCOMPARE(urlSpy.urls.last(), QVAboutDialog::repositoryUrl());
    QTest::keyClick(repository, Qt::Key_Tab);
    QVERIFY(notices->hasFocus());
    QTest::keyClick(notices, Qt::Key_Space);
    QTRY_VERIFY(dialog->noticesWindow() && dialog->noticesWindow()->isVisible());
    dialog->noticesWindow()->close();

    // Without a link, Tab goes straight to the pills
    auto upToDate = makeDialog(QVersionNumber(1, 0));
    upToDate->show();
    upToDate->activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(upToDate));
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
    QVERIFY(upToDate->repositoryButton()->hasFocus());
}

void AboutTests::closesFromKeyboard()
{
    // Escape and Command-W (Ctrl+W) close the About window and the notices window
    for (const QKeySequence &keys :
         { QKeySequence(Qt::Key_Escape), QKeySequence(QKeySequence::Close) }) {
        auto dialog = makeDialog(QVersionNumber(1, 0));
        dialog->show();
        dialog->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(dialog));

        dialog->noticesButton()->click();
        QPointer<QDialog> notices = dialog->noticesWindow();
        QVERIFY(notices);
        notices->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(notices));
        QTRY_COMPARE(QGuiApplication::focusWindow(), notices->windowHandle());
        QTest::keySequence(notices.data(), keys);
        QTRY_VERIFY(!notices || !notices->isVisible());
        QVERIFY(dialog->isVisible());

        dialog->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(dialog));
        QTest::keySequence(dialog.data(), keys);
        QTRY_VERIFY(!dialog || !dialog->isVisible());
    }
}

void AboutTests::latoIsGone()
{
    QVERIFY(!QFile::exists(QStringLiteral(":/fonts/Lato-Light.ttf")));
    QVERIFY(!QFile::exists(QStringLiteral(":/fonts/Lato-Regular.ttf")));
    QDirIterator resources(QStringLiteral(":/"), QDirIterator::Subdirectories);
    int count = 0;
    while (resources.hasNext()) {
        const QString path = resources.next();
        ++count;
        QVERIFY2(
                !QFileInfo(path).fileName().startsWith(QStringLiteral("lato"), Qt::CaseInsensitive),
                qPrintable(path));
    }
    QVERIFY(count > 0);

    // The window's words are in the system font, like the rest of Bom
    auto dialog = makeDialog(QVersionNumber(1, 0));
    const QString systemFamily = QGuiApplication::font().family();
    QList<QWidget *> parts = { dialog->versionLabel(), dialog->repositoryButton(),
                               dialog->noticesButton() };
    for (QLabel *line : dialog->creditLabels())
        parts.append(line);
    for (QWidget *part : parts) {
        QVERIFY(!part->font().family().contains(QStringLiteral("Lato"), Qt::CaseInsensitive));
        QCOMPARE(part->font().family(), systemFamily);
    }
}

void AboutTests::noticesListBundledComponents()
{
    QFile file(QStringLiteral(":/notices/THIRD_PARTY_NOTICES.md"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QString markdown = QString::fromUtf8(file.readAll());

    // Each component the macOS release carries, with its license, in one paragraph or list item
    // of the notices as they show
    QTextDocument document;
#if QT_CONFIG(textmarkdownreader)
    document.setMarkdown(markdown);
#else
    document.setPlainText(markdown);
#endif
    QStringList shown;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next())
        shown.append(block.text().simplified());
    const QStringList blocks = shown;

    const QList<QPair<QString, QString>> components = {
        { "Bom", "GPL-3.0" },
        { "qView", "GPL-3.0" },
        { "jurplel and qView contributors", "GPL-3.0" },
        { "Qt", "LGPL-3.0" },
        { "libjpeg-turbo", "BSD-3-Clause" },
        { "libtiff", "libtiff License" },
        { "libwebp", "BSD-3-Clause" },
        { "KImageFormats", "LGPL-2.1-or-later" },
        { "KArchive", "LGPL-2.0-or-later" },
        { "QtApng", "BSD-3-Clause" },
        { "libheif", "LGPL-3.0-or-later" },
        { "libde265", "LGPL-3.0-or-later" },
        { "x265", "GPL-2.0-or-later" },
        { "libavif", "BSD-2-Clause" },
        { "libaom", "BSD-2-Clause" },
        { "libyuv", "BSD-3-Clause" },
        { "libjxl", "BSD-3-Clause" },
        { "Highway", "Apache-2.0" },
        { "Brotli", "MIT" },
        { "Little CMS", "MIT" },
        { "LibRaw", "LGPL-2.1-only" },
        { "OpenEXR", "BSD-3-Clause" },
        { "Imath", "BSD-3-Clause" },
        { "libdeflate", "MIT" },
        { "libpng", "PNG Reference Library License" },
        { "zlib", "zlib License" },
        { "Comfortaa", "OFL-1.1" },
    };
    for (const auto &component : components) {
        bool found = false;
        for (const QString &block : blocks) {
            if (block.contains(component.first) && block.contains(component.second))
                found = true;
        }
        QVERIFY2(found, qPrintable(component.first + QStringLiteral(" with ") + component.second));
    }

    // Every item names where it comes from, with a link to it
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        if (!block.textList())
            continue;
        bool linked = false;
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextCharFormat format = it.fragment().charFormat();
            if (format.isAnchor() && format.anchorHref().startsWith(QStringLiteral("http")))
                linked = true;
        }
        QVERIFY2(linked, qPrintable(block.text()));
    }

    // Lato is not shipped, so it isn't listed either
    QVERIFY(!markdown.contains(QStringLiteral("Lato")));
}

void AboutTests::noticesWindowFollowsTheme()
{
    auto dialog = makeDialog(QVersionNumber(1, 0));
    dialog->noticesButton()->click();
    QDialog *notices = dialog->noticesWindow();
    QVERIFY(notices);
    auto *browser = notices->findChild<QTextBrowser *>();
    QVERIFY(browser);

    // The notices as written, readable as they show
    const QString text = browser->document()->toPlainText();
    QVERIFY(text.startsWith(QStringLiteral("Open Source Notices")));
    QVERIFY(text.contains(QStringLiteral("libheif")));
    QVERIFY(text.contains(QStringLiteral("Comfortaa")));
    QVERIFY(browser->isReadOnly());
    QCOMPARE(notices->size(), QSize(480, 560));

    // One type scale: the title 17pt/600, everything else 13pt, in ink
    const QTextBlock title = browser->document()->begin();
    QCOMPARE(title.begin().fragment().charFormat().font().pointSizeF(), 17.0);
    for (QTextBlock block = title.next(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextCharFormat format = it.fragment().charFormat();
            QCOMPARE(format.font().pointSizeF(), 13.0);
            QCOMPARE(format.foreground().color(), BomTheme::palette().ink);
        }
    }

    QImage image = renderTwice(notices);
    QCOMPARE(colorAt(image, QPointF(4, notices->height() - 4)), QColor("#FFFFFF"));

    setOption("appearance", 2);
    QTRY_COMPARE(browser->palette().color(QPalette::Base), QColor("#161616"));
    image = renderTwice(notices);
    QCOMPARE(colorAt(image, QPointF(4, notices->height() - 4)), QColor("#161616"));
    QCOMPARE(browser->document()->begin().begin().fragment().charFormat().foreground().color(),
             QColor("#F2F2F0"));
}

void AboutTests::themeSwitchRepaints()
{
    auto dialog = makeDialog(QVersionNumber(1, 0));
    const QPointF canvasPoint(10, 10);
    QAbstractButton *pill = dialog->repositoryButton();
    const QPointF pillPoint = pill->geometry().topLeft() + QPointF(8, pill->height() / 2.0);
    const QRect wordmarkBand = dialog->wordmarkRect().toAlignedRect();

    // The wordmark's ink: its darkest pixel in light, its lightest in dark
    const auto wordmarkInk = [&](const QImage &image, bool darkest) {
        QColor best;
        for (int y = wordmarkBand.top() * 2; y < (wordmarkBand.bottom() + 1) * 2; ++y) {
            for (int x = wordmarkBand.left() * 2; x < (wordmarkBand.right() + 1) * 2; ++x) {
                const QColor color = image.pixelColor(x, y);
                if (!best.isValid()
                    || (darkest ? color.lightness() < best.lightness()
                                : color.lightness() > best.lightness()))
                    best = color;
            }
        }
        return best;
    };

    QImage image = renderTwice(dialog);
    QCOMPARE(colorAt(image, canvasPoint), QColor("#FFFFFF"));
    QCOMPARE(colorAt(image, pillPoint), QColor("#F4F4F3"));
    QCOMPARE(wordmarkInk(image, true), QColor("#241F1E"));

    // Shown, it repaints on its own when the appearance changes
    dialog->show();
    QVERIFY(QTest::qWaitForWindowExposed(dialog));
    QCoreApplication::processEvents();
    PaintCounter paints;
    dialog->installEventFilter(&paints);

    setOption("appearance", 2);
    QTRY_VERIFY(paints.paints > 0);
    image = renderTwice(dialog);
    QCOMPARE(colorAt(image, canvasPoint), QColor("#161616"));
    QCOMPARE(colorAt(image, pillPoint), QColor("#232323"));
    QCOMPARE(wordmarkInk(image, false), QColor("#F2EEEC"));
    QCOMPARE(dialog->versionLabel()->palette().color(QPalette::WindowText), QColor("#9A9A96"));
    for (QLabel *line : dialog->creditLabels())
        QCOMPARE(line->palette().color(QPalette::WindowText), QColor("#9A9A96"));

    // And back
    setOption("appearance", 1);
    QTRY_COMPARE(colorAt(renderTwice(dialog), canvasPoint), QColor("#FFFFFF"));
}

void AboutTests::creditsBreakBetweenSentences()
{
    auto dialog = makeDialog(QVersionNumber(1, 0));
    const QString first =
            QStringLiteral("Based on qView by jurplel and contributors. Made by dartworklabs.");
    const QString second =
            QStringLiteral("GPL-3.0 \u00B7 \u00A9 2018\u20132025 jurplel and qView contributors");

    QStringList lines;
    QList<qreal> widths;
    for (QLabel *line : dialog->creditLabels()) {
        lines.append(line->text());
        const QFontMetricsF metrics(line->font(), line);
        widths.append(metrics.horizontalAdvance(line->text()));
        QVERIFY2(widths.last() <= 312, qPrintable(line->text()));
    }
    // All the words, in order, each credit starting on a line of its own
    QCOMPARE(lines.join(QLatin1Char(' ')), first + QLatin1Char(' ') + second);

    // The first credit, when it is too long for one line in this font, breaks after its first
    // sentence (if that fits on a line). A sentence that needs more than one line breaks into
    // lines of about the same length, so no word is left alone on a line.
    const QFontMetricsF metrics(dialog->creditLabels().first()->font(),
                                dialog->creditLabels().first());
    const QString firstSentence = QStringLiteral("Based on qView by jurplel and contributors.");
    if (metrics.horizontalAdvance(first) <= 312)
        QCOMPARE(lines.value(0), first);
    else if (metrics.horizontalAdvance(firstSentence) <= 312)
        QCOMPARE(lines.value(0), firstSentence);
    if (metrics.horizontalAdvance(second) <= 312) {
        QCOMPARE(lines.last(), second);
    } else {
        const int count = static_cast<int>(lines.size());
        QVERIFY2(qAbs(widths.at(count - 2) - widths.at(count - 1)) < 312 / 3.0,
                 qPrintable(lines.join(QLatin1Char('|'))));
    }
    const QStringList shown = lines;
    for (const QString &line : shown)
        QVERIFY2(line.contains(QLatin1Char(' ')), qPrintable(line));
}

void AboutTests::longTranslationsStayInside()
{
    LongTranslator translator;
    QCoreApplication::installTranslator(&translator);
    auto dialog = makeDialog(QVersionNumber(99, 0));
    QCoreApplication::removeTranslator(&translator);

    // Everything stays in the window, inside its margins, and nothing overlaps; the window is as
    // wide as ever and only as much taller as the words need
    QCOMPARE(dialog->width(), 360);
    QVERIFY(dialog->height() >= 430);
    QList<QWidget *> parts = { dialog->versionLabel(), dialog->repositoryButton(),
                               dialog->noticesButton() };
    for (QLabel *line : dialog->creditLabels())
        parts.append(line);
    QRect previous(0, 0, 360, qCeil(dialog->wordmarkRect().bottom()));
    for (QWidget *part : parts) {
        QVERIFY2(QRect(24, 0, 312, dialog->height()).contains(part->geometry()),
                 qPrintable(part->objectName()));
        QVERIFY2(part->y() > previous.bottom() || part->geometry().top() == previous.top(),
                 qPrintable(part->objectName()));
        if (part->y() > previous.bottom())
            previous = part->geometry();
    }
    for (QLabel *line : dialog->creditLabels()) {
        const QFontMetricsF metrics(line->font(), line);
        QVERIFY2(metrics.horizontalAdvance(line->text()) <= 312, qPrintable(line->text()));
    }

    const QLabel *lastCredit = dialog->creditLabels().last();
    QVERIFY(lastCredit->geometry().bottom() < dialog->height());
    QVERIFY(qMax(dialog->repositoryButton()->geometry().bottom(),
                 dialog->noticesButton()->geometry().bottom())
                    + 24
            < dialog->creditLabels().first()->y());

    // The language changing while it is open lays it out again, and back
    auto english = makeDialog(QVersionNumber(1, 0));
    const int creditLines = static_cast<int>(english->creditLabels().size());
    QCoreApplication::installTranslator(&translator);
    QTRY_VERIFY(english->creditLabels().size() > creditLines);
    QVERIFY(english->height() > 430);
    QCoreApplication::removeTranslator(&translator);
    QTRY_COMPARE(static_cast<int>(english->creditLabels().size()), creditLines);
    QCOMPARE(english->noticesButton()->text(), QStringLiteral("Open Source Notices"));
    QCOMPARE(english->size(), QSize(360, 430));
}

void AboutTests::renderPreviews()
{
    // Off by default: BOM_ABOUT_RENDER_DIR=<folder> writes the window in light and dark in each
    // update state, and the notices window, in Korean too with BOM_ABOUT_KO_QM=<path of
    // qview_ko.qm>
    const QString outputDir = qEnvironmentVariable("BOM_ABOUT_RENDER_DIR");
    if (outputDir.isEmpty())
        QSKIP("Set BOM_ABOUT_RENDER_DIR to write preview images");
    QVERIFY(QDir().mkpath(outputDir));

    const QString koreanCatalog = qEnvironmentVariable("BOM_ABOUT_KO_QM");
    QList<QPair<QString, QString>> languages = { { "en", QString() } };
    if (!koreanCatalog.isEmpty())
        languages.append({ "ko", koreanCatalog });

    QList<QPair<QString, QVersionNumber>> states = { { "checking", QVersionNumber() } };
#ifdef QV_DISABLE_ONLINE_VERSION_CHECK
    states = { { "nocheck", QVersionNumber() } };
#else
    states.append({ "uptodate", UpdateChecker::currentVersion() });
    states.append({ "available", QVersionNumber(1, 10) });
    states.append({ "failed", UpdateChecker::errorVersion() });
#endif

    for (const auto &language : languages) {
        QTranslator translator;
        if (!language.second.isEmpty()) {
            QVERIFY(translator.load(language.second));
            QCoreApplication::installTranslator(&translator);
        }
        for (int appearance : { 1, 2 }) {
            setOption("appearance", appearance);
            const QString tone = appearance == 1 ? QStringLiteral("light") : QStringLiteral("dark");
            for (const auto &state : states) {
                auto dialog = makeDialog();
                dialog->setLatestVersion(state.second);
                QVERIFY(renderTwice(dialog).save(
                        QDir(outputDir).filePath(QStringLiteral("about-%1-%2-%3.png")
                                                         .arg(language.first, tone, state.first))));
                if (state.first == states.first().first) {
                    dialog->noticesButton()->click();
                    QVERIFY(renderTwice(dialog->noticesWindow())
                                    .save(QDir(outputDir).filePath(
                                            QStringLiteral("notices-%1-%2.png")
                                                    .arg(language.first, tone))));
                }
                delete dialog.data();
            }
        }
        if (!language.second.isEmpty())
            QCoreApplication::removeTranslator(&translator);
    }
}

int main(int argc, char *argv[])
{
    // Settings go to a temporary INI file, never to the app's real settings
    QTemporaryDir settingsDir;
    if (!settingsDir.isValid())
        return 1;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());

    // Points are pixels, as on macOS, where the window's numbers come from (unless the run asks
    // for another DPI)
    if (!qEnvironmentVariableIsSet("QT_FONT_DPI"))
        qputenv("QT_FONT_DPI", "72");

    QVApplication app(argc, argv);
    AboutTests aboutTests;
    return QTest::qExec(&aboutTests, argc, argv);
}

#include "tst_abouttests.moc"
