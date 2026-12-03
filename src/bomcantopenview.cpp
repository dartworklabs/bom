#include "bomcantopenview.h"
#include "bompillbutton.h"
#include "bomtheme.h"
#include "qvapplication.h"

#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFontMetricsF>
#include <QImageReader>
#include <QMimeData>
#include <QPainter>
#include <QtMath>

#include <initializer_list>

namespace {

// On a background of the user's own, the words take the first colour that stands out from it this
// much (WCAG's minimum for large text), as on the empty window
constexpr qreal MinimumContrast = 3.0;

// WCAG 2 relative luminance of an opaque colour
qreal relativeLuminance(const QColor &color)
{
    const auto linear = [](qreal channel) {
        return channel <= 0.04045 ? channel / 12.92 : qPow((channel + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF())
            + 0.0722 * linear(color.blueF());
}

qreal contrastRatio(const QColor &first, const QColor &second)
{
    const qreal a = relativeLuminance(first);
    const qreal b = relativeLuminance(second);
    return (qMax(a, b) + 0.05) / (qMin(a, b) + 0.05);
}

// The first of the colours that reads on the background, or the last one
QColor firstReadable(std::initializer_list<QColor> colors, const QColor &background)
{
    QColor chosen;
    for (const QColor &color : colors) {
        chosen = color;
        if (contrastRatio(color, background) >= MinimumContrast)
            break;
    }
    return chosen;
}

// Half, rounded down also below zero, so a centred thing that doesn't fit is cut off evenly
int halfDown(int value)
{
    return value >= 0 ? value / 2 : -((1 - value) / 2);
}

// Type (spec §6.1): the title as a panel's, 17pt/600/-0.02em; the reason as an info value,
// 14pt/400/-0.01em
QFont titleFont(const QPaintDevice *device)
{
    return BomTheme::font(device, 17, 600, -0.02);
}

QFont reasonFont(const QPaintDevice *device)
{
    return BomTheme::font(device, 14, 400, -0.01);
}

// The size of the words wrapped at width, centred, and the flags that wrap them so: at word
// boundaries, or anywhere when a word is longer than the line
QSize wrappedSize(const QFont &font, const QPaintDevice *device, const QString &text, int width,
                  int &flags)
{
    const QFontMetricsF metrics(font, device);
    const QRectF box(0, 0, width, 1e6);
    flags = Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap;
    QRectF bounds = metrics.boundingRect(box, flags, text);
    if (bounds.width() > width) {
        flags |= Qt::TextWrapAnywhere;
        bounds = metrics.boundingRect(box, flags, text);
    }
    return QSize(qCeil(bounds.width()), qCeil(bounds.height()));
}

} // namespace

BomCantOpenView::Reason BomCantOpenView::reasonFor(const QVImageCore::ErrorData &error,
                                                   bool goneNow,
                                                   const QVImageCore::FileVersion &versionNow)
{
    using ReadFailure = QVImageCore::ReadFailure;
    // Nothing was there, and something is now: it may open
    if (error.failure == ReadFailure::NotFound)
        return versionNow.size >= 0 ? Reason::Changed : Reason::Missing;
    if (goneNow)
        return Reason::Missing;
    switch (error.failure) {
    case ReadFailure::Replaced:
        return Reason::Changed;
    case ReadFailure::NotOpened:
        // There and not opened (also when only the way to it is barred, which hides its
        // version): it can't be read, unless it has changed since
        if (error.version == versionNow || (error.version.size == -1 && versionNow.size == -1))
            return Reason::Unreadable;
        return Reason::Changed;
    case ReadFailure::NotDecoded:
        // Opened and not decoded: the reader's finding stands while the file is still the
        // version it read
        if (error.version != versionNow)
            return Reason::Changed;
        // Nothing in it: cut short, whatever its name says it is
        if (error.version.size == 0)
            return Reason::Damaged;
        break;
    default:
        break;
    }
    switch (error.errorNum) {
    case QImageReader::InvalidDataError:
        return Reason::Damaged;
    case QImageReader::UnsupportedFormatError:
        // No reader takes it
        return Reason::Unsupported;
    default:
        return Reason::Unreadable;
    }
}

BomCantOpenView::BomCantOpenView(QWidget *parent) : QWidget(parent)
{
    // Clicks, drags and drops on the words go to what is underneath, as on the canvas. Only the
    // pills, which are not children of this widget, take them.
    setAttribute(Qt::WA_TransparentForMouseEvents);

    QWidget *pillParent = parent ? parent : this;
    openWithPill = new BomPillButton(BomPillButton::Style::Soft, pillParent);
    connect(openWithPill, &QAbstractButton::clicked, this, &BomCantOpenView::openWithRequested);
    reloadPill = new BomPillButton(BomPillButton::Style::Soft, pillParent);
    connect(reloadPill, &QAbstractButton::clicked, this, &BomCantOpenView::reloadRequested);
    revealPill = new BomPillButton(BomPillButton::Style::Soft, pillParent);
    connect(revealPill, &QAbstractButton::clicked, this, &BomCantOpenView::revealRequested);
    for (BomPillButton *pill : { openWithPill.data(), reloadPill.data(), revealPill.data() }) {
        pill->setLabelPointSize(13);
        pill->setPillHeight(PillHeight, PillTextPadding);
        // Files dropped on a pill open as if dropped on the photo
        pill->setAcceptDrops(true);
        pill->installEventFilter(this);
    }

    if (parent)
        parent->installEventFilter(this);
    connect(BomTheme::notifier(), &BomThemeNotifier::changed, this,
            QOverload<>::of(&QWidget::update));

    retranslate();
    // Until a file can't be opened
    hide();
}

BomCantOpenView::~BomCantOpenView()
{
    // The pills belong to the parent, so they would outlive the view
    delete openWithPill.data();
    delete reloadPill.data();
    delete revealPill.data();
}

void BomCantOpenView::setReason(Reason reason)
{
    if (reason == currentReason)
        return;
    currentReason = reason;
    setAccessibleDescription(reasonText());
    updatePills();
    relayout();
}

QString BomCantOpenView::reasonText() const
{
    switch (currentReason) {
    case Reason::Missing:
        //: Why a photo can't be opened: the file was deleted or moved
        return tr("The file can't be found.");
    case Reason::Unsupported:
        //: Why a photo can't be opened: Bom doesn't read files of its kind
        return tr("It's in a format Bom can't read.");
    case Reason::Damaged:
        //: Why a photo can't be opened: its data is broken or cut short
        return tr("The file seems to be damaged.");
    case Reason::Unreadable:
        //: Why a photo can't be opened: the file is there, but opening it failed (e.g. no
        //: permission)
        return tr("The file can't be read.");
    case Reason::Changed:
        //: In place of why a photo couldn't be opened: the file changed after that. A "Reload
        //: File" button follows.
        return tr("The file has changed since. Reload it to try again.");
    }
    return QString();
}

void BomCantOpenView::setPlacement(const QRect &newArea, int newClearAbove)
{
    if (hasArea && newArea == area && newClearAbove == clearAbove)
        return;
    hasArea = true;
    area = newArea;
    clearAbove = newClearAbove;
    relayout();
}

void BomCantOpenView::setBackgroundColor(const QColor &color)
{
    if (color == backgroundColor)
        return;
    backgroundColor = color;

    const BomPillButton::Tone tone = !backgroundColor.isValid() ? BomPillButton::Tone::Theme
            : usesDarkPalette()                                 ? BomPillButton::Tone::Dark
                                                                : BomPillButton::Tone::Light;
    for (BomPillButton *pill : { openWithPill.data(), reloadPill.data(), revealPill.data() })
        pill->setTone(tone);
    update();
}

void BomCantOpenView::setRevealText(const QString &text)
{
    if (text == revealPill->text())
        return;
    revealPill->setText(text);
    revealPill->setAccessibleName(text);
    relayout();
}

void BomCantOpenView::setReloadText(const QString &text)
{
    if (text == reloadPill->text())
        return;
    reloadPill->setText(text);
    reloadPill->setAccessibleName(text);
    relayout();
}

QAbstractButton *BomCantOpenView::openWithButton() const
{
    return openWithPill;
}

QAbstractButton *BomCantOpenView::reloadButton() const
{
    return reloadPill;
}

QAbstractButton *BomCantOpenView::revealButton() const
{
    return revealPill;
}

BomPillButton *BomCantOpenView::firstPill() const
{
    switch (currentReason) {
    case Reason::Missing:
        // Nothing to open: Show in Finder alone
        return nullptr;
    case Reason::Changed:
        return reloadPill;
    default:
        return openWithPill;
    }
}

void BomCantOpenView::relayout()
{
    const QWidget *host = parentWidget();
    const QRect place = hasArea ? area : host ? host->rect() : rect();
    // The block stays inside the area by the margin, and above the bar
    const int top = place.top() + EdgeMargin;
    int bottom = place.top() + place.height() - EdgeMargin;
    if (hasArea)
        bottom = qMin(bottom, clearAbove - BarGap);
    const int room = bottom - top;
    const int availableWidth = qMax(0, place.width() - 2 * EdgeMargin);
    textWidth = qMin(availableWidth, static_cast<int>(MaxTextWidth));

    const QSize titleSize = wrappedSize(titleFont(this), this, title, textWidth, titleFlags);
    const QSize reasonSize =
            wrappedSize(reasonFont(this), this, reasonText(), textWidth, reasonFlags);

    // The pills side by side, else one above the other: Open in Another App (Reload File for a file
    // that changed since) and Show in Finder, which is alone for a file that is gone
    BomPillButton *first = firstPill();
    const QSize firstSize = first ? first->sizeHint() : QSize();
    const QSize revealSize = revealPill->sizeHint();
    const int sideBySideWidth = firstSize.width() + PillSpacing + revealSize.width();
    const bool stacked = first && sideBySideWidth > availableWidth;
    const int pillsWidth = !first ? revealSize.width()
            : stacked             ? qMax(firstSize.width(), revealSize.width())
                                  : sideBySideWidth;
    const int pillsHeight = stacked ? 2 * PillHeight + PillSpacing : PillHeight;

    // Leave out the reason, then the title, until the block fits. The pills always stay.
    bool showsTitle = true;
    bool showsReason = true;
    const auto blockHeight = [&]() {
        int height = pillsHeight;
        if (showsReason)
            height += reasonSize.height() + ReasonToPills;
        if (showsTitle)
            height += titleSize.height() + (showsReason ? TitleToReason : ReasonToPills);
        return height;
    };
    if (blockHeight() > room)
        showsReason = false;
    if (blockHeight() > room)
        showsTitle = false;
    const int height = blockHeight();

    // A little above the middle of the area, as the empty window's guide, but inside the margins
    // and clear of the bar; when even the pills don't fit, centred in the room there is, cut off
    // evenly
    int blockTop;
    if (height <= room) {
        blockTop = place.top() + halfDown(place.height() - height) - OpticalLift;
        blockTop = qBound(top, blockTop, bottom - height);
    } else {
        blockTop = top + halfDown(room - height);
    }
    const int contentWidth = qMax(showsTitle || showsReason ? textWidth : 0, pillsWidth);
    const QPoint origin(place.left() + halfDown(place.width() - contentWidth), blockTop);
    setGeometry(QRect(origin, QSize(contentWidth, height)));

    // The words centred in the block, each as wide as it wraps
    int y = 0;
    titleArea = QRect();
    if (showsTitle) {
        titleArea = QRect(halfDown(contentWidth - titleSize.width()), y, titleSize.width(),
                          titleSize.height());
        y += titleSize.height() + (showsReason ? TitleToReason : ReasonToPills);
    }
    reasonArea = QRect();
    if (showsReason) {
        reasonArea = QRect(halfDown(contentWidth - reasonSize.width()), y, reasonSize.width(),
                           reasonSize.height());
        y += reasonSize.height() + ReasonToPills;
    }

    // The pills sit in the parent, just over the view
    const QPoint pillsOrigin =
            revealPill->parentWidget() == this ? QPoint(0, y) : origin + QPoint(0, y);
    const auto centred = [&](const QSize &size, int top) {
        return QRect(pillsOrigin + QPoint(halfDown(contentWidth - size.width()), top), size);
    };
    if (!first) {
        revealPill->setGeometry(centred(revealSize, 0));
    } else if (stacked) {
        first->setGeometry(centred(firstSize, 0));
        revealPill->setGeometry(centred(revealSize, PillHeight + PillSpacing));
    } else {
        const QRect pills = centred(QSize(pillsWidth, PillHeight), 0);
        first->setGeometry(QRect(pills.topLeft(), firstSize));
        revealPill->setGeometry(
                QRect(pills.topLeft() + QPoint(firstSize.width() + PillSpacing, 0), revealSize));
    }
    update();
}

void BomCantOpenView::setVisible(bool visible)
{
    QWidget::setVisible(visible);
    updatePills();
}

void BomCantOpenView::updatePills()
{
    const bool shows = !isHidden();
    BomPillButton *first = firstPill();
    openWithPill->setVisible(shows && first == openWithPill);
    reloadPill->setVisible(shows && first == reloadPill);
    revealPill->setVisible(shows);
}

bool BomCantOpenView::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == openWithPill || watched == reloadPill || watched == revealPill) {
        switch (event->type()) {
        case QEvent::DragEnter:
        case QEvent::DragMove: {
            auto *dragEvent = static_cast<QDragMoveEvent *>(event);
            if (dragEvent->mimeData()->hasUrls())
                dragEvent->acceptProposedAction();
            else
                dragEvent->ignore();
            return true;
        }
        case QEvent::Drop: {
            auto *dropEvent = static_cast<QDropEvent *>(event);
            dropEvent->acceptProposedAction();
            emit mimeDataDropped(dropEvent->mimeData());
            return true;
        }
        default:
            break;
        }
    } else if (watched == parentWidget() && event->type() == QEvent::Resize && !hasArea) {
        relayout();
    }
    return QWidget::eventFilter(watched, event);
}

bool BomCantOpenView::usesDarkPalette() const
{
    if (!backgroundColor.isValid())
        return BomTheme::isDark();

    // On the user's colour: the palette its brightness suggests, unless that palette's ink doesn't
    // stand out from it (a saturated colour near the middle), then the other one
    const bool dark = QVApplication::getPerceivedBrightness(backgroundColor) < 0.5;
    if (contrastRatio(BomTheme::paletteFor(dark).ink, backgroundColor) < MinimumContrast)
        return !dark;
    return dark;
}

void BomCantOpenView::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)

    const BomTheme::Palette colors = BomTheme::paletteFor(usesDarkPalette());
    // The reason in muted; on a colour of the user's own it steps up until it reads
    const QColor reasonColor = backgroundColor.isValid()
            ? firstReadable({ colors.muted, colors.ink }, backgroundColor)
            : colors.muted;

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);

    // Wrapped at the width they were measured at, centred in the block
    const int textLeft = halfDown(width() - textWidth);
    if (!titleArea.isNull()) {
        painter.setFont(titleFont(this));
        painter.setPen(colors.ink);
        painter.drawText(QRect(textLeft, titleArea.top(), textWidth, titleArea.height()),
                         titleFlags, title);
    }
    if (!reasonArea.isNull()) {
        painter.setFont(reasonFont(this));
        painter.setPen(reasonColor);
        painter.drawText(QRect(textLeft, reasonArea.top(), textWidth, reasonArea.height()),
                         reasonFlags, reasonText());
    }
}

void BomCantOpenView::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(event);
}

void BomCantOpenView::retranslate()
{
    //: Shown in place of a photo that can't be opened, above the reason why
    title = tr("Can't Open This Photo");
    // The words are painted, so tell screen readers here
    setAccessibleName(title);
    setAccessibleDescription(reasonText());

    //: A button under "Can't Open This Photo": the apps that open the file, as in Open With
    openWithPill->setText(tr("Open in Another App"));
    openWithPill->setAccessibleName(openWithPill->text());

    relayout();
}
