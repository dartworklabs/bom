#include <QtTest>

#include "bomnotices.h"
#include "bompillbutton.h"
#include "bomtheme.h"
#include "qvaboutdialog.h"
#include "qvapplication.h"
#include "updatechecker.h"

#include <QAbstractTextDocumentLayout>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFontMetricsF>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QNetworkProxy>
#include <QPainter>
#include <QPointer>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTranslator>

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
#endif // QV_DISABLE_ONLINE_VERSION_CHECK

// Stands in for a language whose words run long: every About sentence three times over, without
// sentence ends, and the pills' words half as long again (a pill's words stay on one line, so a
// translation must fit the window; everyCatalogFits holds the real ones to that)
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
        if (text == QLatin1String("GitHub"))
            return QStringLiteral("GitHub GitHub");
        if (text == QLatin1String("Open Source Notices"))
            return noticesWords;
        return text + QLatin1Char(' ') + text + QLatin1Char(' ') + text;
    }

    bool isEmpty() const override { return false; }

    // The notices pill's words
    QString noticesWords = QStringLiteral("Open Source Notices and Licenses");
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
            return QStringLiteral("\uBC84\uC804 %1");
        if (source.startsWith(QLatin1String("GPL-3.0")))
            return QStringLiteral("GPL-3.0 \u00B7 \u00A9 2018\u20132025 jurplel\uACFC qView "
                                  "\uAE30\uC5EC\uC790\uB4E4");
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

// The version as the window shows it: a nightly build adds its build number
QString shownVersion()
{
#ifdef NIGHTLY
    return QStringLiteral(QV_VERSION_STRING " (" NIGHTLY ")");
#else
    return QStringLiteral(QV_VERSION_STRING);
#endif
}

QString versionAlone()
{
    return QStringLiteral("Version %1").arg(shownVersion());
}

// The components of a build's notices that list each file of the app
QMap<QString, QStringList> owners(const BomNotices::Notices &notices)
{
    QMap<QString, QStringList> owners;
    for (const BomNotices::Group &group : notices.groups) {
        for (const BomNotices::Component &component : group.components) {
            for (const QString &path : component.bundle)
                owners[path].append(component.name);
        }
    }
    return owners;
}

// The first component of a build's notices with this name
BomNotices::Component component(const BomNotices::Notices &notices, const QString &name)
{
    for (const BomNotices::Group &group : notices.groups) {
        for (const BomNotices::Component &component : group.components) {
            if (component.name == name)
                return component;
        }
    }
    return {};
}

// The files of a bundle list in tests/data
QStringList bundleList(const QString &name)
{
    QFile file(QStringLiteral(QV_TESTS_DATA_DIR "/") + name);
    QStringList files;
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return files;
    while (!file.atEnd()) {
        const QString line = QString::fromUtf8(file.readLine()).trimmed();
        if (!line.isEmpty() && !line.startsWith(QLatin1Char('#')))
            files.append(line);
    }
    return files;
}

// The upstream facts the notices must agree with, pinned apart from them
// (dist/notices-upstream.json, which dist/scripts/check-notices.py reads too)
QJsonObject upstreamPins()
{
    QFile file(QStringLiteral(QV_TESTS_DATA_DIR "/../../dist/notices-upstream.json"));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

// A pinned pattern as this app shows it: a build's KDE version and the version filled in as
// check-notices.py fills them, then this app's own values as the notices fill them
QString pinned(QString pattern, const QJsonObject &facts = {}, const QString &version = {})
{
    const QString kde = facts.value(QLatin1String("kde")).toString();
    pattern.replace(QStringLiteral("{kde}"), kde);
    pattern.replace(QStringLiteral("{kdeSeries}"), kde.section(QLatin1Char('.'), 0, 1));
    pattern.replace(QStringLiteral("{version}"), version);
    const QVersionNumber qt = QVersionNumber::fromString(QString::fromLatin1(qVersion()));
    pattern.replace(QStringLiteral("{bomVersion}"), QStringLiteral(QV_VERSION_STRING));
    pattern.replace(QStringLiteral("{repo}"), QStringLiteral(QV_GITHUB_REPO));
    pattern.replace(QStringLiteral("{qtVersion}"), qt.toString());
    pattern.replace(QStringLiteral("{qtSeries}"),
                    QStringLiteral("%1.%2").arg(qt.majorVersion()).arg(qt.minorVersion()));
    return pattern;
}

// The SPDX license ids of an expression, without their -only, -or-later or + suffixes
QSet<QString> licenseIds(const QString &expression)
{
    static const QRegularExpression separators(QStringLiteral("[\\s()]+"));
    static const QRegularExpression suffix(QStringLiteral("(-only|-or-later|\\+)$"));
    QSet<QString> ids;
    const QStringList tokens = expression.split(separators, Qt::SkipEmptyParts);
    for (QString token : tokens) {
        if (token == QLatin1String("AND") || token == QLatin1String("OR")
            || token == QLatin1String("WITH"))
            continue;
        ids.insert(token.remove(suffix));
    }
    return ids;
}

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

// The About window (spec §6.5): its layout, what the version line says in each update state,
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
    void nightlyNamesItsBuild();
    void disabledCheckShowsOnlyVersion();
    void knownFailureShowsAtOnce();
    void pillsOpenTheirTargets();
    void keyboardReachesEverything();
    void themeSwitchKeepsTheLink();
    void closesFromKeyboard();
    void latoIsGone();
    void noticesListWhatIsBundled_data();
    void noticesListWhatIsBundled();
    void noticesTextsAreComplete();
    void noticesOutsideMacOS();
    void noticesNameTheAppAsItIs();
    void noticesSayWhichQtTheyDescribe();
    void noticesFromTheKeyboard();
    void noticesKeepTheLinkOnThemeChange_data();
    void noticesKeepTheLinkOnThemeChange();
    void noticesWindowFollowsTheme_data();
    void noticesWindowFollowsTheme();
    void themeSwitchRepaints();
    void creditsBreakBetweenSentences();
    void longTranslationsStayInside();
    void everyCatalogFits();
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
    // What doesn't show whole: words wider or taller than their label or pill, parts outside the
    // window or on top of each other. Empty when everything shows.
    static QStringList clipped(QVAboutDialog *dialog);
    // The design's numbers are points shown as pixels, as on macOS
    static bool atDesignDpi();

    QPointer<QVAboutDialog>
    makeDialog(UpdateChecker::State state = UpdateChecker::State::NotChecked,
               const QVersionNumber &latest = QVersionNumber());
    QVAboutDialog *openedAbout() const;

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

QStringList AboutTests::clipped(QVAboutDialog *dialog)
{
    QStringList problems;
    const QRect window(0, 0, dialog->width(), dialog->height());
    if (dialog->width() != 360)
        problems.append(QStringLiteral("window %1 wide").arg(dialog->width()));
    if (dialog->height() < 430)
        problems.append(QStringLiteral("window %1 tall").arg(dialog->height()));

    QList<QWidget *> parts = { dialog->versionLabel() };
    for (QLabel *line : dialog->creditLabels())
        parts.append(line);
    for (QWidget *part : { dialog->repositoryButton(), dialog->noticesButton() })
        parts.append(part);

    for (QWidget *part : parts) {
        const QString name = part->objectName();
        if (!window.contains(part->geometry()))
            problems.append(name + QStringLiteral(" outside the window"));
        if (auto *label = qobject_cast<QLabel *>(part)) {
            QTextDocument document;
            document.setDefaultFont(label->font());
            document.setDocumentMargin(0);
            if (label->textFormat() == Qt::PlainText)
                document.setPlainText(label->text());
            else
                document.setHtml(label->text());
            document.setTextWidth(label->width());
            if (label->textFormat() == Qt::PlainText) {
                const QFontMetricsF metrics(label->font(), label);
                if (metrics.horizontalAdvance(label->text()) > label->width() + 0.5)
                    problems.append(name + QStringLiteral(" too narrow: ") + label->text());
            } else if (document.idealWidth() > label->width() + 0.5) {
                problems.append(name + QStringLiteral(" too narrow: ") + label->text());
            }
            if (document.size().height() > label->height() + 0.5)
                problems.append(name + QStringLiteral(" too short: ") + label->text());
        } else {
            auto *pill = static_cast<BomPillButton *>(part);
            if (pill->labelledSizeHint().width() > pill->width())
                problems.append(name + QStringLiteral(" too narrow for ") + pill->text());
        }
    }

    for (int i = 0; i < parts.size(); ++i) {
        for (int j = i + 1; j < parts.size(); ++j) {
            if (parts.at(i)->geometry().intersects(parts.at(j)->geometry())) {
                problems.append(parts.at(i)->objectName() + QStringLiteral(" on ")
                                + parts.at(j)->objectName());
            }
        }
    }
    return problems;
}

bool AboutTests::atDesignDpi()
{
    QWidget widget;
    return widget.logicalDpiY() == 72;
}

QPointer<QVAboutDialog> AboutTests::makeDialog(UpdateChecker::State state,
                                               const QVersionNumber &latest)
{
    QPointer<QVAboutDialog> dialog = new QVAboutDialog;
    dialog->setUpdateState(state, latest);
    dialogs.append(dialog);
    return dialog;
}

QVAboutDialog *AboutTests::openedAbout() const
{
    const QWidgetList windows = QApplication::topLevelWidgets();
    for (QWidget *window : windows) {
        if (auto *about = qobject_cast<QVAboutDialog *>(window)) {
            if (about->isVisible())
                return about;
        }
    }
    return nullptr;
}

void AboutTests::initTestCase()
{
    // main() points QSettings at a temporary INI file before the application reads any settings,
    // and sends every request to a closed port, so nothing here goes online
    QCOMPARE(QSettings::defaultFormat(), QSettings::IniFormat);
    QSettings settings;
    QCOMPARE(settings.format(), QSettings::IniFormat);
    QVERIFY(!settings.fileName().contains("Library/Preferences"));
    QCOMPARE(QNetworkProxy::applicationProxy().port(), quint16(9));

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
    while (QVAboutDialog *about = openedAbout())
        delete about;
}

void AboutTests::windowKeepsItsSize()
{
    if (!atDesignDpi())
        QSKIP("The design's 430 is for points shown as pixels; everyCatalogFits covers this DPI");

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
    if (!atDesignDpi())
        QSKIP("The design's numbers are points shown as pixels");

    auto dialog = makeDialog(UpdateChecker::State::Checked, UpdateChecker::currentVersion());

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
    // 10 apart and centred together
    auto *repository = static_cast<BomPillButton *>(dialog->repositoryButton());
    auto *notices = static_cast<BomPillButton *>(dialog->noticesButton());
    QCOMPARE(repository->geometry().top(), 258);
    QCOMPARE(notices->y(), repository->y());
    for (BomPillButton *pill : { repository, notices }) {
        QCOMPARE(pill->height(), 32);
        const QFontMetricsF metrics(BomTheme::font(pill, 13, 600, -0.005));
        QCOMPARE(pill->width(), qCeil(metrics.horizontalAdvance(pill->text()) + 30));
    }
    QCOMPARE(notices->x() - repository->geometry().right() - 1, 10);
    const qreal middle = (repository->x() + notices->geometry().right() + 1) / 2.0;
    QVERIFY(qAbs(middle - 180) <= 0.5);

    // The credits: small, a line every 18 (the last baseline, 26 above the bottom, is checked in
    // textSitsOnItsBaselines), the first credit muted and the license line faint
    const QList<QLabel *> credits = dialog->creditLabels();
    QVERIFY(credits.size() >= 2);
    for (int i = 0; i < credits.size(); ++i) {
        QLabel *line = credits.at(i);
        QCOMPARE(line->font().pointSizeF(), 12.0);
        QCOMPARE(line->geometry().left(), 24);
        QCOMPARE(line->geometry().width(), 312);
        if (i > 0)
            QCOMPARE(line->y() - credits.at(i - 1)->y(), 18);
        QCOMPARE(line->palette().color(QPalette::WindowText),
                 line->property("creditParagraph").toInt() == 0 ? BomTheme::palette().muted
                                                                : BomTheme::palette().faint);
    }
    QCOMPARE(credits.last()->palette().color(QPalette::WindowText), BomTheme::palette().faint);
    QCOMPARE(credits.first()->palette().color(QPalette::WindowText), BomTheme::palette().muted);
    QCOMPARE(version->palette().color(QPalette::WindowText), BomTheme::palette().muted);

    // Nothing is cut off or on top of anything else
    const QStringList problems = clipped(dialog);
    QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QStringLiteral("; "))));
}

void AboutTests::inkIsCentred()
{
    // What shows, not only the boxes: the flower with its shadow, the wordmark's letters, the
    // version and each line of the credits are centred in the window, each pill's words in it
    auto dialog = makeDialog(UpdateChecker::State::Checked, UpdateChecker::currentVersion());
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
    // bottom, whatever font the words need: each shows exactly where the same words drawn straight
    // on that baseline do
    QFETCH(bool, hangul);
    HangulTranslator translator;
    if (hangul)
        QCoreApplication::installTranslator(&translator);
    auto dialog = makeDialog();
    if (hangul)
        QCoreApplication::removeTranslator(&translator);
    QCOMPARE(dialog->versionText().startsWith(QStringLiteral("\uBC84\uC804")), hangul);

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
    const QString version = shownVersion();
    // A null reply stands for no check that has come back
    QTest::newRow("not checked") << QByteArray() << QStringLiteral("Version %1").arg(version)
                                 << false;
    QTest::newRow("up to date") << QByteArray(
            R"({"tag_name":"v)" QV_VERSION_STRING
            R"("})") << QStringLiteral("Version %1 \u00B7 You're up to date").arg(version)
                                << false;
    QTest::newRow("newer")
            << QByteArray(R"({"tag_name":"v99.10"})")
            << QStringLiteral("Version %1 \u00B7 Version 99.10 is available").arg(version) << true;
    QTest::newRow("failed") << QByteArray(
            "<html>") << QStringLiteral("Version %1 \u00B7 Couldn't check for updates").arg(version)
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

    // What a real checker makes of GitHub's answer, handed to the window as QVApplication does
    TestUpdateChecker checker;
    if (!reply.isNull()) {
        FakeReply fake(reply);
        checker.readReply(&fake);
    }
    auto dialog = makeDialog();
    QCOMPARE(dialog->versionText(), versionAlone());
    dialog->setUpdateState(checker.getState(), checker.getLatestVersion());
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
        QCOMPARE(QVAboutDialog::releasesUrl(),
                 QUrl("https://github.com/dartworklabs/bom/releases/latest"));
    }
#endif
}

void AboutTests::nightlyNamesItsBuild()
{
#ifndef NIGHTLY
    QSKIP("Only for the nightly build of these tests (AboutNightlyTests)");
#else
    auto dialog = makeDialog();
    QCOMPARE(dialog->versionText(), QStringLiteral("Version " QV_VERSION_STRING " (" NIGHTLY ")"));
#  ifndef QV_DISABLE_ONLINE_VERSION_CHECK
    dialog->setUpdateState(UpdateChecker::State::Checked, UpdateChecker::currentVersion());
    QCOMPARE(
            dialog->versionText(),
            QStringLiteral("Version " QV_VERSION_STRING " (" NIGHTLY ") \u00B7 You're up to date"));
#  endif
#endif
}

void AboutTests::disabledCheckShowsOnlyVersion()
{
#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
    QSKIP("Only for builds with -DQV_DISABLE_ONLINE_VERSION_CHECK=ON");
#else
    // Whatever it is told
    for (const UpdateChecker::State state :
         { UpdateChecker::State::NotChecked, UpdateChecker::State::Failed,
           UpdateChecker::State::Checked }) {
        auto dialog = makeDialog(state, QVersionNumber(99, 0));
        QCOMPARE(dialog->versionText(), versionAlone());
        QVERIFY(!dialog->versionLabel()->text().contains(QStringLiteral("<a ")));
    }
    // And the app never asks
    qvApp->openAboutDialog();
    QVAboutDialog *about = openedAbout();
    QVERIFY(about);
    QCOMPARE(about->versionText(), versionAlone());
#endif
}

void AboutTests::knownFailureShowsAtOnce()
{
#ifdef QV_DISABLE_ONLINE_VERSION_CHECK
    QSKIP("This build has no update check");
#else
    // The app's own checker, whose requests go to a closed port (see main()) and so fail
    const UpdateChecker &checker = qvApp->getUpdateChecker();
    QCOMPARE(checker.getState(), UpdateChecker::State::NotChecked);

    // Nothing known yet: the version alone while the window asks
    qvApp->openAboutDialog();
    QPointer<QVAboutDialog> about = openedAbout();
    QVERIFY(about);
    QVERIFY(checker.isChecking());
    QCOMPARE(about->versionText(), versionAlone());
    QTRY_COMPARE_WITH_TIMEOUT(checker.getState(), UpdateChecker::State::Failed, 20000);
    QVERIFY(!checker.isChecking());
    const QString failed = versionAlone() + QStringLiteral(" \u00B7 Couldn't check for updates");
    QCOMPARE(about->versionText(), failed);
    about->close();
    QTRY_VERIFY(!about);

    // Opened again, the failure shows at once and stays while the window asks once more
    qvApp->openAboutDialog();
    about = openedAbout();
    QVERIFY(about);
    QCOMPARE(about->versionText(), failed);
    QVERIFY(checker.isChecking());
    QTRY_VERIFY_WITH_TIMEOUT(!checker.isChecking(), 20000);
    QCOMPARE(checker.getState(), UpdateChecker::State::Failed);
    QCOMPARE(about->versionText(), failed);
    about->close();
#endif
}

void AboutTests::pillsOpenTheirTargets()
{
    auto dialog = makeDialog(UpdateChecker::State::Checked, UpdateChecker::currentVersion());
    dialog->show();
    dialog->activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(dialog));

    QAbstractButton *repository = dialog->repositoryButton();
    QCOMPARE(repository->text(), QStringLiteral("GitHub"));
    QTest::mouseClick(repository, Qt::LeftButton, {}, repository->rect().center());
    QCOMPARE(urlSpy.urls, QList<QUrl>{ QUrl("https://github.com/dartworklabs/bom") });

    // The notices open in a window of their own, without going online, on top of the About
    // window, which waits until they close
    QAbstractButton *noticesPill = dialog->noticesButton();
    QCOMPARE(noticesPill->text(), QStringLiteral("Open Source Notices"));
    QVERIFY(!dialog->noticesWindow());
    QTest::mouseClick(noticesPill, Qt::LeftButton, {}, noticesPill->rect().center());
    QPointer<QDialog> notices = dialog->noticesWindow();
    QVERIFY(notices);
    QVERIFY(notices->isVisible());
    QCOMPARE(notices->windowTitle(), QStringLiteral("Open Source Notices"));
    QCOMPARE(QApplication::activeModalWidget(), notices.data());
    QTRY_COMPARE(QGuiApplication::focusWindow(), notices->windowHandle());
    QCOMPARE(urlSpy.urls.size(), 1);

    // Closed from the keyboard, the About window is in charge again and opens them anew
    QTest::keyClick(notices.data(), Qt::Key_Escape);
    QTRY_VERIFY(!notices || !notices->isVisible());
    QCOMPARE(QApplication::activeModalWidget(), dialog.data());
    dialog->activateWindow();
    QTRY_COMPARE(QGuiApplication::focusWindow(), dialog->windowHandle());
    QTest::mouseClick(noticesPill, Qt::LeftButton, {}, noticesPill->rect().center());
    QTRY_VERIFY(dialog->noticesWindow() && dialog->noticesWindow()->isVisible());
    dialog->noticesWindow()->close();
}

void AboutTests::keyboardReachesEverything()
{
    if (QGuiApplication::styleHints()->tabFocusBehavior() != Qt::TabFocusAllControls)
        QSKIP("Tab reaches buttons only when the system lets it");

    auto dialog = makeDialog(UpdateChecker::State::Checked, QVersionNumber(99, 0));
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
    auto upToDate = makeDialog(UpdateChecker::State::Checked, UpdateChecker::currentVersion());
    upToDate->show();
    upToDate->activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(upToDate));
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
    QVERIFY(upToDate->repositoryButton()->hasFocus());
}

void AboutTests::themeSwitchKeepsTheLink()
{
#ifdef QV_DISABLE_ONLINE_VERSION_CHECK
    QSKIP("This build has no update check, so no link");
#else
    if (QGuiApplication::styleHints()->tabFocusBehavior() != Qt::TabFocusAllControls)
        QSKIP("Tab reaches the link only when the system lets it");

    // Someone on the release link with the keyboard stays on it when the appearance changes
    auto dialog = makeDialog(UpdateChecker::State::Checked, QVersionNumber(99, 0));
    dialog->show();
    dialog->activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(dialog));
    QLabel *version = dialog->versionLabel();
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
    QCOMPARE(QApplication::focusWidget(), version);
    QTest::keyClick(version, Qt::Key_Return);
    QCOMPARE(urlSpy.urls.size(), 1);

    setOption("appearance", 2);
    QTRY_VERIFY(version->text().contains(BomTheme::paletteFor(true).ink.name()));
    QCOMPARE(QApplication::focusWidget(), version);
    QTest::keyClick(version, Qt::Key_Return);
    QCOMPARE(urlSpy.urls.size(), 2);
    QCOMPARE(urlSpy.urls.last(), QVAboutDialog::releasesUrl());
#endif
}

void AboutTests::closesFromKeyboard()
{
    // Escape and Command-W (Ctrl+W) close the About window and the notices window
    for (const QKeySequence &keys :
         { QKeySequence(Qt::Key_Escape), QKeySequence(QKeySequence::Close) }) {
        auto dialog = makeDialog();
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
        QTRY_COMPARE(QGuiApplication::focusWindow(), dialog->windowHandle());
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
    auto dialog = makeDialog();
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

void AboutTests::noticesListWhatIsBundled_data()
{
    QTest::addColumn<QString>("profile");
    QTest::addColumn<QString>("bundle");
    QTest::addColumn<QString>("kdeVersion");
    QTest::addColumn<QString>("otherKdeVersion");
    QTest::addColumn<QString>("frameworkVersion");
    QTest::addColumn<QString>("jpegVersion");
    QTest::newRow("release") << "qt6" << "macos-bundle-files.txt" << "6.14.0" << "5.116"
                             << "A" << "3.1.0";
    QTest::newRow("legacy") << "qt5" << "macos-legacy-bundle-files.txt" << "5.116.0" << "6.14"
                            << "5" << "2.0.5";
}

void AboutTests::noticesListWhatIsBundled()
{
    QFETCH(QString, profile);
    QFETCH(QString, bundle);
    QFETCH(QString, kdeVersion);
    QFETCH(QString, otherKdeVersion);
    QFETCH(QString, frameworkVersion);
    QFETCH(QString, jpegVersion);

    // Each macOS build has notices of its own; this app shows the ones of the Qt it was built with
    // (on another system, the notices of a build Bom doesn't release: noticesOutsideMacOS)
    QVERIFY(BomNotices::profiles().contains(profile));
#ifdef Q_OS_MACOS
    QCOMPARE(BomNotices::currentProfile(), QT_VERSION_MAJOR == 5 ? "qt5" : "qt6");
#else
    QCOMPARE(BomNotices::currentProfile(), QStringLiteral("other"));
#endif
    const BomNotices::Notices notices = BomNotices::load(profile);
    QCOMPARE(notices.profile.id, profile);
    QVERIFY(notices.groups.size() >= 4);

    // Every library and plugin the build's app carries (as CI built it) is listed by exactly one
    // component, and the notices list nothing it doesn't carry. The packaging script checks the
    // same against each app it signs (dist/scripts/check-notices.py, which CheckNoticesTests
    // tests).
    const QStringList files = bundleList(bundle);
    QVERIFY(files.size() >= 40);
    const QMap<QString, QStringList> listed = owners(notices);
    for (const QString &file : files) {
        QVERIFY2(listed.value(file).size() == 1,
                 qPrintable(file + QStringLiteral(" is listed by: ")
                            + listed.value(file).join(QStringLiteral(", "))));
    }
    for (auto it = listed.begin(); it != listed.end(); ++it)
        QVERIFY2(files.contains(it.key()), qPrintable(it.key() + " is not in the app"));
    // A library compiled into a plugin is inside one the build carries
    QStringList names;
    for (const BomNotices::Group &group : notices.groups) {
        for (const BomNotices::Component &component : group.components) {
            names.append(component.name);
            for (const QString &stem : component.inside) {
                bool carried = false;
                for (const QString &file : files)
                    carried = carried || file == stem || file.startsWith(stem + QLatin1Char('.'));
                QVERIFY2(carried, qPrintable(component.name + " is inside " + stem));
            }
        }
    }

    // Each Qt module the app links is listed, as the build's framework has it
    for (const char *module :
         { "QtCore", "QtGui", "QtWidgets", "QtSvg", "QtNetwork", "QtDBus", "QtPrintSupport" }) {
        QVERIFY2(listed.contains(QStringLiteral("Frameworks/%1.framework/Versions/%2/%1")
                                         .arg(QLatin1String(module), frameworkVersion)),
                 module);
    }
    // And the third-party code inside them that the reviews found, among the rest
    for (const char *name :
         { "FreeType", "HarfBuzz", "libpng", "libjpeg-turbo", "libtiff", "libwebp", "PCRE2",
           "KImageFormats", "KArchive", "libheif", "libde265", "x265", "LibRaw", "libjxl",
           "libavif", "libaom", "OpenEXR", "QtApng", "Comfortaa" }) {
        QVERIFY2(names.contains(QLatin1String(name)), name);
    }

    // At the build's own versions, with sources at them: KDE's libraries and Qt's JPEG
    for (const char *name : { "KImageFormats", "KArchive" }) {
        const BomNotices::Component kde = component(notices, QLatin1String(name));
        QCOMPARE(kde.version, kdeVersion);
        QVERIFY2(kde.source.endsWith(QStringLiteral("-%1.tar.xz").arg(kdeVersion)),
                 qPrintable(kde.source));
    }
    QCOMPARE(component(notices, QStringLiteral("libjpeg-turbo")).version, jpegVersion);
    for (const BomNotices::Group &group : notices.groups) {
        for (const BomNotices::Component &component : group.components) {
            QVERIFY2(!component.version.startsWith(otherKdeVersion)
                             && !component.source.contains(otherKdeVersion),
                     qPrintable(component.name + " " + component.version));
        }
    }

    // The plugin archives the build is made with, as pinned in the one place they are
    // (dist/notices-upstream.json): the release, each archive's name and SHA-256. The downloader
    // reads them from there and has no address or checksum of its own (CheckNoticesTests holds
    // the downloader to how it builds the address it downloads).
    const QJsonObject plugins = upstreamPins().value(QLatin1String("plugins")).toObject();
    const QString pinnedRelease = plugins.value(QLatin1String("release")).toString();
    const QJsonObject pinnedArchives = plugins.value(QLatin1String("archives")).toObject();
    QVERIFY(pinnedRelease.startsWith(QStringLiteral("https://")));
    QVERIFY(pinnedRelease.endsWith(QLatin1Char('/')));
    QFile downloader(QStringLiteral(QV_TESTS_DATA_DIR "/../../dist/scripts/download-plugins.ps1"));
    QVERIFY(downloader.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString script = QString::fromUtf8(downloader.readAll());
    QVERIFY(script.contains(QStringLiteral("notices-upstream.json")));
    QVERIFY(script.contains(QStringLiteral("$downloadUrl = \"$release$artifactName\"")));
    QVERIFY(!script.contains(QStringLiteral("https://")));
    static const QRegularExpression anySha256(QStringLiteral("[0-9a-f]{64}"));
    QVERIFY(!anySha256.match(script).hasMatch());
    QCOMPARE(notices.profile.plugins.size(), 2);
    QCOMPARE(notices.profile.qt,
             upstreamPins()
                     .value(QLatin1String("builds"))
                     .toObject()
                     .value(profile)
                     .toObject()
                     .value(QLatin1String("qt"))
                     .toString());
    static const QRegularExpression sha256(QStringLiteral("^[0-9a-f]{64}$"));
    for (const BomNotices::Archive &archive : notices.profile.plugins) {
        QVERIFY2(sha256.match(archive.sha256).hasMatch(), qPrintable(archive.name));
        QCOMPARE(pinnedArchives.value(archive.name).toString(), archive.sha256);
        QVERIFY(notices.profile.sourceNote.contains(pinnedRelease + archive.name));
        QVERIFY(notices.profile.sourceNote.contains(archive.sha256));
    }
    // And how to replace its libraries, x265's source with them, naming the app as it is (this
    // test runs from no bundle, so as the release's)
    const QString template_ = notices.profile.replacing.join(QLatin1Char(' '));
    QCOMPARE(notices.appBundle, QStringLiteral("Bom.app"));
    QVERIFY(!template_.contains(QStringLiteral("Bom.app")));
    const QString replacing = BomNotices::withAppBundle(template_, notices.appBundle);
    QVERIFY(replacing.contains(QStringLiteral("`codesign --force --deep --sign - ./Bom.app`")));
    QVERIFY(replacing.contains(QStringLiteral("Bom.app/Contents/Frameworks")));
    QVERIFY(!replacing.contains(QLatin1Char('{')));
    QVERIFY(replacing.contains(
            QStringLiteral("https://bitbucket.org/multicoreware/x265_git/get/4.1.tar.gz")));
    QVERIFY(replacing.contains(
            QStringLiteral("8f54ef5453e7e76ff01e15988bf243e7247c5eb5/ports/x265")));

    // Bom carries no font file (the Material Icons font went with the new settings, and its
    // entry with it; a font added later needs one), and no Comfortaa, only the wordmark drawn
    // from it
    QVERIFY(!names.contains(QStringLiteral("Material Icons Outlined")));
    QDirIterator resources(QStringLiteral(":/"), QDirIterator::Subdirectories);
    while (resources.hasNext()) {
        const QString path = resources.next();
        QVERIFY2(!path.endsWith(QStringLiteral(".otf"), Qt::CaseInsensitive)
                         && !path.endsWith(QStringLiteral(".ttf"), Qt::CaseInsensitive),
                 qPrintable(path));
        QVERIFY2(!path.contains(QStringLiteral("Comfortaa"), Qt::CaseInsensitive)
                         || path.startsWith(QStringLiteral(":/notices/")),
                 qPrintable(path));
    }
}

void AboutTests::noticesTextsAreComplete()
{
    // The upstream facts, pinned in one place apart from the notices
    const QJsonObject upstream = upstreamPins();
    const QJsonObject pinnedSources = upstream.value(QLatin1String("sources")).toObject();
    const QJsonObject pinnedTexts = upstream.value(QLatin1String("texts")).toObject();
    const QJsonObject builds = upstream.value(QLatin1String("builds")).toObject();
    QVERIFY(pinnedSources.size() >= 10);
    QVERIFY(pinnedTexts.size() >= 90);

    // In each build's notices, every component has the texts of the licenses it is used under
    // (a public domain part asks for none), and its source and version are the pinned ones
    QSet<QString> used;
    QMap<QString, BomNotices::Text> texts;
    for (const QString &profile : BomNotices::profiles()) {
        const BomNotices::Notices notices = BomNotices::load(profile);
        const QJsonObject facts = builds.value(profile).toObject();
        QCOMPARE(facts.isEmpty(), !notices.profile.inventory);
        for (const BomNotices::Group &group : notices.groups) {
            for (const BomNotices::Component &component : group.components) {
                const QString name = profile + QLatin1Char(' ') + component.name;
                QVERIFY2(!component.license.isEmpty(), qPrintable(name));
                QSet<QString> needed = licenseIds(
                        component.usedUnder.isEmpty() ? component.license : component.usedUnder);
                needed.remove(QStringLiteral("LicenseRef-Public-Domain"));
                QSet<QString> given;
                for (const QString &id : component.texts) {
                    QVERIFY2(notices.texts.contains(id), qPrintable(name + " " + id));
                    const QStringList spdx = notices.texts.value(id).spdx;
                    for (const QString &license : spdx)
                        given.insert(license);
                    used.insert(id);
                }
                const QSet<QString> &neededIds = needed;
                for (const QString &license : neededIds) {
                    QVERIFY2(given.contains(license),
                             qPrintable(name + " has no text of " + license));
                }
                const QJsonObject pin = pinnedSources.value(component.name).toObject();
                if (!component.source.isEmpty()) {
                    QVERIFY2(pin.contains(QLatin1String("url")),
                             qPrintable(name + " has a source nothing pins"));
                    const QString version =
                            pinned(pin.value(QLatin1String("version")).toString(), facts);
                    QCOMPARE(component.version, version);
                    QCOMPARE(component.source,
                             pinned(pin.value(QLatin1String("url")).toString(), facts, version));
                }
                // Bom and each component under the GPL or LGPL give the exact source (qView's
                // is Bom's)
                bool copyleft = false;
                const QSet<QString> usedUnder = licenseIds(
                        component.usedUnder.isEmpty() ? component.license : component.usedUnder);
                for (const QString &license : usedUnder)
                    copyleft = copyleft || license.startsWith(QStringLiteral("GPL"))
                            || license.startsWith(QStringLiteral("LGPL"));
                if (copyleft && component.source.isEmpty()) {
                    QVERIFY2(pin.contains(QLatin1String("partOf")),
                             qPrintable(name + " gives no source"));
                }
            }
        }
        for (const BomNotices::Text &text : notices.texts)
            texts.insert(text.id, text);
    }

    // Every text the app carries is, byte for byte, the upstream file pinned for it, and says it
    // is from where the pin says; no text is left over. (CheckNoticesTests checks each text is
    // the whole license it says it is.)
    QCOMPARE(texts.size(), used.size());
    QCOMPARE(pinnedTexts.size(), texts.size());
    const QMap<QString, BomNotices::Text> &allTexts = texts;
    for (const BomNotices::Text &text : allTexts) {
        const QJsonObject pin = pinnedTexts.value(text.file).toObject();
        QVERIFY2(!pin.isEmpty(), qPrintable(text.file + " has no pin"));
        QFile file(QStringLiteral(":/notices/licenses/") + text.file);
        QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(text.file));
        QVERIFY2(QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256).toHex()
                         == pin.value(QLatin1String("sha256")).toString().toLatin1(),
                 qPrintable(text.file + " is not the upstream file pinned for it"));
        QCOMPARE(text.from.value(0), pinned(pin.value(QLatin1String("url")).toString()));
        QVERIFY2(!BomNotices::textContent(text).trimmed().isEmpty(), qPrintable(text.file));
        QVERIFY2(!text.from.isEmpty(), qPrintable(text.id));
        for (const QString &from : text.from) {
            QVERIFY2(from.startsWith(QStringLiteral("https://"))
                             && !from.contains(QStringLiteral("/master/"))
                             && !from.contains(QStringLiteral("/main/")),
                     qPrintable(text.id + " " + from));
        }
    }
    QDir licenses(QStringLiteral(":/notices/licenses"));
    for (const QString &file : licenses.entryList(QDir::Files)) {
        bool named = false;
        for (const BomNotices::Text &text : allTexts)
            named = named || text.file == file;
        QVERIFY2(named, qPrintable(file));
    }
    const QStringList licenseFiles = licenses.entryList(QDir::Files);
    QCOMPARE(licenseFiles.size(), texts.size());

    // The copyleft licenses' own texts, whole
    const auto text = [&](const char *id) {
        return BomNotices::textContent(texts.value(QLatin1String(id)));
    };
    QVERIFY(text("GPL-3.0").contains(QStringLiteral("Version 3, 29 June 2007")));
    QVERIFY(text("GPL-2.0").contains(QStringLiteral("Version 2, June 1991")));
    QVERIFY(text("LGPL-3.0").contains(QStringLiteral("GNU LESSER GENERAL PUBLIC LICENSE")));
    QVERIFY(text("LGPL-2.1").contains(QStringLiteral("Version 2.1, February 1999")));
    QVERIFY(text("LGPL-2.0").contains(QStringLiteral("GNU LIBRARY GENERAL PUBLIC LICENSE")));
    QVERIFY(text("x265-COPYING").contains(QStringLiteral("GNU GENERAL PUBLIC LICENSE")));

    // The licenses as upstream grants them: libheif and libde265 under the LGPL, version 3 or
    // later, x265 under the GPL, version 2 or later
    const BomNotices::Notices release = BomNotices::load(QStringLiteral("qt6"));
    QCOMPARE(component(release, QStringLiteral("libheif")).license,
             QStringLiteral("LGPL-3.0-or-later"));
    QCOMPARE(component(release, QStringLiteral("libde265")).license,
             QStringLiteral("LGPL-3.0-or-later"));
    QCOMPARE(component(release, QStringLiteral("x265")).license,
             QStringLiteral("GPL-2.0-or-later"));
    // Qt 6.8.3's JPEG code: the version of its source, why the library says 3.0.3, the IJG's
    // attribution and Qt's copyright file for it
    const BomNotices::Component jpeg = component(release, QStringLiteral("libjpeg-turbo"));
    QCOMPARE(jpeg.version, QStringLiteral("3.1.0"));
    QVERIFY(jpeg.note.contains(QStringLiteral("3.0.3")));
    QVERIFY(jpeg.about.contains(QStringLiteral(
            "This software is based in part on the work of the Independent JPEG Group.")));
    QVERIFY(jpeg.texts.contains(QStringLiteral("qt-libjpeg-copyright")));

    // Bom's own source at this version's tag, Qt's at the version it runs on
    const BomNotices::Notices notices = BomNotices::load();
    QStringList sources;
    for (const BomNotices::Group &group : notices.groups) {
        for (const BomNotices::Component &component : group.components)
            sources.append(component.source);
    }
    QVERIFY(sources.contains(
            QStringLiteral("https://github.com/dartworklabs/bom/tree/v" QV_VERSION_STRING)));
    const QString qt = QString::fromLatin1(qVersion());
    bool qtSource = false;
    const QStringList &allSources = sources;
    for (const QString &source : allSources)
        qtSource =
                qtSource || source.endsWith(QStringLiteral("qt-everywhere-src-%1.tar.xz").arg(qt));
    QVERIFY(qtSource);
}

void AboutTests::noticesOutsideMacOS()
{
    // Bom releases only the macOS builds. A build for another system shows Bom's own notice, the
    // credit to qView, Qt's (and the wordmark's, drawn in Bom itself), and says where the macOS
    // builds' lists are; no macOS list of files, archives or instructions as its own.
    const BomNotices::Notices notices = BomNotices::load(QStringLiteral("other"));
    QVERIFY(!notices.profile.inventory);
    QVERIFY(notices.profile.plugins.isEmpty());
    QVERIFY(notices.profile.replacing.isEmpty());
    QStringList names;
    for (const BomNotices::Group &group : notices.groups) {
        for (const BomNotices::Component &component : group.components)
            names.append(component.name);
    }
    QCOMPARE(names, QStringList({ "Bom", "qView", "Qt", "Comfortaa" }));
    const BomNotices::Component qt = component(notices, QStringLiteral("Qt"));
    QCOMPARE(qt.license, QStringLiteral("LGPL-3.0-only"));
    QVERIFY(qt.texts.contains(QStringLiteral("LGPL-3.0")));
    QVERIFY(qt.source.endsWith(
            QStringLiteral("qt-everywhere-src-%1.tar.xz").arg(QString::fromLatin1(qVersion()))));
    QVERIFY(!qt.about.contains(QStringLiteral("Frameworks")));
    QCOMPARE(component(notices, QStringLiteral("Bom")).license, QStringLiteral("GPL-3.0-only"));
    QVERIFY(!component(notices, QStringLiteral("qView")).copyright.isEmpty());

    const QString intro = notices.intro.join(QLatin1Char(' '));
    QVERIFY(intro.contains(QStringLiteral("released for macOS only")));
    QVERIFY(!intro.contains(QStringLiteral("Frameworks")));
    QVERIFY(notices.profile.sourceNote.contains(QStringLiteral(
            "https://github.com/dartworklabs/bom/tree/v" QV_VERSION_STRING "/resources/notices")));

    // Its window: Bom's source, Qt's, and nothing of the macOS builds
    BomNoticesWindow window(nullptr, QStringLiteral("other"));
    const QString page = window.textBrowser()->document()->toPlainText();
    for (const char *word : { "Replacing the bundled libraries", "kimageformats", "KArchive",
                              "Bom.app", "SHA-256", "x265" }) {
        QVERIFY2(!page.contains(QLatin1String(word), Qt::CaseInsensitive), word);
    }
    QVERIFY(page.contains(QStringLiteral("released for macOS only")));
}

void AboutTests::noticesNameTheAppAsItIs()
{
    // The bundle's own name: a nightly's is named after its build
    QCOMPARE(BomNotices::appBundleName(QStringLiteral("/Applications/Bom.app/Contents/MacOS")),
             QStringLiteral("Bom.app"));
    QCOMPARE(BomNotices::appBundleName(QStringLiteral(
                     "/Users/me/Downloads/Bom-nightly-2026-12-03.1.app/Contents/MacOS")),
             QStringLiteral("Bom-nightly-2026-12-03.1.app"));
    QCOMPARE(BomNotices::appBundleName(
                     QStringLiteral("/Volumes/Bom 1.0/Bom copy.app/Contents/MacOS")),
             QStringLiteral("Bom copy.app"));
    // Not in a bundle (as this test): the release's name
    QCOMPARE(BomNotices::appBundleName(QStringLiteral("/build/tests")), QStringLiteral("Bom.app"));
    QCOMPARE(BomNotices::appBundleName(QStringLiteral("/build/Contents/MacOS")),
             QStringLiteral("Bom.app"));

    // In the command, as one word for the shell
    QCOMPARE(BomNotices::shellWord(QStringLiteral("Bom-nightly-2026-12-03.1.app")),
             QStringLiteral("Bom-nightly-2026-12-03.1.app"));
    QCOMPARE(BomNotices::shellWord(QStringLiteral("Bom copy.app")),
             QStringLiteral("'Bom copy.app'"));
    QCOMPARE(BomNotices::shellWord(QStringLiteral("Someone's Bom.app")),
             QStringLiteral("'Someone'\\''s Bom.app'"));
    // As the command's path: ./ first, so a name that starts with "-" is no option
    QCOMPARE(BomNotices::bundleArgument(QStringLiteral("Bom.app")), QStringLiteral("./Bom.app"));
    QCOMPARE(BomNotices::bundleArgument(QStringLiteral("-renamed.app")),
             QStringLiteral("./-renamed.app"));
    QCOMPARE(BomNotices::bundleArgument(QStringLiteral("Bom`1`.app")),
             QStringLiteral("'./Bom`1`.app'"));

    // In the window, whatever the name's characters: the command on its own line, whole, as
    // text (a backtick doesn't end it, a token in the name isn't filled in again), and the name in
    // the words as text, not a link. The plain-text helper fills the tokens the same way.
    const QStringList oddNames = { QStringLiteral("-Bom`s [odd](x.invalid).app"),
                                   QStringLiteral("-Bom`{appBundle}.app"),
                                   QStringLiteral("-Bom`{appBundleArgument}.app") };
    for (const QString &odd : oddNames) {
        const QString argument = QStringLiteral("'./") + odd + QLatin1Char('\'');
        QCOMPARE(BomNotices::bundleArgument(odd), argument);
        QCOMPARE(BomNotices::withAppBundle(
                         QStringLiteral("{appBundle}/Contents: `codesign - {appBundleArgument}`"),
                         odd),
                 odd + QStringLiteral("/Contents: `codesign - ") + argument + QLatin1Char('`'));

        BomNoticesWindow window(nullptr, QStringLiteral("qt6"),
                                QStringLiteral("/Volumes/x/") + odd
                                        + QStringLiteral("/Contents/MacOS"));
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QTextDocument *document = window.textBrowser()->document();
        const QTextBlock command = document->find(QStringLiteral("codesign --force")).block();
        QVERIFY(command.isValid());
        QCOMPARE(command.text(), QStringLiteral("codesign --force --deep --sign - ") + argument);
        // (laid out as the window shows it, the document lays out the rest of the page lazily)
        document->documentLayout()->blockBoundingRect(command);
        QCOMPARE(command.layout()->lineCount(), 1);
        QVERIFY(QFontInfo(command.begin().fragment().charFormat().font()).fixedPitch());
        const QString page = document->toPlainText();
        QVERIFY2(
                page.contains(QStringLiteral("in ") + odd + QStringLiteral("/Contents/Frameworks")),
                qPrintable(odd));
        QVERIFY2(page.contains(QStringLiteral("from the folder that holds ") + odd
                               + QLatin1Char(':')),
                 qPrintable(odd));
        for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                QVERIFY(!it.fragment().charFormat().anchorHref().contains(
                        QStringLiteral("x.invalid")));
            }
        }
    }
}

void AboutTests::noticesSayWhichQtTheyDescribe()
{
    // The intro names the Qt the build is made with, the source list the Qt this copy runs on.
    // When the two differ (a development build, say with Homebrew's Qt), one line says so.
    BomNotices::Profile release;
    release.qt = QStringLiteral("6.8.3");
    QVERIFY(BomNotices::developmentNote(release, QStringLiteral("6.8.3")).isEmpty());
    const QString note = BomNotices::developmentNote(release, QStringLiteral("6.12.0"));
    QVERIFY(note.contains(QStringLiteral("runs on Qt 6.12.0, not the Qt 6.8.3")));
    QVERIFY(note.contains(QStringLiteral("development build")));
    QVERIFY(note.contains(QStringLiteral("those of Qt 6.12.0")));
    BomNotices::Profile other;
    other.inventory = false;
    QVERIFY(BomNotices::developmentNote(other, QStringLiteral("6.12.0")).isEmpty());

    const QString runtime = QString::fromLatin1(qVersion());
    for (const QString &profile :
         { QStringLiteral("qt6"), QStringLiteral("qt5"), QStringLiteral("other") }) {
        const BomNotices::Notices notices = BomNotices::load(profile);
        const QString expected = BomNotices::developmentNote(notices.profile, runtime);
        QCOMPARE(expected.isEmpty(), !notices.profile.inventory || notices.profile.qt == runtime);
        if (notices.profile.inventory)
            QVERIFY(notices.profile.title.contains(QStringLiteral("Qt ") + notices.profile.qt));
        QCOMPARE(notices.intro.contains(expected), !expected.isEmpty());
        QCOMPARE(component(notices, QStringLiteral("Qt")).version, runtime);
        BomNoticesWindow window(nullptr, profile);
        QCOMPARE(window.textBrowser()->document()->toPlainText().contains(
                         QStringLiteral("development build")),
                 !expected.isEmpty());
    }
}

void AboutTests::noticesFromTheKeyboard()
{
    auto dialog = makeDialog();
    dialog->show();
    QVERIFY(QTest::qWaitForWindowExposed(dialog));
    dialog->noticesButton()->click();
    auto *notices = static_cast<BomNoticesWindow *>(dialog->noticesWindow());
    QVERIFY(notices);
    QTRY_COMPARE(QGuiApplication::focusWindow(), notices->windowHandle());
    QTextBrowser *browser = notices->textBrowser();
    QTRY_VERIFY(browser->hasFocus());

    // The list starts with the window's title, not an English heading of its own
    QVERIFY(browser->document()->toPlainText().startsWith(notices->windowTitle()));

    // Tab picks the first link, Bom's source at this version; Return opens it
    QTest::keyClick(browser, Qt::Key_Tab);
    QCOMPARE(browser->textCursor().charFormat().anchorHref(),
             QStringLiteral("https://github.com/dartworklabs/bom/tree/v" QV_VERSION_STRING));
    QTest::keyClick(browser, Qt::Key_Return);
    QCOMPARE(urlSpy.urls.last(),
             QUrl("https://github.com/dartworklabs/bom/tree/v" QV_VERSION_STRING));

    // Tab on to a license text and Return shows it on its own page
    QString href;
    for (int i = 0; i < 40 && !href.startsWith(QStringLiteral("bom-notice:")); ++i) {
        QTest::keyClick(browser, Qt::Key_Tab);
        href = browser->textCursor().charFormat().anchorHref();
    }
    QVERIFY2(href.startsWith(QStringLiteral("bom-notice:text/")), qPrintable(href));
    const int listScroll = browser->verticalScrollBar()->value();
    QTest::keyClick(browser, Qt::Key_Return);
    const QString id = href.mid(QStringLiteral("bom-notice:text/").size());
    QCOMPARE(notices->shownText(), id);
    const BomNotices::Notices data = BomNotices::load();
    const QString text = BomNotices::textContent(data.texts.value(id)).trimmed();
    QVERIFY(browser->document()->toPlainText().contains(text.left(200)));

    // Escape goes back to the list where it was, then closes the window
    QTest::keyClick(browser, Qt::Key_Escape);
    QVERIFY(notices->shownText().isEmpty());
    QCOMPARE(browser->verticalScrollBar()->value(), listScroll);
    QVERIFY(notices->isVisible());
    QPointer<QDialog> window = notices;
    QTest::keyClick(browser, Qt::Key_Escape);
    QTRY_VERIFY(!window || !window->isVisible());
}

void AboutTests::noticesKeepTheLinkOnThemeChange_data()
{
    QTest::addColumn<QString>("profile");
    QTest::newRow("macOS release") << "qt6";
    QTest::newRow("macOS legacy") << "qt5";
    QTest::newRow("other system") << "other";
}

void AboutTests::noticesKeepTheLinkOnThemeChange()
{
    QFETCH(QString, profile);
    BomNoticesWindow notices(nullptr, profile);
    notices.show();
    notices.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&notices));
    QTextBrowser *browser = notices.textBrowser();
    QTRY_VERIFY(browser->hasFocus());
    const auto picked = [browser] { return browser->textCursor().charFormat().anchorHref(); };

    // On the list: someone on Bom's source with the keyboard stays on it when the appearance
    // changes, and Return opens it
    const QUrl bomSource(
            QStringLiteral("https://github.com/dartworklabs/bom/tree/v" QV_VERSION_STRING));
    QTest::keyClick(browser, Qt::Key_Tab);
    QCOMPARE(picked(), bomSource.toString());
    setOption("appearance", 2);
    QTRY_COMPARE(browser->palette().color(QPalette::Base), QColor("#161616"));
    QVERIFY(browser->hasFocus());
    QCOMPARE(picked(), bomSource.toString());
    QTest::keyClick(browser, Qt::Key_Return);
    QCOMPARE(urlSpy.urls.size(), 1);
    QCOMPARE(urlSpy.urls.last(), bomSource);
    // Tab goes on from there
    QTest::keyClick(browser, Qt::Key_Tab);
    QVERIFY(!picked().isEmpty());
    QVERIFY(picked() != bomSource.toString());

    // On a text's page (Bom's own license, in every build's notices): Tab past the way back to
    // where the text is from, the appearance changes back, Return opens it
    QVERIFY(notices.showText(QStringLiteral("GPL-3.0")));
    QTest::keyClick(browser, Qt::Key_Tab);
    QCOMPARE(picked(), BomNoticesWindow::indexLink());
    QTest::keyClick(browser, Qt::Key_Tab);
    const QString from = picked();
    QCOMPARE(from,
             QStringLiteral("https://github.com/dartworklabs/bom/blob/v" QV_VERSION_STRING
                            "/LICENSE"));
    setOption("appearance", 1);
    QTRY_COMPARE(browser->palette().color(QPalette::Base), QColor("#FFFFFF"));
    QCOMPARE(notices.shownText(), QStringLiteral("GPL-3.0"));
    QTest::keyClick(browser, Qt::Key_Return);
    QCOMPARE(urlSpy.urls.size(), 2);
    QCOMPARE(urlSpy.urls.last(), QUrl(from));

    // And the way back, after one more change
    QTest::keyClick(browser, Qt::Key_Backtab);
    QCOMPARE(picked(), BomNoticesWindow::indexLink());
    setOption("appearance", 2);
    QTRY_COMPARE(browser->palette().color(QPalette::Base), QColor("#161616"));
    QTest::keyClick(browser, Qt::Key_Return);
    QVERIFY(notices.shownText().isEmpty());
}

void AboutTests::noticesWindowFollowsTheme_data()
{
    QTest::addColumn<QString>("profile");
    QTest::addColumn<int>("minimumLinks");
    QTest::addColumn<bool>("replacing");
    QTest::newRow("macOS release") << "qt6" << 50 << true;
    QTest::newRow("macOS legacy") << "qt5" << 50 << true;
    QTest::newRow("other system") << "other" << 5 << false;
}

void AboutTests::noticesWindowFollowsTheme()
{
    QFETCH(QString, profile);
    QFETCH(int, minimumLinks);
    QFETCH(bool, replacing);

    // The About window's notices are this build's
    auto dialog = makeDialog();
    dialog->noticesButton()->click();
    QVERIFY(dialog->noticesWindow());
    QCOMPARE(dialog->noticesWindow()->size(), QSize(600, 600));

    BomNoticesWindow window(nullptr, profile);
    window.setWindowTitle(QStringLiteral("Open Source Notices"));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    BomNoticesWindow *notices = &window;
    QTextBrowser *browser = notices->textBrowser();
    QVERIFY(browser->isReadOnly());
    QCOMPARE(notices->size(), QSize(600, 600));

    // One type scale: the title 17pt, everything else 13pt; links in ink
    const QTextBlock title = browser->document()->begin();
    QCOMPARE(title.begin().fragment().charFormat().font().pointSizeF(), 17.0);
    int links = 0;
    for (QTextBlock block = title.next(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextCharFormat format = it.fragment().charFormat();
            QCOMPARE(format.font().pointSizeF(), 13.0);
            if (format.isAnchor()) {
                ++links;
                QCOMPARE(format.foreground().color(), BomTheme::palette().ink);
            }
        }
    }
    QVERIFY2(links > minimumLinks, qPrintable(QString::number(links)));

    // In the macOS builds, the command that signs the app again is on a line of its own, whole,
    // in the fixed-width font, its path the app's (here, run from no bundle, Bom.app's)
    const QTextBlock command =
            browser->document()->find(QStringLiteral("codesign --force")).block();
    QCOMPARE(command.isValid(), replacing);
    if (replacing) {
        QCOMPARE(command.text(), QStringLiteral("codesign --force --deep --sign - ./Bom.app"));
        browser->document()->documentLayout()->blockBoundingRect(command);
        QCOMPARE(command.layout()->lineCount(), 1);
        const QFont commandFont = command.begin().fragment().charFormat().font();
        QVERIFY2(QFontInfo(commandFont).fixedPitch(), qPrintable(QFontInfo(commandFont).family()));
    }

    QImage image = renderTwice(notices);
    QCOMPARE(colorAt(image, QPointF(4, notices->height() - 4)), QColor("#FFFFFF"));

    // A text page keeps the fixed-width text at 11pt
    QVERIFY(notices->showText(QStringLiteral("LGPL-3.0")));
    bool fixed = false;
    for (QTextBlock block = browser->document()->begin(); block.isValid(); block = block.next()) {
        const QTextCharFormat format = block.begin().fragment().charFormat();
        fixed = fixed
                || (format.font().pointSizeF() == 11.0 && QFontInfo(format.font()).fixedPitch());
    }
    QVERIFY(fixed);

    setOption("appearance", 2);
    QTRY_COMPARE(browser->palette().color(QPalette::Base), QColor("#161616"));
    QCOMPARE(notices->shownText(), QStringLiteral("LGPL-3.0"));
    image = renderTwice(notices);
    QCOMPARE(colorAt(image, QPointF(4, notices->height() - 4)), QColor("#161616"));
    notices->showIndex();
    for (QTextBlock block = browser->document()->begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            if (it.fragment().charFormat().isAnchor())
                QCOMPARE(it.fragment().charFormat().foreground().color(), QColor("#F2F2F0"));
        }
    }
}

void AboutTests::themeSwitchRepaints()
{
    auto dialog = makeDialog();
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
    // The first credit muted, the license line faint
    for (QLabel *line : dialog->creditLabels()) {
        const bool first = line->property("creditParagraph").toInt() == 0;
        QCOMPARE(line->palette().color(QPalette::WindowText),
                 first ? QColor("#9A9A96") : QColor("#6B6B68"));
    }

    // And back
    setOption("appearance", 1);
    QTRY_COMPARE(colorAt(renderTwice(dialog), canvasPoint), QColor("#FFFFFF"));
}

void AboutTests::creditsBreakBetweenSentences()
{
    auto dialog = makeDialog();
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

    // The first credit muted, the license line under it faint, as the approved design draws them
    int firstLines = 0;
    for (QLabel *line : dialog->creditLabels()) {
        const bool inFirst = line->property("creditParagraph").toInt() == 0;
        firstLines += inFirst ? 1 : 0;
        QCOMPARE(line->palette().color(QPalette::WindowText),
                 inFirst ? QColor("#858582") : QColor("#A6A6A3"));
    }
    QCOMPARE(lines.mid(0, firstLines).join(QLatin1Char(' ')), first);

    // The first credit takes at most two lines at 72 DPI, as on macOS (at 12pt it is wider than
    // the window, so not one), and three at 96; when it needs two it breaks after its first
    // sentence if that costs no line. A credit that needs more than one line breaks into lines of
    // about the same length, so no word is left alone on a line.
    const QFontMetricsF metrics(dialog->creditLabels().first()->font(),
                                dialog->creditLabels().first());
    const QString firstSentence = QStringLiteral("Based on qView by jurplel and contributors.");
    QVERIFY2(firstLines <= (atDesignDpi() ? 2 : 3), qPrintable(lines.join(QLatin1Char('|'))));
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
    auto dialog = makeDialog(UpdateChecker::State::Checked, QVersionNumber(99, 0));
    QCoreApplication::removeTranslator(&translator);

    // Everything shows whole, in a window as wide as ever and only as much taller as the words
    // need, with the credits 24 below the pills
    const QStringList problems = clipped(dialog);
    QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QStringLiteral("; "))));
    QVERIFY(dialog->height() > 430);
    QVERIFY(qMax(dialog->repositoryButton()->geometry().bottom(),
                 dialog->noticesButton()->geometry().bottom())
                    + 24
            < dialog->creditLabels().first()->y());

    // The language changing while it is open lays it out again, and back
    auto english = makeDialog(UpdateChecker::State::Checked, UpdateChecker::currentVersion());
    const int creditLines = static_cast<int>(english->creditLabels().size());
    const QSize size = english->size();
    QCoreApplication::installTranslator(&translator);
    QTRY_VERIFY(english->creditLabels().size() > creditLines);
    QVERIFY(english->height() > size.height());
    QCoreApplication::removeTranslator(&translator);
    QTRY_COMPARE(static_cast<int>(english->creditLabels().size()), creditLines);
    QCOMPARE(english->noticesButton()->text(), QStringLiteral("Open Source Notices"));
    QCOMPARE(english->size(), size);
    const QSize englishPill = english->noticesButton()->size();

    // A pill whose words are wider than the window even on their own line (a long translation in
    // a wide font, as Linux's at 96 DPI) sets them smaller rather than cut them off, and goes back
    // when they fit again
    // (words just wider than the window at 13pt, at this run's DPI, so they fit at 10pt)
    const auto advance = [&english](const QString &words, qreal size) {
        return QFontMetricsF(BomTheme::font(english->noticesButton(), size, 600, -0.005))
                .horizontalAdvance(words);
    };
    const int room = QVAboutDialog::Width - 24 - 20;
    QString words = QStringLiteral("Open Source Notices");
    const QStringList more = QStringLiteral("and the licenses of every part of the app with "
                                            "where each part comes from")
                                     .split(QLatin1Char(' '));
    for (const QString &word : more) {
        if (advance(words, 13) > room)
            break;
        words += QLatin1Char(' ') + word;
    }
    QVERIFY(advance(words, 13) > room);
    QVERIFY(advance(words, 10) <= room);
    translator.noticesWords = words;
    QCoreApplication::installTranslator(&translator);
    QTRY_COMPARE(english->noticesButton()->text(), translator.noticesWords);
    const QStringList longPill = clipped(english);
    QVERIFY2(longPill.isEmpty(), qPrintable(longPill.join(QStringLiteral("; "))));
    QVERIFY(english->noticesButton()->width() <= QVAboutDialog::Width - 24);
    QCoreApplication::removeTranslator(&translator);
    QTRY_COMPARE(english->noticesButton()->text(), QStringLiteral("Open Source Notices"));
    QCOMPARE(english->noticesButton()->size(), englishPill);
    QCOMPARE(english->size(), size);
}

void AboutTests::everyCatalogFits()
{
    // Each of the app's catalogs, in each update state, at this run's DPI (ctest runs this at 72
    // and at 96): nothing is cut off, clipped or on top of something else
    const QDir catalogs(QStringLiteral(QV_TRANSLATIONS_DIR));
    const QStringList files =
            catalogs.entryList({ QStringLiteral("qview_*.qm") }, QDir::Files, QDir::Name);
    if (files.isEmpty())
        QSKIP("No compiled catalogs (built without Qt Linguist tools)");
    QVERIFY(files.size() >= 29);

    QList<QPair<UpdateChecker::State, QVersionNumber>> states = {
        { UpdateChecker::State::NotChecked, QVersionNumber() },
    };
#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
    states.append({ UpdateChecker::State::Checked, UpdateChecker::currentVersion() });
    states.append({ UpdateChecker::State::Checked, QVersionNumber(1, 10) });
    states.append({ UpdateChecker::State::Failed, QVersionNumber() });
#endif

    QStringList problems;
    for (const QString &file : files) {
        QTranslator translator;
        QVERIFY(translator.load(catalogs.filePath(file)));
        QCoreApplication::installTranslator(&translator);
        for (const auto &state : states) {
            auto dialog = makeDialog(state.first, state.second);
            const QStringList found = clipped(dialog);
            for (const QString &problem : found)
                problems.append(file + QStringLiteral(": ") + problem);
            // In Korean, as in English, the first credit takes at most two lines at 72 DPI and
            // three at 96, muted, and the license line is faint
            if (file == QLatin1String("qview_ko.qm")) {
                int firstLines = 0;
                for (QLabel *line : dialog->creditLabels()) {
                    const bool inFirst = line->property("creditParagraph").toInt() == 0;
                    firstLines += inFirst ? 1 : 0;
                    QCOMPARE(line->palette().color(QPalette::WindowText),
                             inFirst ? BomTheme::palette().muted : BomTheme::palette().faint);
                }
                QVERIFY(firstLines >= 1);
                QVERIFY2(firstLines <= (atDesignDpi() ? 2 : 3), qPrintable(file));
            }
            delete dialog.data();
        }
        QCoreApplication::removeTranslator(&translator);
    }
    QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QLatin1Char('\n'))));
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

    struct State
    {
        QString name;
        UpdateChecker::State state;
        QVersionNumber latest;
    };
    QList<State> states = { { "checking", UpdateChecker::State::NotChecked, QVersionNumber() } };
#ifdef QV_DISABLE_ONLINE_VERSION_CHECK
    states = { { "nocheck", UpdateChecker::State::NotChecked, QVersionNumber() } };
#else
    states.append({ "uptodate", UpdateChecker::State::Checked, UpdateChecker::currentVersion() });
    states.append({ "available", UpdateChecker::State::Checked, QVersionNumber(1, 10) });
    states.append({ "failed", UpdateChecker::State::Failed, QVersionNumber() });
#endif
    const QString dpi = atDesignDpi() ? QString() : QStringLiteral("-96dpi");

    for (const auto &language : languages) {
        QTranslator translator;
        if (!language.second.isEmpty()) {
            QVERIFY(translator.load(language.second));
            QCoreApplication::installTranslator(&translator);
        }
        for (int appearance : { 1, 2 }) {
            setOption("appearance", appearance);
            const QString tone = appearance == 1 ? QStringLiteral("light") : QStringLiteral("dark");
            for (const State &state : states) {
                auto dialog = makeDialog(state.state, state.latest);
                QVERIFY(renderTwice(dialog).save(QDir(outputDir).filePath(
                        QStringLiteral("about-%1-%2-%3%4.png")
                                .arg(language.first, tone, state.name, dpi))));
                if (state.name == states.first().name) {
                    dialog->noticesButton()->click();
                    auto *notices = static_cast<BomNoticesWindow *>(dialog->noticesWindow());
                    QVERIFY(renderTwice(notices).save(QDir(outputDir).filePath(
                            QStringLiteral("notices-%1-%2%3.png").arg(language.first, tone, dpi))));
                    // The macOS release's source code and how to replace its libraries,
                    // further down, as a nightly shows them
                    BomNoticesWindow release(
                            nullptr, QStringLiteral("qt6"),
                            QStringLiteral(
                                    "/Applications/Bom-nightly-2026-12-03.1.app/Contents/MacOS"));
                    release.setWindowTitle(notices->windowTitle());
                    release.show();
                    QVERIFY(QTest::qWaitForWindowExposed(&release));
                    QTextBrowser *browser = release.textBrowser();
                    const QTextBlock replacing =
                            browser->document()
                                    ->find(QStringLiteral("Replacing the bundled"))
                                    .block();
                    QVERIFY(replacing.isValid());
                    browser->verticalScrollBar()->setValue(
                            qRound(browser->document()
                                           ->documentLayout()
                                           ->blockBoundingRect(replacing)
                                           .top()
                                   - 120));
                    QVERIFY(renderTwice(&release).save(
                            QDir(outputDir).filePath(QStringLiteral("notices-replacing-%1-%2%3.png")
                                                             .arg(language.first, tone, dpi))));
                    QVERIFY(release.showText(QStringLiteral("libjxl-LICENSE")));
                    QVERIFY(renderTwice(&release).save(
                            QDir(outputDir).filePath(QStringLiteral("notices-text-%1-%2%3.png")
                                                             .arg(language.first, tone, dpi))));
                    QVERIFY(release.showText(QStringLiteral("qt-libjpeg-copyright")));
                    QVERIFY(renderTwice(&release).save(
                            QDir(outputDir).filePath(QStringLiteral("notices-text-jpeg-%1-%2%3.png")
                                                             .arg(language.first, tone, dpi))));
                    // The legacy Intel build's notices
                    BomNoticesWindow legacy(nullptr, QStringLiteral("qt5"));
                    legacy.setWindowTitle(notices->windowTitle());
                    QVERIFY(renderTwice(&legacy).save(
                            QDir(outputDir).filePath(QStringLiteral("notices-legacy-%1-%2%3.png")
                                                             .arg(language.first, tone, dpi))));
                    // And a build for Windows or Linux
                    BomNoticesWindow other(nullptr, QStringLiteral("other"));
                    other.setWindowTitle(notices->windowTitle());
                    QVERIFY(renderTwice(&other).save(
                            QDir(outputDir).filePath(QStringLiteral("notices-other-%1-%2%3.png")
                                                             .arg(language.first, tone, dpi))));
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
    // Settings go to a temporary INI file, never to the app's real settings, and the startup
    // update check is off whatever its default becomes
    QTemporaryDir settingsDir;
    if (!settingsDir.isValid())
        return 1;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
    QSettings().setValue("options/updatenotifications", false);

    // Points are pixels, as on macOS, where the window's numbers come from (unless the run asks
    // for another DPI)
    if (!qEnvironmentVariableIsSet("QT_FONT_DPI"))
        qputenv("QT_FONT_DPI", "72");

    // Every request goes to a closed port, so no test can reach GitHub
    QNetworkProxy::setApplicationProxy(
            QNetworkProxy(QNetworkProxy::HttpProxy, QStringLiteral("127.0.0.1"), 9));

    QVApplication app(argc, argv);
    AboutTests aboutTests;
    return QTest::qExec(&aboutTests, argc, argv);
}

#include "tst_abouttests.moc"
