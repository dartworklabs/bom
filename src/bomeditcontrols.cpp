#include "bomeditcontrols.h"

#include "bomcontrols.h"
#include "bomglyphs.h"
#include "bomtheme.h"

#include <QAtomicInt>
#include <QCoreApplication>
#include <QHBoxLayout>
#include <QImageReader>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QScrollBar>
#include <QSpinBox>
#include <QStyledItemDelegate>
#include <QThreadPool>
#include <QVBoxLayout>
#include <QtMath>

namespace BomEdit {

// ---- Segmented -------------------------------------------------------------------------------

Segmented::Segmented(const QStringList &items, QWidget *parent) : QWidget(parent), items(items)
{
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_Hover);
    setAttribute(Qt::WA_MacShowFocusRect, false);
    setMouseTracking(true);
    setFont(BomTheme::font(13, 500, -0.005));
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    updateAccessibleText();
}

void Segmented::setItems(const QStringList &newItems)
{
    items = newItems;
    currentIndex = qBound(0, currentIndex, qMax(0, int(items.size()) - 1));
    updateAccessibleText();
    updateGeometry();
    update();
}

void Segmented::setCurrent(int index)
{
    if (index < 0 || index >= items.size() || index == currentIndex)
        return;
    currentIndex = index;
    updateAccessibleText();
    update();
    if (onChanged)
        onChanged(index);
}

void Segmented::updateAccessibleText()
{
    setAccessibleDescription(items.value(currentIndex));
}

QSize Segmented::sizeHint() const
{
    const QFontMetricsF metrics(font());
    qreal widest = 0;
    for (const QString &item : items)
        widest = qMax(widest, metrics.horizontalAdvance(item));
    // Equal segments, each as wide as the widest needs
    return { qCeil(widest + 28) * int(items.size()) + 4, 28 };
}

QRectF Segmented::segmentRect(int index) const
{
    const qreal width = (this->width() - 4.0) / qMax(1, int(items.size()));
    return { 2 + index * width, 2, width, height() - 4.0 };
}

void Segmented::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    const BomTheme::Palette t = BomTheme::palette();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF track = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setPen(Qt::NoPen);
    painter.setBrush(t.soft);
    painter.drawRoundedRect(track, 8, 8);
    for (int i = 0; i < items.size(); ++i) {
        const QRectF segment = segmentRect(i);
        if (i == currentIndex) {
            // A raised chip: a faint shadow under it in light
            if (!BomTheme::isDark()) {
                painter.setBrush(QColor(0, 0, 0, 14));
                painter.setPen(Qt::NoPen);
                painter.drawRoundedRect(segment.translated(0, 0.8), 6.5, 6.5);
            }
            painter.setBrush(t.chip);
            painter.setPen(QPen(t.wellEdge, 1));
            painter.drawRoundedRect(segment.adjusted(0.5, 0.5, -0.5, -0.5), 6.5, 6.5);
        } else if (i == hovered && isEnabled()) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(t.hover);
            painter.drawRoundedRect(segment.adjusted(1, 1, -1, -1), 6, 6);
        }
        painter.setFont(font());
        painter.setPen(!isEnabled() ? t.faint
                                    : (i == currentIndex || i == hovered ? t.ink : t.muted));
        painter.drawText(segment, Qt::AlignCenter,
                         painter.fontMetrics().elidedText(items.at(i), Qt::ElideRight,
                                                          qFloor(segment.width()) - 12));
    }
    if (BomControls::hasKeyboardFocus(this))
        BomControls::paintFocusRing(&painter, track, 8);
}

void Segmented::mousePressEvent(QMouseEvent *event)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QPointF position = event->position();
#else
    const QPointF position = event->localPos();
#endif
    for (int i = 0; i < items.size(); ++i) {
        if (segmentRect(i).contains(position)) {
            setCurrent(i);
            return;
        }
    }
}

void Segmented::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Left) {
        setCurrent(currentIndex - 1);
        return;
    }
    if (event->key() == Qt::Key_Right) {
        setCurrent(currentIndex + 1);
        return;
    }
    QWidget::keyPressEvent(event);
}

bool Segmented::event(QEvent *event)
{
    if (event->type() == QEvent::HoverMove || event->type() == QEvent::HoverLeave) {
        int next = -1;
        if (event->type() == QEvent::HoverMove) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            const QPointF position = static_cast<QHoverEvent *>(event)->position();
#else
            const QPointF position = static_cast<QHoverEvent *>(event)->posF();
#endif
            for (int i = 0; i < items.size(); ++i) {
                if (segmentRect(i).contains(position))
                    next = i;
            }
        }
        if (next != hovered) {
            hovered = next;
            update();
        }
    }
    return QWidget::event(event);
}

// ---- ChoiceRow -------------------------------------------------------------------------------

namespace {
constexpr int CheckSize = 14;
constexpr int CheckGap = 12;
} // namespace

ChoiceRow::ChoiceRow(const QString &text, QWidget *parent)
    : QAbstractButton(parent), label(new QLabel(text)), valueLabel(new QLabel)
{
    setCheckable(true);
    setAutoExclusive(true);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_MacShowFocusRect, false);
    setText(text);
    setFixedHeight(BomControls::RowHeight);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    label->setFont(rowFont());
    label->setAttribute(Qt::WA_TransparentForMouseEvents);
    valueLabel->setFont(valueFont());
    valueLabel->setProperty("bomMuted", true);
    valueLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
    valueLabel->setTextFormat(Qt::PlainText);
    // Inside a button a label would take the button's text colour; these keep the window's
    for (QLabel *each : { label, valueLabel })
        each->setForegroundRole(QPalette::WindowText);
    layout = new QHBoxLayout(this);
    layout->setContentsMargins(BomControls::RowInset, 0,
                               BomControls::RowInset + CheckSize + CheckGap, 0);
    layout->setSpacing(8);
    layout->addWidget(label);
    layout->addStretch(1);
    layout->addWidget(valueLabel);
    setAccessibleName(text);
}

void ChoiceRow::setValue(const QString &value)
{
    valueLabel->setText(value);
    setAccessibleDescription(value);
}

QString ChoiceRow::value() const
{
    return valueLabel->text();
}

void ChoiceRow::addControl(QWidget *control)
{
    // After the words and the controls before it, ahead of the stretch
    layout->insertWidget(layout->indexOf(valueLabel) - 1, control);
}

QSize ChoiceRow::sizeHint() const
{
    return { layout->sizeHint().width(), BomControls::RowHeight };
}

void ChoiceRow::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    const BomTheme::Palette t = BomTheme::palette();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    if (isChecked()) {
        const QRectF check(width() - BomControls::RowInset - CheckSize,
                           (height() - CheckSize) / 2.0, CheckSize, CheckSize);
        drawGlyph(painter, BomGlyph::Check, check, isEnabled() ? t.ink : t.faint, 1.8);
    }
    if (BomControls::hasKeyboardFocus(this))
        BomControls::paintFocusRing(&painter, QRectF(rect()).adjusted(4, 4, -4, -4), 7);
}

void ChoiceRow::checkStateSet()
{
    QAbstractButton::checkStateSet();
    update();
}

void ChoiceRow::nextCheckState()
{
    // A click chooses; it never unchooses
    setChecked(true);
}

// ---- ProgressLine ----------------------------------------------------------------------------

ProgressLine::ProgressLine(QWidget *parent) : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setFixedSize(sizeHint());
}

void ProgressLine::setProgress(int done, int total)
{
    const qreal next = total > 0 ? qBound<qreal>(0, qreal(done) / total, 1) : 0;
    if (qFuzzyCompare(next + 1, amount + 1))
        return;
    amount = next;
    update();
}

void ProgressLine::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    const BomTheme::Palette t = BomTheme::palette();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    const QRectF track(rect());
    const qreal radius = track.height() / 2;
    painter.setBrush(t.soft);
    painter.drawRoundedRect(track, radius, radius);
    if (amount > 0) {
        painter.setBrush(t.ink);
        painter.drawRoundedRect(QRectF(track.left(), track.top(),
                                       qMax(track.height(), track.width() * amount),
                                       track.height()),
                                radius, radius);
    }
}

// ---- Window ----------------------------------------------------------------------------------

Window::Window(QWidget *parent) : QDialog(parent)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowFlags(windowFlags() & ~Qt::WindowContextHelpButtonHint);
#ifdef Q_OS_MACOS
    // Slides down from the photo window's title bar
    setWindowFlag(Qt::Sheet);
#endif
    setWindowModality(Qt::WindowModal);
    QObject::connect(BomTheme::notifier(), &BomThemeNotifier::changed, this,
                     [this]() { applyTheme(); });
}

void Window::applyTheme()
{
    BomControls::themeWindow(this);
    update();
}

bool Window::event(QEvent *event)
{
    // ⌘W closes this window, not the photo window under it
    if (event->type() == QEvent::ShortcutOverride
        && static_cast<QKeyEvent *>(event)->matches(QKeySequence::Close)) {
        event->accept();
        return true;
    }
    return QDialog::event(event);
}

void Window::keyPressEvent(QKeyEvent *event)
{
    if (event->matches(QKeySequence::Close)) {
        reject();
        return;
    }
    QDialog::keyPressEvent(event);
}

// ---- Building blocks -------------------------------------------------------------------------

QFont rowFont()
{
    return BomTheme::font(13, 400, -0.005);
}

QFont valueFont()
{
    return BomTheme::font(13, 400, -0.005, true);
}

QLabel *heading(const QString &text)
{
    auto *label = new QLabel(text);
    label->setFont(BomTheme::font(12, 600));
    label->setProperty("bomMuted", true);
    label->setContentsMargins(BomControls::RowInset, 0, BomControls::RowInset, 6);
    return label;
}

QLabel *caption(const QString &text)
{
    auto *label = new QLabel(text);
    label->setFont(BomTheme::font(12, 400));
    label->setProperty("bomMuted", true);
    label->setWordWrap(true);
    label->setTextFormat(Qt::PlainText);
    label->setContentsMargins(BomControls::RowInset, 0, BomControls::RowInset, 0);
    return label;
}

QWidget *hairline()
{
    auto *line = new BomHairline;
    line->setFixedHeight(1);
    return line;
}

BomCard *card(QVBoxLayout **layout)
{
    auto *box = new BomCard;
    auto *rows = new QVBoxLayout(box);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setSpacing(1);
    if (layout)
        *layout = rows;
    return box;
}

QWidget *controlRow(const QString &text, QWidget *control, QLabel **labelOut)
{
    auto *row = new BomRow;
    auto *label = new QLabel(text);
    label->setFont(rowFont());
    label->setBuddy(control);
    control->setAccessibleName(text);
    auto *layout = new QHBoxLayout(row);
    const bool isPopup = qobject_cast<BomPopup *>(control) != nullptr;
    layout->setContentsMargins(BomControls::RowInset, 0, isPopup ? 5 : BomControls::RowInset, 0);
    layout->setSpacing(10);
    layout->addWidget(label);
    layout->addStretch(1);
    layout->addWidget(control);
    if (labelOut)
        *labelOut = label;
    return row;
}

BomPopup *popup(const QStringList &items)
{
    auto *box = new BomPopup;
    box->setFont(rowFont());
    box->addItems(items);
    return box;
}

QSpinBox *spinBox(int minimum, int maximum, int value)
{
    auto *box = new QSpinBox;
    box->setRange(minimum, maximum);
    box->setValue(value);
    box->setFont(valueFont());
    box->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    box->setButtonSymbols(QAbstractSpinBox::UpDownArrows);
    box->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    BomControls::applyStyle(box);
    return box;
}

QHBoxLayout *footerButtons(QPushButton **cancel, QPushButton **primary, const QString &cancelText,
                           const QString &mainText)
{
    auto *layout = new QHBoxLayout;
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);
    auto *cancelButton = new QPushButton(cancelText);
    cancelButton->setProperty("bomKind", QStringLiteral("secondary"));
    cancelButton->setAutoDefault(false);
    auto *mainButton = new QPushButton(mainText);
    mainButton->setProperty("bomKind", QStringLiteral("primary"));
    mainButton->setDefault(true);
    for (QPushButton *button : { cancelButton, mainButton }) {
        button->setFont(BomTheme::font(13, 600, -0.005));
        BomControls::applyStyle(button);
    }
    layout->addStretch(1);
    layout->addWidget(cancelButton);
    layout->addWidget(mainButton);
    *cancel = cancelButton;
    *primary = mainButton;
    return layout;
}

// ---- Rename… (PR 17) -------------------------------------------------------------------------

namespace {

QAtomicInt &quitting()
{
    static QAtomicInt flag;
    return flag;
}

} // namespace

QThreadPool *workerPool()
{
    static QThreadPool *const pool = []() {
        auto *threads = new QThreadPool;
        threads->setMaxThreadCount(3);
        return threads;
    }();
    return pool;
}

bool isQuitting()
{
    return quitting().loadRelaxed() != 0;
}

QObject *receiver()
{
    static QObject *const object = []() {
        auto *made = new QObject;
        if (QCoreApplication *app = QCoreApplication::instance()) {
            const auto stop = []() { quitting().storeRelaxed(1); };
            QObject::connect(app, &QCoreApplication::aboutToQuit, made, stop);
            QObject::connect(app, &QObject::destroyed, made, stop);
        }
        return made;
    }();
    return object;
}

// ---- TextField -------------------------------------------------------------------------------

TextField::TextField(QWidget *parent) : QWidget(parent), lineEdit(new QLineEdit(this))
{
    setAttribute(Qt::WA_Hover);
    lineEdit->setFrame(false);
    lineEdit->setAttribute(Qt::WA_MacShowFocusRect, false);
    lineEdit->setFont(rowFont());
    lineEdit->installEventFilter(this);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(10, 0, 10, 0);
    layout->addWidget(lineEdit);
    setFocusProxy(lineEdit);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    applyColors();
    QObject::connect(BomTheme::notifier(), &BomThemeNotifier::changed, this,
                     [this]() { applyColors(); });
}

void TextField::applyColors()
{
    // The chip is drawn here; the line edit inside stays clear, its words in ink
    const BomTheme::Palette t = BomTheme::palette();
    QPalette palette = lineEdit->palette();
    for (const auto group : { QPalette::Active, QPalette::Inactive, QPalette::Disabled })
        palette.setColor(group, QPalette::Base, Qt::transparent);
    palette.setColor(QPalette::Active, QPalette::Text, t.ink);
    palette.setColor(QPalette::Inactive, QPalette::Text, t.ink);
    palette.setColor(QPalette::Disabled, QPalette::Text, t.faint);
    lineEdit->setPalette(palette);
    update();
}

QSize TextField::sizeHint() const
{
    return { 180, 28 };
}

bool TextField::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == lineEdit
        && (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut))
        update();
    return QWidget::eventFilter(watched, event);
}

void TextField::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    const BomTheme::Palette t = BomTheme::palette();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool hover = underMouse() && isEnabled();
    painter.setPen(QPen(hover ? t.edge : t.wellEdge, 1));
    painter.setBrush(t.chip);
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);
    if (lineEdit->hasFocus())
        BomControls::paintFocusRing(&painter, QRectF(rect()), 7);
}

// ---- PreviewList -----------------------------------------------------------------------------

namespace {

void drawArrow(QPainter &painter, const QPointF &centre, const QColor &color)
{
    painter.save();
    painter.setPen(QPen(color, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    painter.drawLine(QPointF(centre.x() - 5, centre.y()), QPointF(centre.x() + 5, centre.y()));
    QPainterPath head;
    head.moveTo(centre.x() + 1.5, centre.y() - 3.5);
    head.lineTo(centre.x() + 5, centre.y());
    head.lineTo(centre.x() + 1.5, centre.y() + 3.5);
    painter.drawPath(head);
    painter.restore();
}

QFont listFont(const QWidget *list)
{
    return BomTheme::font(list, 13, 400, -0.005, true);
}

QFont tagFont(const QWidget *list)
{
    return BomTheme::font(list, 11, 600);
}

class PreviewDelegate : public QStyledItemDelegate
{
public:
    explicit PreviewDelegate(PreviewList *list) : QStyledItemDelegate(list), list(list) { }

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        Q_UNUSED(index)
        return { option.rect.width(), list->rowHeight() };
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        if (index.row() < 0 || index.row() >= list->rows().size())
            return;
        const BomTheme::Palette t = BomTheme::palette();
        const QRect row = option.rect;
        const PreviewList::Row &data = list->rows().at(index.row());
        const PreviewList::RowLayout layout = list->rowLayout(row, data.state);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        // Hairlines between lines, inset as on the cards
        if (index.row() > 0) {
            painter->fillRect(QRect(row.left() + BomControls::RowInset, row.top(),
                                    row.width() - 2 * BomControls::RowInset, 1),
                              t.hairline);
        }
        if (list->hasThumbnails()) {
            const QImage thumb = list->thumbnailFor(data);
            QPainterPath clip;
            clip.addRoundedRect(layout.thumbnail, 5, 5);
            painter->setClipPath(clip);
            if (!thumb.isNull())
                painter->drawImage(layout.thumbnail, thumb);
            else
                painter->fillRect(layout.thumbnail, t.soft);
            painter->setClipping(false);
            painter->setPen(QPen(t.wellEdge, 1));
            painter->setBrush(Qt::NoBrush);
            painter->drawRoundedRect(layout.thumbnail.adjusted(0.5, 0.5, -0.5, -0.5), 5, 5);
        }
        const QFont font = listFont(list);
        painter->setFont(font);
        const QFontMetrics metrics(font);
        painter->setPen(t.muted);
        painter->drawText(
                layout.oldText, Qt::AlignLeft | Qt::AlignVCenter,
                metrics.elidedText(data.oldText, Qt::ElideMiddle, qFloor(layout.oldText.width())));
        const bool quiet =
                data.state == PreviewList::State::Same || data.state == PreviewList::State::Pending;
        drawArrow(*painter, layout.arrow.center(), quiet ? t.faint : t.muted);

        QString newText = data.newText;
        if (data.state == PreviewList::State::Clashes && !list->clashTag().isEmpty()) {
            // An ink tag at the end: no warning colour, as nowhere else in Bom
            painter->setPen(Qt::NoPen);
            painter->setBrush(t.ink);
            painter->drawRoundedRect(layout.tag, layout.tag.height() / 2, layout.tag.height() / 2);
            painter->setPen(t.canvas);
            painter->setFont(tagFont(list));
            painter->drawText(layout.tag, Qt::AlignCenter, list->clashTag());
            painter->setFont(font);
        }
        if (data.state == PreviewList::State::Same) {
            painter->setPen(t.faint);
            newText = list->sameText().isEmpty() ? data.newText : list->sameText();
        } else if (data.state == PreviewList::State::Pending) {
            painter->setPen(t.faint);
            newText = QStringLiteral("…");
        } else {
            painter->setPen(t.ink);
            if (data.state == PreviewList::State::Clashes) {
                QFont strong = font;
                strong.setWeight(QFont::DemiBold);
                painter->setFont(strong);
            }
        }
        painter->drawText(layout.newText, Qt::AlignLeft | Qt::AlignVCenter,
                          painter->fontMetrics().elidedText(newText, Qt::ElideMiddle,
                                                            qFloor(layout.newText.width())));
        painter->restore();
    }

private:
    PreviewList *list;
};

} // namespace

PreviewList::PreviewList(QWidget *parent) : QListWidget(parent)
{
    setFrameShape(QFrame::NoFrame);
    setProperty("bomOnCard", true);
    setSelectionMode(QAbstractItemView::NoSelection);
    setFocusPolicy(Qt::NoFocus);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setUniformItemSizes(true);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setItemDelegate(new PreviewDelegate(this));
    setAttribute(Qt::WA_MacShowFocusRect, false);
    BomControls::applyStyle(this);
    // Thumbnails come back through it, made here on the GUI thread
    receiver();
}

void PreviewList::setThumbnails(bool shown)
{
    if (withThumbnails == shown)
        return;
    withThumbnails = shown;
    const QList<Row> same = listRows;
    setRows(same);
}

int PreviewList::rowHeight() const
{
    return withThumbnails ? ThumbnailRowHeight : PlainRowHeight;
}

void PreviewList::setClashTag(const QString &text)
{
    tagText = text;
    viewport()->update();
}

void PreviewList::setSameText(const QString &text)
{
    unchangedText = text;
    viewport()->update();
}

PreviewList::RowLayout PreviewList::rowLayout(const QRect &row, State state) const
{
    RowLayout layout;
    qreal left = row.left() + BomControls::RowInset;
    if (withThumbnails) {
        layout.thumbnail = QRectF(left, row.top() + (row.height() - ThumbnailSize) / 2.0,
                                  ThumbnailSize, ThumbnailSize);
        left += ThumbnailSize + 10;
    }
    const qreal right = row.right() + 1 - BomControls::RowInset;
    // The old names in the first 38%, the arrow just before the new names
    const qreal middle = left + (right - left) * 0.38;
    layout.oldText = QRectF(left, row.top(), middle - left - 14, row.height());
    layout.arrow = QRectF(middle - 12, row.top(), 14, row.height());
    layout.newText = QRectF(middle + 8, row.top(), right - middle - 8, row.height());
    if (state == State::Clashes && !tagText.isEmpty()) {
        const qreal tagWidth =
                qCeil(QFontMetricsF(tagFont(this)).horizontalAdvance(tagText)) + 12.0;
        layout.tag = QRectF(right - tagWidth, row.top() + (row.height() - 18) / 2.0, tagWidth, 18);
        layout.newText.setRight(layout.tag.left() - 8);
    }
    return layout;
}

void PreviewList::setRows(const QList<Row> &rows)
{
    const int scroll = verticalScrollBar() ? verticalScrollBar()->value() : 0;
    listRows = rows;
    // Items for the view and for screen readers; the delegate draws from listRows
    while (count() > listRows.size())
        delete takeItem(count() - 1);
    while (count() < listRows.size())
        new QListWidgetItem(this);
    for (int i = 0; i < listRows.size(); ++i) {
        const Row &row = listRows.at(i);
        QListWidgetItem *listItem = item(i);
        listItem->setData(Qt::AccessibleTextRole,
                          row.oldText + QStringLiteral(" → ")
                                  + (row.state == State::Same ? row.oldText : row.newText));
        listItem->setSizeHint(QSize(0, rowHeight()));
    }
    if (verticalScrollBar())
        verticalScrollBar()->setValue(scroll);
    viewport()->update();
}

QImage PreviewList::thumbnailFor(const Row &row)
{
    const QString key = row.thumbnailKey;
    const auto found = thumbnails.constFind(key);
    if (found != thumbnails.constEnd())
        return found.value();
    if (key.isEmpty() || row.path.isEmpty() || requested.contains(key))
        return {};
    requested.insert(key);
    const qreal ratio = qBound<qreal>(1, devicePixelRatioF(), 3);
    const int side = qCeil(ThumbnailSize * ratio);
    const QPointer<PreviewList> guard(this);
    const QString path = row.path;
    workerPool()->start([guard, key, path, side]() {
        if (isQuitting())
            return;
        const QImage image = thumbnail(path, QSize(side, side), true);
        if (isQuitting())
            return;
        QMetaObject::invokeMethod(
                receiver(),
                [guard, key, image]() {
                    if (guard)
                        guard->thumbnailRead(key, image);
                },
                Qt::QueuedConnection);
    });
    return {};
}

void PreviewList::thumbnailRead(const QString &key, const QImage &image)
{
    thumbnails.insert(key, image);
    viewport()->update();
}

QImage thumbnail(const QString &path, const QSize &box, bool fill)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    const bool swaps = reader.transformation() & QImageIOHandler::TransformationRotate90;
    QSize shown = reader.size();
    if (swaps)
        shown.transpose();
    if (shown.isEmpty() || box.isEmpty())
        return {};
    const QSize scaled =
            shown.scaled(box, fill ? Qt::KeepAspectRatioByExpanding : Qt::KeepAspectRatio);
    // The reader scales before it turns the photo
    reader.setScaledSize(swaps ? scaled.transposed() : scaled);
    QImage image = reader.read();
    if (image.isNull())
        return {};
    if (fill && image.size() != box) {
        const QRect crop((image.width() - box.width()) / 2, (image.height() - box.height()) / 2,
                         box.width(), box.height());
        image = image.copy(crop);
    }
    return image;
}

} // namespace BomEdit
