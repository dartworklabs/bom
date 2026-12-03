#include "bomcantopenview.h"
#include "bompillbutton.h"
#include "bomtheme.h"

#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFontMetricsF>
#include <QImageReader>
#include <QMimeData>
#include <QPainter>
#include <QtMath>

namespace {

// The pills' words are 13pt (spec §6.1); a pill whose words don't fit the area even on a line of
// their own, with the least room beside them, sets them smaller, down to 10pt, as the About
// window's do (a long translation in a wide font, as Linux's at 96 DPI)
constexpr qreal PillPointSize = 13;
constexpr qreal MinimumPillPointSize = 10;
constexpr int MinimumPillTextPadding = 10;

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
        pill->setLabelPointSize(PillPointSize);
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
    if (text == revealLabel)
        return;
    revealLabel = text;
    relayout();
}

void BomCantOpenView::setReloadText(const QString &text)
{
    if (text == reloadLabel)
        return;
    reloadLabel = text;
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
    // Narrower than the smallest pill (a circle as wide as it is high): no pills, and the words
    // on one line each, shortened with "…", rather than a column of letters
    hasRoomForPills = availableWidth >= PillHeight;

    titleShown = title;
    reasonShown = reasonText();
    QSize titleSize;
    QSize reasonSize;
    if (hasRoomForPills) {
        titleSize = wrappedSize(titleFont(this), this, title, textWidth, titleFlags);
        reasonSize = wrappedSize(reasonFont(this), this, reasonShown, textWidth, reasonFlags);
    } else {
        const auto oneLine = [&](const QFont &font, QString &shown, int &flags) {
            const QFontMetricsF metrics(font, this);
            shown = metrics.elidedText(shown, Qt::ElideRight, textWidth);
            flags = Qt::AlignHCenter | Qt::AlignTop;
            return QSize(qMin(textWidth, qCeil(metrics.horizontalAdvance(shown))),
                         qCeil(metrics.height()));
        };
        titleSize = oneLine(titleFont(this), titleShown, titleFlags);
        reasonSize = oneLine(reasonFont(this), reasonShown, reasonFlags);
    }

    // The pills: Open in Another App (Reload File for a file that changed since) and Show in
    // Finder, which is alone for a file that is gone. As the About window's: side by side, with
    // less room around their words if a translation needs it, else one above the other, each with
    // less room and then smaller words until it fits the area; past 10pt, words that still don't
    // fit are shortened with "…" (the whole of them in the tooltip and for screen readers).
    BomPillButton *first = hasRoomForPills ? firstPill() : nullptr;
    BomPillButton *reveal = hasRoomForPills ? revealPill.data() : nullptr;
    const auto widthWith = [](BomPillButton *pill, int padding) {
        pill->setPillHeight(PillHeight, padding);
        return pill->sizeHint().width();
    };
    const struct
    {
        BomPillButton *pill;
        const QString &words;
    } labels[] = { { openWithPill, openWithLabel },
                   { reloadPill, reloadLabel },
                   { revealPill, revealLabel } };
    for (const auto &label : labels) {
        label.pill->setText(label.words);
        label.pill->setAccessibleName(label.words);
        label.pill->setToolTip(QString());
        label.pill->setLabelPointSize(PillPointSize);
        label.pill->setPillHeight(PillHeight, PillTextPadding);
    }
    bool stacked = false;
    if (first) {
        int padding = PillTextPadding;
        const auto rowWidth = [&]() {
            return widthWith(first, padding) + PillSpacing + widthWith(reveal, padding);
        };
        while (padding > MinimumPillTextPadding && rowWidth() > availableWidth)
            --padding;
        stacked = rowWidth() > availableWidth;
    }
    if (stacked || (!first && reveal)) {
        for (BomPillButton *pill : { first, reveal }) {
            if (!pill)
                continue;
            int padding = PillTextPadding;
            while (padding > MinimumPillTextPadding && widthWith(pill, padding) > availableWidth)
                --padding;
            qreal pointSize = PillPointSize;
            while (widthWith(pill, padding) > availableWidth
                   && pointSize - 0.5 >= MinimumPillPointSize) {
                pointSize -= 0.5;
                pill->setLabelPointSize(pointSize);
            }
            if (widthWith(pill, padding) > availableWidth)
                elidePill(pill, padding, pointSize, availableWidth);
        }
    }
    const QSize firstSize = first ? QSize(first->sizeHint().width(), PillHeight) : QSize();
    const QSize revealSize = reveal ? QSize(reveal->sizeHint().width(), PillHeight) : QSize();
    const int pillsWidth = !reveal ? 0
            : !first               ? revealSize.width()
            : stacked              ? qMax(firstSize.width(), revealSize.width())
                                   : firstSize.width() + PillSpacing + revealSize.width();
    const int pillsHeight = !reveal ? 0 : stacked ? 2 * PillHeight + PillSpacing : PillHeight;

    // Leave out the reason, then the title, until the block fits. The pills always stay.
    bool showsTitle = true;
    bool showsReason = true;
    const auto blockHeight = [&]() {
        int height = pillsHeight;
        if (showsReason)
            height += reasonSize.height() + (reveal ? ReasonToPills : 0);
        if (showsTitle)
            height += titleSize.height()
                    + (showsReason      ? TitleToReason
                               : reveal ? ReasonToPills
                                        : 0);
        return height;
    };
    if (blockHeight() > room)
        showsReason = false;
    if (blockHeight() > room && reveal)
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
    if (reveal) {
        const QPoint pillsOrigin =
                reveal->parentWidget() == this ? QPoint(0, y) : origin + QPoint(0, y);
        const auto centred = [&](const QSize &size, int top) {
            return QRect(pillsOrigin + QPoint(halfDown(contentWidth - size.width()), top), size);
        };
        if (!first) {
            reveal->setGeometry(centred(revealSize, 0));
        } else if (stacked) {
            first->setGeometry(centred(firstSize, 0));
            reveal->setGeometry(centred(revealSize, PillHeight + PillSpacing));
        } else {
            const QRect pills = centred(QSize(pillsWidth, PillHeight), 0);
            first->setGeometry(QRect(pills.topLeft(), firstSize));
            reveal->setGeometry(QRect(pills.topLeft() + QPoint(firstSize.width() + PillSpacing, 0),
                                      revealSize));
        }
    }
    updatePills();
    update();
}

void BomCantOpenView::elidePill(BomPillButton *pill, int padding, qreal pointSize, int width)
{
    // The words shortened to the room inside the pill, measured as the pill measures itself, then
    // shortened again by what the pill still overruns, if anything
    const QString words = pill->accessibleName();
    const QFontMetricsF metrics(BomTheme::font(pill, pointSize, 600, -0.005));
    qreal room = width - 2 * padding - 1;
    for (int attempt = 0; attempt < 4; ++attempt) {
        pill->setText(metrics.elidedText(words, Qt::ElideRight, qMax<qreal>(0, room)));
        const int overrun = pill->sizeHint().width() - width;
        if (overrun <= 0)
            break;
        room -= overrun;
    }
    pill->setToolTip(words);
}

void BomCantOpenView::setVisible(bool visible)
{
    QWidget::setVisible(visible);
    updatePills();
}

void BomCantOpenView::updatePills()
{
    // Where there is no room for even the smallest pill, none
    const bool shows = !isHidden() && hasRoomForPills;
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
    // As the empty window's words
    return BomTheme::usesDarkPaletteOn(backgroundColor);
}

void BomCantOpenView::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)

    const BomTheme::Palette colors = BomTheme::paletteFor(usesDarkPalette());
    // The reason in muted; on a colour of the user's own it steps up until it reads, as the empty
    // window's quiet text
    const QColor reasonColor = BomTheme::quietColorOn(backgroundColor);

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);

    // Wrapped at the width they were measured at, centred in the block
    const int textLeft = halfDown(width() - textWidth);
    if (!titleArea.isNull()) {
        painter.setFont(titleFont(this));
        painter.setPen(colors.ink);
        painter.drawText(QRect(textLeft, titleArea.top(), textWidth, titleArea.height()),
                         titleFlags, titleShown);
    }
    if (!reasonArea.isNull()) {
        painter.setFont(reasonFont(this));
        painter.setPen(reasonColor);
        painter.drawText(QRect(textLeft, reasonArea.top(), textWidth, reasonArea.height()),
                         reasonFlags, reasonShown);
    }
}

bool BomCantOpenView::event(QEvent *event)
{
    // The words measure differently in another font, or on a screen of another logical DPI: fit
    // the block again where it is
    switch (event->type()) {
    case QEvent::ApplicationFontChange:
    case QEvent::ScreenChangeInternal:
        relayout();
        break;
    default:
        break;
    }
    return QWidget::event(event);
}

void BomCantOpenView::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::LanguageChange)
        retranslate();
    else if (event->type() == QEvent::FontChange)
        relayout();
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
    openWithLabel = tr("Open in Another App");

    relayout();
}
