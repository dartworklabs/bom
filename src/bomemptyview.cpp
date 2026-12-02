#include "bomemptyview.h"
#include "bomglyphs.h"
#include "bompillbutton.h"
#include "bomshadow.h"
#include "bomtheme.h"
#include "qvapplication.h"
#include "qvcocoafunctions.h"

#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QImage>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QSvgRenderer>
#include <QWindow>
#include <QtMath>

namespace {

// Room around the block for the shadows, which fade out about 1.5 x their blur past the shape
constexpr int ShadowRoom = 28;
// The block sits this much above the middle of the free area, where it looks centred, and never
// closer than MinimumTop to the top of that area
constexpr int OpticalLift = 24;
constexpr int MinimumTop = 16;

// The flower's tile fills 824 of the icon's 1024 units, with corners of about 22.5% of its size
// (the macOS icon grid). The shadow follows the tile, not the transparent margin.
constexpr qreal IconTileInset = 100.0 / 1024.0;
constexpr qreal IconTileRadius = 0.225;

// Shadows of floating things (spec §6.1): down 6-7, blur 12-16, black 25-30% in light and 50-60%
// in dark
constexpr int LightShadowAlpha = 72; // 28%
constexpr int DarkShadowAlpha = 140; // 55%
constexpr qreal IconShadowBlur = 14;
constexpr qreal IconShadowOffset = 7;
constexpr qreal PillShadowBlur = 12;
constexpr qreal PillShadowOffset = 6;

// Type (spec §6.1): the sentence 26pt/600/-0.024em, small text 12.5pt/400
QFont sentenceFont(const QPaintDevice *device)
{
    return BomTheme::font(26, 600, -0.024, false, device);
}

QFont formatsFont(const QPaintDevice *device)
{
    return BomTheme::font(12.5, 400, 0, false, device);
}

} // namespace

BomEmptyView::BomEmptyView(QWidget *parent) : QWidget(parent)
{
    // The pills don't take drops, so Qt hands drops on them to this widget
    setAcceptDrops(true);

    openPill = new BomPillButton(BomPillButton::Style::Ink, this);
    openPill->setLeadingGlyph(BomGlyph::Photo);
    connect(openPill, &QAbstractButton::clicked, this, &BomEmptyView::openRequested);

    recentPill = new BomPillButton(BomPillButton::Style::Soft, this);
    recentPill->setTrailingGlyph(BomGlyph::ChevronDown);
    connect(recentPill, &QAbstractButton::clicked, this, &BomEmptyView::showRecentMenu);

    menu = new QMenu(this);
    connect(menu, &QMenu::triggered, this, [this](QAction *action) {
        const QString filePath = action->data().toString();
        if (!filePath.isEmpty())
            emit recentRequested(filePath);
    });

    if (parent)
        parent->installEventFilter(this);
    connect(BomTheme::notifier(), &BomThemeNotifier::changed, this,
            QOverload<>::of(&QWidget::update));

    retranslate();
}

void BomEmptyView::setTopInset(int inset)
{
    if (inset == topInset)
        return;
    topInset = inset;
    relayout();
}

void BomEmptyView::setOpenShortcut(const QKeySequence &shortcut)
{
    openShortcut = shortcut;
    updateOpenToolTip();
}

QAbstractButton *BomEmptyView::openButton() const
{
    return openPill;
}

QAbstractButton *BomEmptyView::recentButton() const
{
    return recentPill;
}

void BomEmptyView::fillRecentMenu()
{
    menu->clear();

    QList<ActionManager::SRecent> recents;
    if (qvApp) {
        // Read it again: other windows add to it, and files may have gone since
        auto &actionManager = qvApp->getActionManager();
        actionManager.loadRecentsList();
        recents = actionManager.getRecentsList();
    }

    for (int i = 0; i < recents.size() && i < MaxRecents; ++i) {
        QString name = recents.at(i).fileName;
        // A file name is not a mnemonic
        name.replace(QLatin1Char('&'), QLatin1String("&&"));
        QAction *action = menu->addAction(name);
        action->setData(recents.at(i).filePath);
    }

    if (menu->isEmpty())
        menu->addAction(tr("No recent photos"))->setEnabled(false);
}

QString BomEmptyView::formatsText(const QStringList &extensions)
{
    // The formats people know, in the order they meet them
    struct Format
    {
        const char *name;
        const char *extensions[2];
    };
    static const Format formats[] = {
        { "JPEG", { ".jpg", ".jpeg" } },  { "PNG", { ".png", nullptr } },
        { "HEIC", { ".heic", ".heif" } }, { "GIF", { ".gif", nullptr } },
        { "WebP", { ".webp", nullptr } }, { "AVIF", { ".avif", nullptr } },
    };

    QStringList names;
    for (const Format &format : formats) {
        for (const char *extension : format.extensions) {
            if (extension && extensions.contains(QLatin1String(extension), Qt::CaseInsensitive)) {
                names << QLatin1String(format.name);
                break;
            }
        }
    }
    if (names.isEmpty())
        return {};

    //: Below the buttons of an empty window. %1 lists common image formats, e.g. "JPEG, PNG, HEIC".
    return tr("%1 and more").arg(names.join(QStringLiteral(", ")));
}

void BomEmptyView::relayout()
{
    openPill->resize(openPill->sizeHint());
    recentPill->resize(recentPill->sizeHint());

    const QFontMetricsF sentenceMetrics(sentenceFont(this));
    const int sentenceWidth = qCeil(qMax(sentenceMetrics.horizontalAdvance(firstLine),
                                         sentenceMetrics.horizontalAdvance(secondLine)));
    const int sentenceHeight = 2 * LineSpacing;
    const QFontMetricsF formatsMetrics(formatsFont(this));
    const bool hasFormats = !formatsLine.isEmpty();
    const int formatsWidth = hasFormats ? qCeil(formatsMetrics.horizontalAdvance(formatsLine)) : 0;
    const int formatsHeight = hasFormats ? qCeil(formatsMetrics.height()) : 0;
    const int pillsWidth = openPill->width() + PillSpacing + recentPill->width();

    const int contentWidth =
            qMax(qMax(static_cast<int>(IconSize), sentenceWidth), qMax(pillsWidth, formatsWidth));
    const int contentHeight = IconSize + IconToSentence + sentenceHeight + SentenceToPills
            + BomPillButton::Height + (hasFormats ? PillsToFormats + formatsHeight : 0);

    // An even width puts the middle on a whole pixel
    const int blockWidth = contentWidth + contentWidth % 2 + 2 * ShadowRoom;
    resize(blockWidth, contentHeight + 2 * ShadowRoom);

    const int middle = blockWidth / 2;
    int y = ShadowRoom;
    iconArea = QRect(middle - IconSize / 2, y, IconSize, IconSize);
    y += IconSize + IconToSentence;
    sentenceArea = QRect(middle - sentenceWidth / 2, y, sentenceWidth, sentenceHeight);
    y += sentenceHeight + SentenceToPills;
    const int pillsLeft = middle - pillsWidth / 2;
    openPill->move(pillsLeft, y);
    recentPill->move(pillsLeft + openPill->width() + PillSpacing, y);
    y += BomPillButton::Height + PillsToFormats;
    formatsArea =
            hasFormats ? QRect(middle - formatsWidth / 2, y, formatsWidth, formatsHeight) : QRect();

    if (const QWidget *host = parentWidget()) {
        const int freeHeight = host->height() - topInset;
        const int top = topInset + qMax(MinimumTop, (freeHeight - contentHeight) / 2 - OpticalLift);
        move((host->width() - blockWidth) / 2, top - ShadowRoom);
    }
    update();
}

bool BomEmptyView::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == parentWidget() && event->type() == QEvent::Resize)
        relayout();
    return QWidget::eventFilter(watched, event);
}

void BomEmptyView::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)

    const BomTheme::Palette colors = BomTheme::palette();
    const int shadowAlpha = BomTheme::isDark() ? DarkShadowAlpha : LightShadowAlpha;

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);

    // The flower floats on its shadow
    const qreal tileInset = IconSize * IconTileInset;
    const QRectF tile = QRectF(iconArea).adjusted(tileInset, tileInset, -tileInset, -tileInset);
    drawSoftShadow(painter, tile, tile.width() * IconTileRadius, shadowAlpha, IconShadowBlur,
                   IconShadowOffset);
    painter.drawPixmap(iconArea.topLeft(), iconPixmap(painter.device()->devicePixelRatioF()));

    // Two beats, each line centred in its 34: what to do in ink, the other way in faint
    const QFont font = sentenceFont(this);
    const QFontMetricsF metrics(font);
    painter.setFont(font);
    const qreal middle = width() / 2.0;
    const QString lines[] = { firstLine, secondLine };
    const QColor lineColors[] = { colors.ink, colors.faint };
    for (int i = 0; i < 2; ++i) {
        const qreal top = sentenceArea.top() + i * LineSpacing;
        const qreal baseline =
                top + (LineSpacing - metrics.ascent() - metrics.descent()) / 2 + metrics.ascent();
        painter.setPen(lineColors[i]);
        painter.drawText(QPointF(middle - metrics.horizontalAdvance(lines[i]) / 2, baseline),
                         lines[i]);
    }

    // The ink pill floats too, under its own painting; the grey pill is flat
    drawSoftShadow(painter, QRectF(openPill->geometry()), openPill->height() / 2.0, shadowAlpha,
                   PillShadowBlur, PillShadowOffset);

    if (!formatsLine.isEmpty()) {
        painter.setFont(formatsFont(this));
        painter.setPen(colors.muted);
        painter.drawText(formatsArea, Qt::AlignCenter, formatsLine);
    }
}

void BomEmptyView::showEvent(QShowEvent *event)
{
    relayout();
    QWidget::showEvent(event);
}

void BomEmptyView::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(event);
}

void BomEmptyView::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData()->hasUrls())
        event->acceptProposedAction();
}

void BomEmptyView::dragMoveEvent(QDragMoveEvent *event)
{
    if (event->mimeData()->hasUrls())
        event->acceptProposedAction();
}

void BomEmptyView::dropEvent(QDropEvent *event)
{
    event->acceptProposedAction();
    emit mimeDataDropped(event->mimeData());
}

void BomEmptyView::retranslate()
{
    firstLine = tr("Drag a photo here.");
    secondLine = tr("Or pick one to open.");
    formatsLine = formatsText(qvApp ? qvApp->getFileExtensionList() : QStringList());
    // The sentence and formats are painted, so tell screen readers here
    setAccessibleName(firstLine + QLatin1Char(' ') + secondLine);
    setAccessibleDescription(formatsLine);

    openPill->setText(tr("Open Photo"));
    openPill->setAccessibleName(openPill->text());
    updateOpenToolTip();

    recentPill->setText(tr("Recent"));
    recentPill->setAccessibleName(recentPill->text());
    recentPill->setToolTip(tr("Photos you opened recently"));
    recentPill->setAccessibleDescription(recentPill->toolTip());

    relayout();
}

void BomEmptyView::updateOpenToolTip()
{
    const QString shortcut = openShortcut.toString(QKeySequence::NativeText);
    openPill->setToolTip(shortcut.isEmpty()
                                 ? openPill->text()
                                 : QStringLiteral("%1 (%2)").arg(openPill->text(), shortcut));
}

void BomEmptyView::showRecentMenu()
{
    fillRecentMenu();

    const QPoint belowPill(0, recentPill->height() + 6);
#ifdef COCOA_LOADED
    // A native menu, like the window's context menu
    QWindow *windowHandle = window()->windowHandle();
    if (windowHandle && QGuiApplication::platformName() == QLatin1String("cocoa")) {
        QVCocoaFunctions::showMenu(menu, recentPill->mapTo(window(), belowPill), windowHandle);
        return;
    }
#endif
    menu->popup(recentPill->mapToGlobal(belowPill));
}

const QPixmap &BomEmptyView::iconPixmap(qreal devicePixelRatio)
{
    if (iconCache.isNull() || !qFuzzyCompare(iconCache.devicePixelRatio(), devicePixelRatio)) {
        const int pixels = qCeil(IconSize * devicePixelRatio);
        QImage image(pixels, pixels, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QSvgRenderer renderer(QStringLiteral(":/brand/bom-icon.svg"));
        QPainter painter(&image);
        renderer.render(&painter);
        painter.end();
        iconCache = QPixmap::fromImage(image);
        iconCache.setDevicePixelRatio(devicePixelRatio);
    }
    return iconCache;
}
