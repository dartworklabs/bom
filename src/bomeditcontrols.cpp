#include "bomeditcontrols.h"

#include "bomcontrols.h"
#include "bomglyphs.h"
#include "bomtheme.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSpinBox>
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

} // namespace BomEdit
