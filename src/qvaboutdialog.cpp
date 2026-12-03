#include "qvaboutdialog.h"

#include "bompillbutton.h"
#include "bomshadow.h"
#include "bomtheme.h"
#include "qvapplication.h"
#include "updatechecker.h"

#include <QAbstractTextDocumentLayout>
#include <QDesktopServices>
#include <QFile>
#include <QFocusEvent>
#include <QFontMetricsF>
#include <QLabel>
#include <QPainter>
#include <QRegularExpression>
#include <QScrollBar>
#include <QShortcut>
#include <QSvgRenderer>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextLayout>
#include <QVBoxLayout>
#include <QVector>
#include <QtMath>

namespace {

// The approved layout (spec §6.5, direction B), in points from the window's top left
constexpr int Margin = 24;
constexpr int IconSize = 96;
constexpr int IconTop = 50;
constexpr int WordmarkHeight = 34;
constexpr int WordmarkTop = IconTop + IconSize + 26;
constexpr int VersionBaseline = WordmarkTop + WordmarkHeight + 30;
constexpr int PillsTop = WordmarkTop + WordmarkHeight + 52;
constexpr int PillHeight = 32;
constexpr int PillTextPadding = 15;
constexpr int PillGap = 10;
constexpr int CreditLineSpacing = 18;
constexpr int LastCreditBaselineFromBottom = 26;
// The least room between the pills and the credits before the window grows taller for them
constexpr int CreditsMinimumGap = 24;

// The flower floats as it does in the empty window: the shadow follows its tile (824 of the
// icon's 1024 units, corners about 22.5% of its size), black 28% in light and 55% in dark. For
// this smaller flower it is down 6 with a blur of 12, as in the approved design (spec §6.1).
constexpr qreal IconTileInset = 100.0 / 1024.0;
constexpr qreal IconTileRadius = 0.225;
constexpr int LightShadowAlpha = 72;
constexpr int DarkShadowAlpha = 140;
constexpr qreal IconShadowBlur = 12;
constexpr qreal IconShadowOffset = 6;

// The notices window: its size and the margin around its text
constexpr int NoticesWidth = 480;
constexpr int NoticesHeight = 560;
constexpr int NoticesMargin = 24;

QString separator()
{
    return QStringLiteral(" \u00B7 ");
}

// Type (spec §6.1): the version line 13pt/400 with tabular digits; the credits and the failed
// check are small text, 12pt/400
QFont versionFont(const QWidget *widget)
{
    return BomTheme::font(widget, 13, 400, 0, true);
}

QFont smallFont(const QWidget *widget)
{
    return BomTheme::font(widget, 12, 400);
}

// The lines of a text laid out at this width, and the widest of them
QStringList layOutLines(const QString &text, const QFont &font, QPaintDevice *device, int width,
                        QTextOption::WrapMode wrapMode, qreal *widest = nullptr)
{
    QTextLayout layout(text, font, device);
    QTextOption option;
    option.setWrapMode(wrapMode);
    layout.setTextOption(option);
    QStringList lines;
    qreal widestLine = 0;
    layout.beginLayout();
    for (QTextLine line = layout.createLine(); line.isValid(); line = layout.createLine()) {
        line.setLineWidth(width);
        lines.append(text.mid(line.textStart(), line.textLength()).trimmed());
        widestLine = qMax(widestLine, line.naturalTextWidth());
    }
    layout.endLayout();
    if (widest)
        *widest = widestLine;
    return lines;
}

// A sentence too long for one line, broken where its script allows into lines of about the same
// length, so no word is left alone on the last one
QStringList breakEvenly(const QString &text, const QFont &font, QPaintDevice *device, int width)
{
    const QStringList lines =
            layOutLines(text, font, device, width, QTextOption::WrapAtWordBoundaryOrAnywhere);
    // The narrowest width that still takes no more lines, each broken between words
    const auto fits = [&](int lineWidth) {
        qreal widest = 0;
        const QStringList tried =
                layOutLines(text, font, device, lineWidth, QTextOption::WordWrap, &widest);
        return tried.size() <= lines.size() && widest <= lineWidth;
    };
    if (!fits(width))
        return lines;
    int narrow = width / 2;
    int wide = width;
    while (narrow < wide) {
        const int middle = (narrow + wide) / 2;
        if (fits(middle))
            wide = middle;
        else
            narrow = middle + 1;
    }
    return layOutLines(text, font, device, wide, QTextOption::WordWrap);
}

// The lines a paragraph needs at this width: whole sentences share a line where they fit, so a
// credit breaks between its sentences rather than inside one, and a sentence too long for a line
// breaks into even lines
QStringList wrapLines(const QString &text, const QFont &font, QPaintDevice *device, int width)
{
    const QFontMetricsF metrics(font, device);
    if (metrics.horizontalAdvance(text) <= width)
        return { text };

    static const QRegularExpression sentenceEnd(QStringLiteral("(?<=[.!?])\\s+"));
    QStringList lines;
    QString line;
    const QStringList sentences = text.split(sentenceEnd, Qt::SkipEmptyParts);
    for (const QString &sentence : sentences) {
        const QString joined = line.isEmpty() ? sentence : line + QLatin1Char(' ') + sentence;
        if (metrics.horizontalAdvance(joined) <= width) {
            line = joined;
            continue;
        }
        if (!line.isEmpty())
            lines.append(line);
        line = sentence;
        if (metrics.horizontalAdvance(line) > width) {
            lines.append(breakEvenly(line, font, device, width));
            line.clear();
        }
    }
    if (!line.isEmpty())
        lines.append(line);
    return lines;
}

// The version line. When it holds a link, Tab lands on the link itself, so Return opens it at
// once; a plain QLabel takes one Tab for itself and only the next for its link.
class VersionLabel : public QLabel
{
public:
    using QLabel::QLabel;

protected:
    void focusInEvent(QFocusEvent *event) override
    {
        QLabel::focusInEvent(event);
        if (event->reason() == Qt::TabFocusReason)
            QLabel::focusNextPrevChild(true);
        else if (event->reason() == Qt::BacktabFocusReason)
            QLabel::focusNextPrevChild(false);
    }
};

// Muted text (spec §6.1): the version line and the credits
void setTextColor(QLabel *label, const QColor &color)
{
    QPalette palette = label->palette();
    palette.setColor(QPalette::WindowText, color);
    label->setPalette(palette);
}

// How far below its top a label puts its first baseline: the ascent of its first line, which the
// fonts its words need decide. A line of Hangul, set in the fallback font, has a smaller one than
// the system font's own ascent.
qreal firstLineAscent(const QLabel *label, int width)
{
    QTextDocument document;
    document.setDefaultFont(label->font());
    document.setDocumentMargin(0);
    if (label->textFormat() == Qt::PlainText)
        document.setPlainText(label->text());
    else
        document.setHtml(label->text());
    document.setTextWidth(width);
    document.documentLayout()->documentSize();
    const QTextLayout *layout = document.begin().layout();
    if (!layout || layout->lineCount() == 0)
        return QFontMetricsF(label->font(), label).ascent();
    const QTextLine line = layout->lineAt(0);
    return line.y() + line.ascent();
}

// Puts a one-line label where its baseline is at the given height
void placeLine(QLabel *label, int left, int width, qreal baseline)
{
    const QFontMetricsF metrics(label->font(), label);
    label->setGeometry(left, qRound(baseline - firstLineAscent(label, width)), width,
                       qCeil(metrics.height()));
}

// The open source notices (resources/notices/THIRD_PARTY_NOTICES.md): read-only, on the canvas,
// in Bom's type scale. The text is English, like the licenses it names.
class NoticesWindow : public QDialog
{
public:
    explicit NoticesWindow(QWidget *parent) : QDialog(parent)
    {
        setObjectName(QStringLiteral("openSourceNotices"));
        setWindowFlag(Qt::WindowContextHelpButtonHint, false);
        resize(NoticesWidth, NoticesHeight);
        setMinimumSize(QVAboutDialog::Width, 320);

        // On top of the About window, which waits until it closes: application modal like the
        // About window on mac (a window-modal one would be a sheet on the smaller About window)
#ifdef Q_OS_MACOS
        setWindowModality(Qt::ApplicationModal);
#else
        setWindowModality(Qt::WindowModal);
#endif

        QFile file(QStringLiteral(":/notices/THIRD_PARTY_NOTICES.md"));
        if (file.open(QIODevice::ReadOnly))
            markdown = QString::fromUtf8(file.readAll());

        browser = new QTextBrowser(this);
        browser->setObjectName(QStringLiteral("noticesText"));
        browser->setFrameShape(QFrame::NoFrame);
        browser->setOpenLinks(false);
        connect(browser, &QTextBrowser::anchorClicked, this,
                [](const QUrl &url) { QDesktopServices::openUrl(url); });
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(browser);

        // Escape closes it like any dialog; Command-W (Ctrl+W) too
        auto *closeShortcut = new QShortcut(QKeySequence::Close, this);
        connect(closeShortcut, &QShortcut::activated, this, &QWidget::close);

        connect(BomTheme::notifier(), &BomThemeNotifier::changed, this, &NoticesWindow::applyTheme);
        applyTheme();
    }

    void applyTheme()
    {
        const BomTheme::Palette colors = BomTheme::palette();
        QPalette palette = this->palette();
        palette.setColor(QPalette::Window, colors.canvas);
        palette.setColor(QPalette::WindowText, colors.ink);
        palette.setColor(QPalette::Base, colors.canvas);
        palette.setColor(QPalette::Text, colors.ink);
        palette.setColor(QPalette::Link, colors.ink);
        palette.setColor(QPalette::LinkVisited, colors.ink);
        setPalette(palette);

        // The text keeps its place when the colours change
        const int scroll = browser->verticalScrollBar()->value();
        QTextDocument *document = browser->document();
#if QT_CONFIG(textmarkdownreader)
        document->setMarkdown(markdown);
#else
        document->setPlainText(markdown);
#endif
        document->setDefaultFont(BomTheme::font(this, 13, 400));
        document->setDocumentMargin(NoticesMargin);
        document->setIndentWidth(18);
        styleDocument(document, colors.ink);
        // Laid out now, so the scroll bar knows the new length before going back to its place;
        // the first time that is the top
        document->documentLayout()->documentSize();
        browser->moveCursor(QTextCursor::Start);
        browser->verticalScrollBar()->setValue(scroll);
    }

private:
    // One type scale (spec §6.1): the title 17pt/600, section heads and names 13pt/600, the rest
    // 13pt/400, all in ink; links underlined instead of coloured
    void styleDocument(QTextDocument *document, const QColor &ink)
    {
        struct Range
        {
            int start;
            int length;
            QTextCharFormat format;
        };
        QVector<Range> ranges;
        QTextCursor cursor(document);
        for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
            QTextBlockFormat blockFormat = block.blockFormat();
            const int level = blockFormat.headingLevel();
            blockFormat.setTopMargin(level == 2 ? 18 : 0);
            blockFormat.setBottomMargin(level == 1                 ? 12
                                                : level == 2       ? 6
                                                : block.textList() ? 5
                                                                   : 10);
            blockFormat.setLineHeight(level > 0 ? 100 : 135, QTextBlockFormat::ProportionalHeight);
            cursor.setPosition(block.position());
            cursor.setBlockFormat(blockFormat);

            for (auto it = block.begin(); !it.atEnd(); ++it) {
                const QTextFragment fragment = it.fragment();
                if (!fragment.isValid())
                    continue;
                QTextCharFormat format = fragment.charFormat();
                const bool strong = level > 0 || format.fontWeight() > QFont::Normal;
                format.clearProperty(QTextFormat::FontSizeAdjustment);
                format.setFont(level == 1 ? BomTheme::font(this, 17, 600, -0.02)
                                          : BomTheme::font(this, 13, strong ? 600 : 400));
                format.setForeground(ink);
                if (format.isAnchor())
                    format.setFontUnderline(true);
                ranges.append({ fragment.position(), fragment.length(), format });
            }
        }
        for (const Range &range : ranges) {
            cursor.setPosition(range.start);
            cursor.setPosition(range.start + range.length, QTextCursor::KeepAnchor);
            cursor.setCharFormat(range.format);
        }
    }

    QTextBrowser *browser;
    QString markdown;
};

} // namespace

QVAboutDialog::QVAboutDialog(const QVersionNumber &givenLatestVersion, QWidget *parent)
    : QDialog(parent), latestVersion(givenLatestVersion)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    // Fixed at Width x Height; relayout() makes it taller only for a translation that needs it
    setFixedSize(Width, Height);

    // Application modal on mac, window modal everywhere else
#ifdef Q_OS_MACOS
    setWindowModality(Qt::ApplicationModal);
#else
    setWindowModality(Qt::WindowModal);
#endif

    iconRenderer = new QSvgRenderer(QStringLiteral(":/brand/bom-icon.svg"), this);
    inkWordmark = new QSvgRenderer(QStringLiteral(":/brand/bom-wordmark.svg"), this);
    lightWordmark = new QSvgRenderer(QStringLiteral(":/brand/bom-wordmark-light.svg"), this);

    versionLine = new VersionLabel(this);
    versionLine->setObjectName(QStringLiteral("versionLine"));
    versionLine->setTextFormat(Qt::RichText);
    versionLine->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
    versionLine->setWordWrap(true);
    versionLine->setFont(versionFont(this));
    connect(versionLine, &QLabel::linkActivated, this,
            [](const QString &link) { QDesktopServices::openUrl(QUrl(link)); });

    repositoryPill = new BomPillButton(BomPillButton::Style::Soft, this);
    repositoryPill->setObjectName(QStringLiteral("repositoryPill"));
    noticesPill = new BomPillButton(BomPillButton::Style::Soft, this);
    noticesPill->setObjectName(QStringLiteral("noticesPill"));
    for (BomPillButton *pill : { repositoryPill, noticesPill }) {
        pill->setLabelPointSize(13);
        pill->setPillHeight(PillHeight, PillTextPadding);
    }
    connect(repositoryPill, &QAbstractButton::clicked, this,
            [] { QDesktopServices::openUrl(repositoryUrl()); });
    connect(noticesPill, &QAbstractButton::clicked, this, &QVAboutDialog::openNotices);
    setTabOrder(versionLine, repositoryPill);
    setTabOrder(repositoryPill, noticesPill);

    // Escape closes it like any dialog; Command-W (Ctrl+W) too
    auto *closeShortcut = new QShortcut(QKeySequence::Close, this);
    connect(closeShortcut, &QShortcut::activated, this, &QWidget::close);

    connect(BomTheme::notifier(), &BomThemeNotifier::changed, this, &QVAboutDialog::applyTheme);

#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
    if (latestVersion == UpdateChecker::errorVersion()) {
        if (qvApp)
            qvApp->checkUpdates(false);
        latestVersion = QVersionNumber();
    }
#endif // QV_DISABLE_ONLINE_VERSION_CHECK

    retranslate();
    applyTheme();

    // The window holds the focus when it opens, so Return doesn't press a pill nobody picked;
    // Tab moves on to the link and the pills
    setFocusPolicy(Qt::ClickFocus);
    setFocus(Qt::OtherFocusReason);
}

QVAboutDialog::~QVAboutDialog() = default;

QVersionNumber QVAboutDialog::getLatestVersion() const
{
    return latestVersion;
}

void QVAboutDialog::setLatestVersion(const QVersionNumber &value)
{
    latestVersion = value;
    updateText();
}

QString QVAboutDialog::versionText() const
{
    return versionLine->accessibleName();
}

QRect QVAboutDialog::iconRect() const
{
    return QRect((Width - IconSize) / 2, IconTop, IconSize, IconSize);
}

QRectF QVAboutDialog::wordmarkRect() const
{
    const QRectF viewBox = inkWordmark->viewBoxF();
    const qreal width =
            viewBox.height() > 0 ? WordmarkHeight * viewBox.width() / viewBox.height() : 0;
    return QRectF((Width - width) / 2, WordmarkTop, width, WordmarkHeight);
}

QLabel *QVAboutDialog::versionLabel() const
{
    return versionLine;
}

QAbstractButton *QVAboutDialog::repositoryButton() const
{
    return repositoryPill;
}

QAbstractButton *QVAboutDialog::noticesButton() const
{
    return noticesPill;
}

QList<QLabel *> QVAboutDialog::creditLabels() const
{
    return credits;
}

QDialog *QVAboutDialog::noticesWindow() const
{
    return notices.data();
}

QUrl QVAboutDialog::repositoryUrl()
{
    return QUrl(QStringLiteral("https://github.com/" QV_GITHUB_REPO));
}

QUrl QVAboutDialog::releasesUrl()
{
    return QUrl(QStringLiteral("https://github.com/" QV_GITHUB_REPO "/releases/latest"));
}

void QVAboutDialog::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)

    const bool dark = BomTheme::isDark();
    const BomTheme::Palette colors = BomTheme::paletteFor(dark);

    QPainter painter(this);
    painter.fillRect(rect(), colors.canvas);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);

    // The flower floats on its shadow, which follows the tile rather than the icon's margin
    const QRectF icon = iconRect();
    const qreal tileInset = IconSize * IconTileInset;
    const QRectF tile = icon.adjusted(tileInset, tileInset, -tileInset, -tileInset);
    drawSoftShadow(painter, tile, tile.width() * IconTileRadius,
                   dark ? DarkShadowAlpha : LightShadowAlpha, IconShadowBlur, IconShadowOffset);
    iconRenderer->render(&painter, icon);

    (dark ? lightWordmark : inkWordmark)->render(&painter, wordmarkRect());
}

void QVAboutDialog::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::LanguageChange)
        retranslate();
    QDialog::changeEvent(event);
}

void QVAboutDialog::retranslate()
{
    setWindowTitle(tr("About Bom"));

    //: A button in the About window that opens Bom's GitHub repository
    repositoryPill->setText(tr("GitHub"));
    repositoryPill->setAccessibleName(repositoryPill->text());
    repositoryPill->setToolTip(QStringLiteral("github.com/" QV_GITHUB_REPO));

    //: A button in the About window, and the title of the window it opens
    noticesPill->setText(tr("Open Source Notices"));
    noticesPill->setAccessibleName(noticesPill->text());
    if (notices)
        notices->setWindowTitle(noticesPill->text());

    setCredits({ tr("Based on qView by jurplel and contributors. Made by dartworklabs."),
                 tr("GPL-3.0 · © 2018–2025 jurplel and qView contributors") });

    updateText();
}

void QVAboutDialog::setCredits(const QStringList &paragraphs)
{
    qDeleteAll(credits);
    credits.clear();

    const QFont font = smallFont(this);
    const QColor muted = BomTheme::palette().muted;
    for (const QString &paragraph : paragraphs) {
        const QStringList lines = wrapLines(paragraph, font, this, Width - 2 * Margin);
        for (const QString &line : lines) {
            auto *label = new QLabel(line, this);
            label->setObjectName(QStringLiteral("credit%1").arg(credits.size()));
            label->setTextFormat(Qt::PlainText);
            label->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
            label->setFont(font);
            setTextColor(label, muted);
            label->show();
            credits.append(label);
        }
    }
}

void QVAboutDialog::applyTheme()
{
    const BomTheme::Palette colors = BomTheme::palette();

    QPalette windowPalette = palette();
    windowPalette.setColor(QPalette::Window, colors.canvas);
    windowPalette.setColor(QPalette::WindowText, colors.ink);
    setPalette(windowPalette);

    // The link in the version line takes the ink when updateText() writes it again
    setTextColor(versionLine, colors.muted);
    const QList<QLabel *> &creditLines = credits;
    for (QLabel *label : creditLines)
        setTextColor(label, colors.muted);

    updateText();
    update();
}

void QVAboutDialog::updateText()
{
    QString number = QStringLiteral(QV_VERSION_STRING);
#ifdef NIGHTLY
    // A nightly build says which one it is
    number += QStringLiteral(" (%1)").arg(QStringLiteral(NIGHTLY));
#endif
    //: %1 is the app's version, e.g. "Version 1.0"
    const QString version = tr("Version %1").arg(number);
    QString plain = version;
    QString html = version.toHtmlEscaped();
    bool hasLink = false;

#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
    if (latestVersion.isNull()) {
        // Still checking: the version alone, until the check comes back
    } else if (latestVersion == UpdateChecker::errorVersion()) {
        // Quietly, in small text
        const QString failed = tr("Couldn't check for updates");
        plain = version + separator() + failed;
        html += separator()
                + QStringLiteral("<span style=\"font-size:%1pt\">%2</span>")
                          .arg(QString::number(smallFont(this).pointSizeF()),
                               failed.toHtmlEscaped());
    } else if (UpdateChecker::isNewerThanCurrent(latestVersion)) {
        //: %2 is the newer version, e.g. "Version 1.1 is available"
        const QString available = tr("Version %2 is available").arg(latestVersion.toString());
        plain = version + separator() + available;
        // A link in ink, underlined: no accent colour on controls (spec §6.1)
        html += separator()
                + QStringLiteral("<a href=\"%1\" style=\"color: %2; text-decoration: underline;\">"
                                 "%3</a>")
                          .arg(releasesUrl().toString(QUrl::FullyEncoded),
                               BomTheme::palette().ink.name(), available.toHtmlEscaped());
        hasLink = true;
    } else {
        //: %1 is the app's version, e.g. "Version 1.0 · You're up to date"
        plain = tr("Version %1 · You're up to date").arg(number);
        html = plain.toHtmlEscaped();
    }
#endif // QV_DISABLE_ONLINE_VERSION_CHECK

    versionLine->setText(html);
    versionLine->setAccessibleName(plain);
    // Only a link takes the keyboard focus
    versionLine->setTextInteractionFlags(hasLink ? Qt::LinksAccessibleByMouse
                                                         | Qt::LinksAccessibleByKeyboard
                                                 : Qt::NoTextInteraction);
    relayout();
}

void QVAboutDialog::relayout()
{
    const int contentWidth = Width - 2 * Margin;

    // The version line's first baseline is 30 below the wordmark; a long translation wraps
    const int versionHeight = versionLine->heightForWidth(contentWidth);
    versionLine->setGeometry(Margin,
                             qRound(VersionBaseline - firstLineAscent(versionLine, contentWidth)),
                             contentWidth, versionHeight);

    // The pills sit 22 below the version's last baseline: side by side, or one above the other
    // when a translation makes them too wide
    const int extraVersionHeight =
            qMax(0, versionHeight - versionLine->heightForWidth(QWIDGETSIZE_MAX));
    const int pillsTop = PillsTop + extraVersionHeight;
    const int repositoryWidth = qMin(repositoryPill->sizeHint().width(), contentWidth);
    const int noticesWidth = qMin(noticesPill->sizeHint().width(), contentWidth);
    const int rowWidth = repositoryWidth + PillGap + noticesWidth;
    if (rowWidth <= contentWidth) {
        const int left = (Width - rowWidth) / 2;
        repositoryPill->setGeometry(left, pillsTop, repositoryWidth, PillHeight);
        noticesPill->setGeometry(left + repositoryWidth + PillGap, pillsTop, noticesWidth,
                                 PillHeight);
    } else {
        repositoryPill->setGeometry((Width - repositoryWidth) / 2, pillsTop, repositoryWidth,
                                    PillHeight);
        noticesPill->setGeometry((Width - noticesWidth) / 2, pillsTop + PillHeight + PillGap,
                                 noticesWidth, PillHeight);
    }

    // The credits keep to the bottom, a line every 18 (more if the font's lines are taller). A
    // translation long enough to bring them up against the pills makes the window taller instead.
    const int pillsBottom =
            qMax(repositoryPill->geometry().bottom(), noticesPill->geometry().bottom());
    const int creditLines = static_cast<int>(credits.size());
    int height = Height;
    int lineSpacing = CreditLineSpacing;
    if (creditLines > 0) {
        const QFontMetricsF creditMetrics(credits.first()->font(), credits.first());
        lineSpacing = qMax(lineSpacing, qCeil(creditMetrics.height()));
        const qreal firstBaseline =
                Height - LastCreditBaselineFromBottom - (creditLines - 1) * lineSpacing;
        const int overlap = qCeil(pillsBottom + 1 + CreditsMinimumGap
                                  - (firstBaseline - creditMetrics.ascent()));
        height += qMax(0, overlap);
    }
    setFixedSize(Width, height);
    for (int i = 0; i < creditLines; ++i) {
        const int linesBelow = creditLines - 1 - i;
        placeLine(credits.at(i), Margin, contentWidth,
                  height - LastCreditBaselineFromBottom - linesBelow * lineSpacing);
    }
}

void QVAboutDialog::openNotices()
{
    if (!notices) {
        notices = new NoticesWindow(this);
        notices->setAttribute(Qt::WA_DeleteOnClose);
        notices->setWindowTitle(noticesPill->text());
    }
    notices->show();
    notices->raise();
    notices->activateWindow();
}
