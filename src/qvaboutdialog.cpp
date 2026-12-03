#include "qvaboutdialog.h"

#include "bomnotices.h"
#include "bompillbutton.h"
#include "bomshadow.h"
#include "bomtheme.h"
#include "qvapplication.h"
#include "updatechecker.h"

#include <QAbstractTextDocumentLayout>
#include <QDesktopServices>
#include <QFocusEvent>
#include <QFontMetricsF>
#include <QLabel>
#include <QPainter>
#include <QRegularExpression>
#include <QShortcut>
#include <QSvgRenderer>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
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
// The least room beside a pill's words, and beside a pill or line at the window's edges, before
// a translation too long for the design's spacing stacks the pills or wraps
constexpr int MinimumPillTextPadding = 10;
constexpr int MinimumMargin = 12;
// The pills' words are 13pt; a stacked pill whose words still don't fit the window (a long
// translation in a wide font, as Linux's at 96 DPI) sets them smaller, down to 10pt
constexpr qreal PillPointSize = 13;
constexpr qreal MinimumPillPointSize = 10;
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

// A paragraph too long for one line, in as few lines as it needs, of about the same length, so no
// word is left alone on the last one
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

// The lines a paragraph needs at this width: as few as it can, breaking between its sentences
// when that takes no more lines (so a credit reads sentence by sentence), else into even lines
QStringList wrapLines(const QString &text, const QFont &font, QPaintDevice *device, int width)
{
    const QFontMetricsF metrics(font, device);
    if (metrics.horizontalAdvance(text) <= width)
        return { text };

    const QStringList even = breakEvenly(text, font, device, width);

    static const QRegularExpression sentenceEnd(QStringLiteral("(?<=[.!?])\\s+"));
    QStringList bySentence;
    QString line;
    const QStringList sentences = text.split(sentenceEnd, Qt::SkipEmptyParts);
    for (const QString &sentence : sentences) {
        const QString joined = line.isEmpty() ? sentence : line + QLatin1Char(' ') + sentence;
        if (metrics.horizontalAdvance(joined) <= width) {
            line = joined;
            continue;
        }
        if (!line.isEmpty())
            bySentence.append(line);
        line = sentence;
        if (metrics.horizontalAdvance(line) > width)
            return even;
    }
    if (!line.isEmpty())
        bySentence.append(line);
    return bySentence.size() <= even.size() ? bySentence : even;
}

// The version line. When it holds a link, Tab lands on the link itself, so Return opens it at
// once; a plain QLabel takes one Tab for itself and only the next for its link.
class VersionLabel : public QLabel
{
public:
    using QLabel::QLabel;

    // Picks the link again, as Tab does, after new words: laid out first, so the label knows its
    // link, and keeping the focus whatever happens
    void focusLink()
    {
        heightForWidth(width());
        if (!QLabel::focusNextPrevChild(true) || !hasFocus())
            setFocus(Qt::OtherFocusReason);
    }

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

// Which credit a credit line belongs to
const char *const CreditParagraphProperty = "creditParagraph";

// The first credit (who made Bom) is muted, the license line under it fainter, as the approved
// design draws them
QColor creditColor(int paragraph)
{
    const BomTheme::Palette colors = BomTheme::palette();
    return paragraph == 0 ? colors.muted : colors.faint;
}

// A label's words as it lays them out at this width: how far below its top the first baseline
// is, and how tall they are. The fonts the words need decide both: a line of Hangul, set in a
// fallback font, has a smaller ascent than the system font, a line of Bengali is taller.
struct LaidOut
{
    qreal ascent;
    qreal height;
};

LaidOut layOut(const QLabel *label, int width)
{
    QTextDocument document;
    document.setDefaultFont(label->font());
    document.setDocumentMargin(0);
    if (label->textFormat() == Qt::PlainText)
        document.setPlainText(label->text());
    else
        document.setHtml(label->text());
    document.setTextWidth(width);
    const qreal height = document.documentLayout()->documentSize().height();
    const QTextLayout *layout = document.begin().layout();
    if (!layout || layout->lineCount() == 0) {
        const QFontMetricsF metrics(label->font(), label);
        return { metrics.ascent(), metrics.height() };
    }
    const QTextLine line = layout->lineAt(0);
    return { line.y() + line.ascent(), height };
}

// Puts a one-line label where its baseline is at the given height
void placeLine(QLabel *label, int left, int width, qreal baseline)
{
    const LaidOut words = layOut(label, width);
    const QFontMetricsF metrics(label->font(), label);
    label->setGeometry(left, qRound(baseline - words.ascent), width,
                       qCeil(qMax(words.height, metrics.height())));
}

} // namespace

QVAboutDialog::QVAboutDialog(QWidget *parent) : QDialog(parent)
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
        pill->setLabelPointSize(PillPointSize);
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

    retranslate();
    applyTheme();

    // The window holds the focus when it opens, so Return doesn't press a pill nobody picked;
    // Tab moves on to the link and the pills
    setFocusPolicy(Qt::ClickFocus);
    setFocus(Qt::OtherFocusReason);
}

QVAboutDialog::~QVAboutDialog() = default;

void QVAboutDialog::setUpdateState(UpdateChecker::State state, const QVersionNumber &latestVersion)
{
    updateState = state;
    latestRelease = latestVersion;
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
    for (int paragraph = 0; paragraph < paragraphs.size(); ++paragraph) {
        const QStringList lines =
                wrapLines(paragraphs.at(paragraph), font, this, Width - 2 * Margin);
        for (const QString &line : lines) {
            auto *label = new QLabel(line, this);
            label->setObjectName(QStringLiteral("credit%1").arg(credits.size()));
            label->setProperty(CreditParagraphProperty, paragraph);
            label->setTextFormat(Qt::PlainText);
            label->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
            label->setFont(font);
            setTextColor(label, creditColor(paragraph));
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
        setTextColor(label, creditColor(label->property(CreditParagraphProperty).toInt()));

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
    if (updateState == UpdateChecker::State::NotChecked) {
        // No check has come back yet: the version alone
    } else if (updateState == UpdateChecker::State::Failed) {
        // Quietly, in small text
        const QString failed = tr("Couldn't check for updates");
        plain = version + separator() + failed;
        html += separator()
                + QStringLiteral("<span style=\"font-size:%1pt\">%2</span>")
                          .arg(QString::number(smallFont(this).pointSizeF()),
                               failed.toHtmlEscaped());
    } else if (UpdateChecker::isNewerThanCurrent(latestRelease)) {
        //: %2 is the newer version, e.g. "Version 1.1 is available"
        const QString available = tr("Version %2 is available").arg(latestRelease.toString());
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

    if (html != versionLine->text()) {
        // New words (or the link's colour for another theme) leave the label's link unpicked;
        // someone on it with the keyboard stays on it
        const bool linkPicked = versionLine->hasFocus() && versionLine->hasSelectedText();
        versionLine->setText(html);
        // Only a link takes the keyboard focus
        versionLine->setTextInteractionFlags(hasLink ? Qt::LinksAccessibleByMouse
                                                             | Qt::LinksAccessibleByKeyboard
                                                     : Qt::NoTextInteraction);
        if (linkPicked && hasLink)
            static_cast<VersionLabel *>(versionLine)->focusLink();
    }
    versionLine->setAccessibleName(plain);
    relayout();
}

void QVAboutDialog::relayout()
{
    const int contentWidth = Width - 2 * Margin;

    // The version line's first baseline is 30 below the wordmark; a long translation wraps
    const int versionHeight = versionLine->heightForWidth(contentWidth);
    versionLine->setGeometry(Margin,
                             qRound(VersionBaseline - layOut(versionLine, contentWidth).ascent),
                             contentWidth, versionHeight);

    // The pills sit 22 below the version's last baseline: side by side, with less room around
    // their words if a translation needs it, else one above the other, each as wide as its words
    const int extraVersionHeight =
            qMax(0, versionHeight - versionLine->heightForWidth(QWIDGETSIZE_MAX));
    const int pillsTop = PillsTop + extraVersionHeight;
    const auto widthWith = [](BomPillButton *pill, int padding) {
        pill->setPillHeight(PillHeight, padding);
        return pill->sizeHint().width();
    };
    for (BomPillButton *pill : { repositoryPill, noticesPill })
        pill->setLabelPointSize(PillPointSize);
    int padding = PillTextPadding;
    while (padding > MinimumPillTextPadding
           && widthWith(repositoryPill, padding) + PillGap + widthWith(noticesPill, padding)
                   > contentWidth)
        --padding;
    const int rowWidth =
            widthWith(repositoryPill, padding) + PillGap + widthWith(noticesPill, padding);
    if (rowWidth <= contentWidth) {
        const int left = (Width - rowWidth) / 2;
        const int repositoryWidth = repositoryPill->sizeHint().width();
        repositoryPill->setGeometry(left, pillsTop, repositoryWidth, PillHeight);
        noticesPill->setGeometry(left + repositoryWidth + PillGap, pillsTop,
                                 noticesPill->sizeHint().width(), PillHeight);
    } else {
        int top = pillsTop;
        for (BomPillButton *pill : { repositoryPill, noticesPill }) {
            int ownPadding = PillTextPadding;
            while (ownPadding > MinimumPillTextPadding
                   && widthWith(pill, ownPadding) > contentWidth)
                --ownPadding;
            // A pill that still doesn't fit may reach closer to the window's edges, and past
            // them its words get smaller
            const int widest = Width - 2 * MinimumMargin;
            for (qreal size = PillPointSize - 0.5;
                 widthWith(pill, ownPadding) > widest && size >= MinimumPillPointSize; size -= 0.5)
                pill->setLabelPointSize(size);
            const int width = qMin(widthWith(pill, ownPadding), widest);
            pill->setGeometry((Width - width) / 2, top, width, PillHeight);
            top += PillHeight + PillGap;
        }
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
        const QList<QLabel *> &lines = credits;
        for (QLabel *line : lines) {
            lineSpacing =
                    qMax(lineSpacing,
                         qCeil(qMax(layOut(line, contentWidth).height, creditMetrics.height())));
        }
        const qreal firstBaseline =
                Height - LastCreditBaselineFromBottom - (creditLines - 1) * lineSpacing;
        const int overlap = qCeil(pillsBottom + 1 + CreditsMinimumGap
                                  - (firstBaseline - layOut(credits.first(), contentWidth).ascent));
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
        notices = new BomNoticesWindow(this);
        notices->setAttribute(Qt::WA_DeleteOnClose);
        notices->setWindowTitle(noticesPill->text());
        // On top of the About window, which waits until it closes: application modal like the
        // About window on mac (a window-modal one would be a sheet on the smaller About window)
#ifdef Q_OS_MACOS
        notices->setWindowModality(Qt::ApplicationModal);
#else
        notices->setWindowModality(Qt::WindowModal);
#endif
    }
    notices->show();
    notices->raise();
    notices->activateWindow();
}
