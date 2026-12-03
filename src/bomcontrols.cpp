#include "bomcontrols.h"
#include "bomtheme.h"

#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProxyStyle>
#include <QScrollBar>
#include <QStyleFactory>
#include <QStyleOption>
#include <QtMath>

namespace {

constexpr int SwitchWidth = 30;
constexpr int SwitchHeight = 18;
// Room around a lone switch for its focus ring
constexpr int SwitchMargin = 3;
// Between a row's text and its switch or check
constexpr int TrailingGap = 16;
constexpr int CheckSize = 14;
// A plain popup: the value starts this far in, and the chevrons take this much on the right
constexpr int PopupValueLeft = 6;
constexpr int PopupChevronArea = 24;
constexpr int ControlHeight = 28;

// Drops mnemonics: "(&X)" as CJK translations write them, then a single "&" ("&&" is an "&")
QString withoutMnemonic(const QString &text)
{
    QString result;
    result.reserve(text.size());
    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (c == u'(' && i + 3 < text.size() && text.at(i + 1) == u'&' && text.at(i + 2) != u'&'
            && text.at(i + 3) == u')') {
            while (!result.isEmpty() && result.back().isSpace())
                result.chop(1);
            i += 3;
            continue;
        }
        if (c == u'&') {
            if (i + 1 < text.size() && text.at(i + 1) == u'&') {
                result += u'&';
                ++i;
            }
            continue;
        }
        result += c;
    }
    return result;
}

int textWidth(const QFont &font, const QString &text)
{
    return qCeil(QFontMetricsF(font).horizontalAdvance(text));
}

void paintCard(QPainter *painter, const QRectF &rect)
{
    const BomTheme::Palette t = BomTheme::palette();
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(QPen(t.wellEdge, 1));
    painter->setBrush(t.well);
    painter->drawRoundedRect(rect.adjusted(0.5, 0.5, -0.5, -0.5), BomControls::CardRadius,
                             BomControls::CardRadius);
    painter->restore();
}

QString buttonKind(const QWidget *widget)
{
    return widget ? widget->property("bomKind").toString() : QString();
}

// Fusion underneath, so these controls draw the same on every platform
class BomStyle : public QProxyStyle
{
public:
    BomStyle() : QProxyStyle(QStyleFactory::create(QStringLiteral("Fusion"))) { }

    int pixelMetric(PixelMetric metric, const QStyleOption *option,
                    const QWidget *widget) const override
    {
        switch (metric) {
        case PM_DefaultFrameWidth:
        case PM_SpinBoxFrameWidth:
        case PM_ButtonShiftHorizontal:
        case PM_ButtonShiftVertical:
        case PM_ButtonDefaultIndicator:
            return 0;
        case PM_ScrollBarExtent:
            return 10;
        case PM_ScrollBarSliderMin:
            return 32;
        default:
            return QProxyStyle::pixelMetric(metric, option, widget);
        }
    }

    int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget,
                  QStyleHintReturn *returnData) const override
    {
        switch (hint) {
        case SH_DialogButtonBox_ButtonsHaveIcons:
        case SH_UnderlineShortcut:
            return 0;
#ifdef Q_OS_MACOS
        case SH_DialogButtonLayout:
            // The order the Cocoa platform gives, whatever the platform plugin
            return QDialogButtonBox::MacLayout;
#endif
        default:
            return QProxyStyle::styleHint(hint, option, widget, returnData);
        }
    }

    QSize sizeFromContents(ContentsType type, const QStyleOption *option, const QSize &contents,
                           const QWidget *widget) const override
    {
        switch (type) {
        case CT_PushButton: {
            const QString kind = buttonKind(widget);
            int width = contents.width() + (kind == QLatin1String("swatch") ? 36 : 32);
            // The buttons of a button box are at least this wide, as macOS's are
            if (widget && qobject_cast<const QDialogButtonBox *>(widget->parentWidget()))
                width = qMax(width, 76);
            return { width, ControlHeight };
        }
        case CT_SpinBox:
            return { contents.width() + 10 + 22, ControlHeight };
        default:
            return QProxyStyle::sizeFromContents(type, option, contents, widget);
        }
    }

    QRect subControlRect(ComplexControl control, const QStyleOptionComplex *option, SubControl sub,
                         const QWidget *widget) const override
    {
        if (control == CC_ScrollBar) {
            // A thin thumb and no arrows
            const auto *bar = qstyleoption_cast<const QStyleOptionSlider *>(option);
            if (bar) {
                const QRect r = option->rect;
                const bool horizontal = bar->orientation == Qt::Horizontal;
                const int length = horizontal ? r.width() : r.height();
                const int range = bar->maximum - bar->minimum;
                int thumbLength = length;
                if (range > 0) {
                    thumbLength = int(qint64(length) * bar->pageStep / (range + bar->pageStep));
                    thumbLength = qBound(qMin(32, length), thumbLength, length);
                }
                const int start =
                        sliderPositionFromValue(bar->minimum, bar->maximum, bar->sliderPosition,
                                                length - thumbLength, bar->upsideDown);
                const QRect thumb = horizontal
                        ? QRect(r.left() + start, r.top(), thumbLength, r.height())
                        : QRect(r.left(), r.top() + start, r.width(), thumbLength);
                switch (sub) {
                case SC_ScrollBarSlider:
                    return thumb;
                case SC_ScrollBarGroove:
                    return r;
                case SC_ScrollBarAddLine:
                case SC_ScrollBarSubLine:
                    return {};
                case SC_ScrollBarSubPage:
                    return horizontal ? QRect(r.left(), r.top(), start, r.height())
                                      : QRect(r.left(), r.top(), r.width(), start);
                case SC_ScrollBarAddPage:
                    return horizontal ? QRect(thumb.right() + 1, r.top(), r.right() - thumb.right(),
                                              r.height())
                                      : QRect(r.left(), thumb.bottom() + 1, r.width(),
                                              r.bottom() - thumb.bottom());
                default:
                    break;
                }
            }
        }
        if (control == CC_SpinBox) {
            const QRect r = option->rect;
            const int column = 18;
            switch (sub) {
            case SC_SpinBoxFrame:
                return r;
            case SC_SpinBoxEditField:
                return { r.left() + 10, r.top(), r.width() - 10 - column - 2, r.height() };
            case SC_SpinBoxUp:
                return { r.right() - column, r.top() + 3, column - 2, r.height() / 2 - 3 };
            case SC_SpinBoxDown:
                return { r.right() - column, r.center().y() + 1, column - 2, r.height() / 2 - 3 };
            default:
                break;
            }
        }
        return QProxyStyle::subControlRect(control, option, sub, widget);
    }

    void drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter,
                       const QWidget *widget) const override
    {
        switch (element) {
        case PE_FrameFocusRect:
        case PE_FrameDefaultButton:
        case PE_FrameLineEdit:
        case PE_Frame:
            return;
        case PE_PanelLineEdit:
            // The text field inside a spin box sits on the spin box's own chip
            if (widget && qobject_cast<const QAbstractSpinBox *>(widget->parentWidget()))
                return;
            break;
        default:
            break;
        }
        QProxyStyle::drawPrimitive(element, option, painter, widget);
    }

    void drawControl(ControlElement element, const QStyleOption *option, QPainter *painter,
                     const QWidget *widget) const override
    {
        if (element != CE_PushButton) {
            QProxyStyle::drawControl(element, option, painter, widget);
            return;
        }
        const auto *button = qstyleoption_cast<const QStyleOptionButton *>(option);
        if (!button) {
            QProxyStyle::drawControl(element, option, painter, widget);
            return;
        }
        const BomTheme::Palette t = BomTheme::palette();
        const bool enabled = option->state & State_Enabled;
        const bool hover = enabled && (option->state & State_MouseOver);
        const bool down = option->state & State_Sunken;
        const QString kind = buttonKind(widget);
        const QRectF r = QRectF(button->rect).adjusted(0.5, 0.5, -0.5, -0.5);
        const qreal radius = r.height() / 2;
        const QString text = withoutMnemonic(button->text);

        QColor fill;
        QColor ink = enabled ? t.ink : t.faint;
        if (kind == QLatin1String("text")) {
            fill = hover || down ? t.hover : QColor(Qt::transparent);
            ink = enabled ? t.muted : t.faint;
        } else if (kind == QLatin1String("primary") && enabled) {
            fill = t.ink;
            if (hover || down)
                fill = BomTheme::isDark() ? QColor(0xFF, 0xFF, 0xFF) : QColor(0x2A, 0x2A, 0x2A);
            ink = t.canvas;
        } else {
            fill = hover || down ? t.softHover : t.soft;
            if (!enabled)
                fill.setAlphaF(fill.alphaF() * 0.6);
        }

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setFont(widget ? widget->font() : painter->font());
        painter->setPen(Qt::NoPen);
        painter->setBrush(fill);
        painter->drawRoundedRect(r, radius, radius);
        if (kind == QLatin1String("swatch")) {
            // The colour is the button's icon
            const QImage swatch = button->icon.pixmap(16, 16).toImage();
            const QColor color = swatch.isNull()
                    ? t.muted
                    : swatch.pixelColor(swatch.width() / 2, swatch.height() / 2);
            const QRectF dot(r.left() + 8, r.center().y() - 7, 14, 14);
            if (!enabled)
                painter->setOpacity(0.4);
            painter->setBrush(color);
            painter->setPen(QPen(t.wellEdge, 1));
            painter->drawEllipse(dot);
            painter->setOpacity(1);
            painter->setPen(ink);
            painter->drawText(
                    QRectF(dot.right() + 6, r.top(), r.right() - 10 - dot.right() - 6, r.height()),
                    Qt::AlignLeft | Qt::AlignVCenter, text);
        } else {
            painter->setPen(ink);
            painter->drawText(r, Qt::AlignCenter, text);
        }
        painter->restore();
        if ((option->state & State_HasFocus) && (option->state & State_KeyboardFocusChange))
            BomControls::paintFocusRing(painter, r, radius);
    }

    void drawComplexControl(ComplexControl control, const QStyleOptionComplex *option,
                            QPainter *painter, const QWidget *widget) const override
    {
        if (control == CC_ScrollBar) {
            const auto *bar = qstyleoption_cast<const QStyleOptionSlider *>(option);
            if (!bar || bar->maximum <= bar->minimum)
                return;
            const bool hover = (option->state & State_Enabled) && (option->state & State_MouseOver);
            QColor thumbColor = BomTheme::palette().ink;
            thumbColor.setAlphaF(hover ? 0.35 : 0.2);
            const QRectF thumb = subControlRect(CC_ScrollBar, option, SC_ScrollBarSlider, widget);
            const QRectF thin = bar->orientation == Qt::Horizontal
                    ? thumb.adjusted(2, 2.5, -2, -2.5)
                    : thumb.adjusted(2.5, 2, -2.5, -2);
            const qreal radius = qMin(thin.width(), thin.height()) / 2;
            painter->save();
            painter->setRenderHint(QPainter::Antialiasing);
            painter->setPen(Qt::NoPen);
            painter->setBrush(thumbColor);
            painter->drawRoundedRect(thin, radius, radius);
            painter->restore();
            return;
        }
        const auto *spin = qstyleoption_cast<const QStyleOptionSpinBox *>(option);
        if (control != CC_SpinBox || !spin) {
            QProxyStyle::drawComplexControl(control, option, painter, widget);
            return;
        }
        const BomTheme::Palette t = BomTheme::palette();
        const bool enabled = option->state & State_Enabled;
        const bool hover = enabled && (option->state & State_MouseOver);
        const QRectF r = QRectF(option->rect).adjusted(0.5, 0.5, -0.5, -0.5);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        if (!enabled)
            painter->setOpacity(0.5);
        painter->setBrush(t.chip);
        painter->setPen(QPen(hover ? t.edge : t.wellEdge, 1));
        painter->drawRoundedRect(r, 7, 7);
        const QRect up = subControlRect(CC_SpinBox, option, SC_SpinBoxUp, widget);
        const QRect down = subControlRect(CC_SpinBox, option, SC_SpinBoxDown, widget);
        const QColor upColor =
                enabled && (spin->stepEnabled & QAbstractSpinBox::StepUpEnabled) ? t.ink : t.faint;
        const QColor downColor = enabled && (spin->stepEnabled & QAbstractSpinBox::StepDownEnabled)
                ? t.ink
                : t.faint;
        drawGlyph(*painter, BomGlyph::ChevronUp,
                  QRectF(up.center().x() - 5, up.bottom() - 9, 10, 10), upColor, 1.5);
        drawGlyph(*painter, BomGlyph::ChevronDown,
                  QRectF(down.center().x() - 5, down.top(), 10, 10), downColor, 1.5);
        painter->restore();
        // Typing goes there, so the ring shows for any focus
        if (option->state & State_HasFocus)
            BomControls::paintFocusRing(painter, r, 7);
    }

    void polish(QWidget *widget) override
    {
        QProxyStyle::polish(widget);
        if (qobject_cast<QAbstractButton *>(widget) || qobject_cast<QAbstractSpinBox *>(widget)
            || qobject_cast<QScrollBar *>(widget))
            widget->setAttribute(Qt::WA_Hover);
    }
};

// macOS draws its own thin scroll bars that hide when not in use; elsewhere Bom draws thin ones
bool appStyleIsMac()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 1, 0)
    const QString name = QApplication::style()->name();
#else
    const QString name = QApplication::style()->objectName();
#endif
    return name.compare(QLatin1String("macos"), Qt::CaseInsensitive) == 0
            || name.compare(QLatin1String("macintosh"), Qt::CaseInsensitive) == 0;
}

QStyle *bomStyle()
{
    static QPointer<QStyle> style;
    if (!style) {
        style = new BomStyle;
        // Lives as long as the application
        style->setParent(QCoreApplication::instance());
    }
    return style;
}

#ifdef Q_OS_MACOS
// The platform's own style, asking for macOS's native list for a popup: the stock style leaves
// that to the common style, which says no, so QComboBox would show Qt's own list
class NativePopupStyle : public QProxyStyle
{
public:
    int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget,
                  QStyleHintReturn *returnData) const override
    {
        switch (hint) {
        case SH_ComboBox_Popup:
        case SH_ComboBox_UseNativePopup:
            return 1;
        default:
            return QProxyStyle::styleHint(hint, option, widget, returnData);
        }
    }
};

QStyle *nativePopupStyle()
{
    static QPointer<QStyle> style;
    if (!style) {
        style = new NativePopupStyle;
        style->setParent(QCoreApplication::instance());
    }
    return style;
}
#endif

// Where a cell's key caps go, right-aligned, as many as fit; elided is set when some don't
QVector<QRectF> capRectsFor(const QRect &cell, const QStringList &caps, int inset, bool *elided)
{
    const QFontMetricsF metrics(BomTheme::font(12, 500));
    const qreal height = 22;
    const qreal top = cell.top() + (cell.height() - height) / 2;
    const qreal left = cell.left() + 4;
    QVector<QRectF> rects;
    qreal x = cell.right() + 1 - inset;
    bool dropped = false;
    for (int i = caps.count() - 1; i >= 0; --i) {
        const qreal width = qMax<qreal>(22, qCeil(metrics.horizontalAdvance(caps.at(i))) + 14);
        // Room is kept for a "…" cap when the ones before it don't all fit
        const qreal reserve = i > 0 ? 22 + 6 : 0;
        if (x - width - reserve < left && !(i == 0 && x - width >= left)) {
            dropped = true;
            break;
        }
        rects.prepend(QRectF(x - width, top, width, height));
        x -= width + 6;
    }
    if (elided)
        *elided = dropped;
    return rects;
}

// Draws one item of the sidebar
class SidebarDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        Q_UNUSED(index)
        return { option.rect.width(), BomSidebar::ItemHeight + BomSidebar::ItemGap };
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        const BomTheme::Palette t = BomTheme::palette();
        const bool selected = option.state & QStyle::State_Selected;
        const bool hover = option.state & QStyle::State_MouseOver;
        const QRectF r =
                QRectF(option.rect)
                        .adjusted(0, BomSidebar::ItemGap / 2.0, 0, -BomSidebar::ItemGap / 2.0);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(Qt::NoPen);
        if (selected) {
            painter->setBrush(t.softHover);
            painter->drawRoundedRect(r, 7, 7);
        } else if (hover) {
            painter->setBrush(t.hover);
            painter->drawRoundedRect(r, 7, 7);
        }
        const auto glyph = static_cast<BomGlyph>(index.data(Qt::UserRole).toInt());
        drawGlyph(*painter, glyph, QRectF(r.left() + 9, r.center().y() - 8, 16, 16),
                  selected ? t.ink : t.muted, 1.5);
        painter->setPen(t.ink);
        painter->setFont(BomTheme::font(13, 500, -0.005));
        const QRectF textRect = r.adjusted(34, 0, -8, 0);
        painter->drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter,
                          painter->fontMetrics().elidedText(index.data().toString(), Qt::ElideRight,
                                                            qFloor(textRect.width())));
        painter->restore();
        const auto *view = qobject_cast<const QAbstractItemView *>(option.widget);
        if ((option.state & QStyle::State_HasFocus) && view && BomControls::hasKeyboardFocus(view))
            BomControls::paintFocusRing(painter, r, 7);
    }
};

} // namespace

void BomControls::themeWindow(QWidget *window)
{
    const BomTheme::Palette t = BomTheme::palette();
    QPalette palette = QApplication::palette();
    const auto setRole = [&palette](QPalette::ColorRole role, const QColor &color,
                                    const QColor &disabledColor) {
        palette.setColor(QPalette::Active, role, color);
        palette.setColor(QPalette::Inactive, role, color);
        palette.setColor(QPalette::Disabled, role, disabledColor);
    };
    setRole(QPalette::Window, t.canvas, t.canvas);
    setRole(QPalette::Base, t.canvas, t.canvas);
    setRole(QPalette::AlternateBase, t.canvas, t.canvas);
    setRole(QPalette::Button, t.soft, t.soft);
    setRole(QPalette::WindowText, t.ink, t.faint);
    setRole(QPalette::Text, t.ink, t.faint);
    setRole(QPalette::ButtonText, t.ink, t.faint);
    setRole(QPalette::Highlight, t.softHover, t.softHover);
    setRole(QPalette::HighlightedText, t.ink, t.faint);
#if QT_VERSION >= QT_VERSION_CHECK(5, 12, 0)
    setRole(QPalette::PlaceholderText, t.faint, t.faint);
#endif
    window->setPalette(palette);

    QPalette muted = palette;
    muted.setColor(QPalette::Active, QPalette::WindowText, t.muted);
    muted.setColor(QPalette::Inactive, QPalette::WindowText, t.muted);
    QPalette onCard = palette;
    for (const QPalette::ColorRole role : { QPalette::Base, QPalette::Window, QPalette::Highlight })
        onCard.setColor(role, Qt::transparent);

    const auto children = window->findChildren<QWidget *>();
    for (QWidget *child : children) {
        if (child->property("bomMuted").toBool())
            child->setPalette(muted);
        else if (child->property("bomOnCard").toBool())
            child->setPalette(onCard);
        child->update();
    }
    window->update();
}

void BomControls::applyStyle(QWidget *widget)
{
    if (!widget)
        return;
    QStyle *style = bomStyle();
    if (auto *area = qobject_cast<QAbstractScrollArea *>(widget)) {
        // Only its scroll bars, and those only where the platform's aren't thin already
        if (!appStyleIsMac()) {
            area->verticalScrollBar()->setStyle(style);
            area->horizontalScrollBar()->setStyle(style);
        }
        return;
    }
    widget->setStyle(style);
    if (auto *box = qobject_cast<QDialogButtonBox *>(widget)) {
        const auto buttons = box->buttons();
        for (QAbstractButton *button : buttons)
            button->setStyle(style);
    }
    if (qobject_cast<QAbstractSpinBox *>(widget)) {
        widget->setAttribute(Qt::WA_MacShowFocusRect, false);
        const auto edits = widget->findChildren<QLineEdit *>();
        for (QLineEdit *edit : edits) {
            edit->setStyle(style);
            edit->setFrame(false);
            edit->setAttribute(Qt::WA_MacShowFocusRect, false);
        }
    }
}

void BomControls::paintFocusRing(QPainter *painter, const QRectF &rect, qreal radius)
{
    QColor ring = BomTheme::palette().ink;
    ring.setAlphaF(0.85);
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(QPen(ring, 1.5));
    painter->setBrush(Qt::NoBrush);
    painter->drawRoundedRect(rect.adjusted(0.75, 0.75, -0.75, -0.75), qMax<qreal>(0, radius - 0.75),
                             qMax<qreal>(0, radius - 0.75));
    painter->restore();
}

bool BomControls::hasKeyboardFocus(const QWidget *widget)
{
    return widget && widget->hasFocus() && widget->window()
            && widget->window()->testAttribute(Qt::WA_KeyboardFocusChange);
}

// BomCard

BomCard::BomCard(QWidget *parent) : QWidget(parent) { }

void BomCard::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    QPainter painter(this);
    paintCard(&painter, QRectF(rect()));

    const QLayout *rows = layout();
    if (!rows)
        return;
    const QColor hairline = BomTheme::palette().hairline;
    const QWidget *previous = nullptr;
    for (int i = 0; i < rows->count(); ++i) {
        const QWidget *row = rows->itemAt(i)->widget();
        if (!row || row->isHidden())
            continue;
        if (previous) {
            // In the gap between the two rows, or on the top of this one if they touch
            const int y = qMin(previous->geometry().bottom() + 1, row->geometry().top());
            painter.fillRect(
                    QRect(BomControls::RowInset, y, width() - 2 * BomControls::RowInset, 1),
                    hairline);
        }
        previous = row;
    }
}

// BomHairline

BomHairline::BomHairline(QWidget *parent) : QWidget(parent) { }

void BomHairline::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    QPainter painter(this);
    const QColor hairline = BomTheme::palette().hairline;
    if (width() >= height())
        painter.fillRect(QRect(0, 0, width(), 1), hairline);
    else
        painter.fillRect(QRect(0, 0, 1, height()), hairline);
}

// BomRow

BomRow::BomRow(QWidget *parent) : QWidget(parent)
{
    setFixedHeight(BomControls::RowHeight);
}

void BomRow::setClickTarget(QAbstractButton *button)
{
    clickTarget = button;
}

void BomRow::mousePressEvent(QMouseEvent *event)
{
    pressed = clickTarget && event->button() == Qt::LeftButton;
    if (pressed) {
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void BomRow::mouseReleaseEvent(QMouseEvent *event)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QPoint position = event->position().toPoint();
#else
    const QPoint position = event->pos();
#endif
    const bool click = pressed && event->button() == Qt::LeftButton && rect().contains(position);
    pressed = false;
    if (click && clickTarget && clickTarget->isEnabled()) {
        clickTarget->setFocus(Qt::MouseFocusReason);
        clickTarget->click();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

// BomSwitch

BomSwitch::BomSwitch(QWidget *parent) : QCheckBox(parent)
{
    setAttribute(Qt::WA_MacShowFocusRect, false);
}

BomSwitch::BomSwitch(const QString &text, QWidget *parent) : BomSwitch(parent)
{
    setText(text);
}

QSize BomSwitch::sizeHint() const
{
    if (text().isEmpty())
        return { SwitchWidth + 2 * SwitchMargin, SwitchHeight + 2 * SwitchMargin };
    return { BomControls::RowInset + textWidth(font(), withoutMnemonic(text())) + TrailingGap
                     + SwitchWidth + BomControls::RowInset,
             BomControls::RowHeight };
}

QSize BomSwitch::minimumSizeHint() const
{
    return sizeHint();
}

QRect BomSwitch::trackRect() const
{
    const int right = text().isEmpty() ? SwitchMargin : BomControls::RowInset;
    return { width() - right - SwitchWidth, (height() - SwitchHeight) / 2, SwitchWidth,
             SwitchHeight };
}

bool BomSwitch::hitButton(const QPoint &pos) const
{
    // The whole row
    return rect().contains(pos);
}

void BomSwitch::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    const BomTheme::Palette t = BomTheme::palette();
    const bool enabled = isEnabled();
    const bool on = checkState() != Qt::Unchecked;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    const QRectF track = trackRect();
    if (!text().isEmpty()) {
        const QRect textRect(BomControls::RowInset, 0,
                             qRound(track.left()) - TrailingGap - BomControls::RowInset, height());
        painter.setFont(font());
        painter.setPen(enabled ? t.ink : t.faint);
        painter.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter,
                         painter.fontMetrics().elidedText(withoutMnemonic(text()), Qt::ElideRight,
                                                          textRect.width()));
    }

    painter.save();
    if (!enabled)
        painter.setOpacity(0.4);
    painter.setPen(Qt::NoPen);
    painter.setBrush(on ? t.ink : t.track);
    painter.drawRoundedRect(track, track.height() / 2, track.height() / 2);
    const qreal diameter = track.height() - 4;
    const QRectF knob(on ? track.right() - 2 - diameter : track.left() + 2, track.top() + 2,
                      diameter, diameter);
    if (!BomTheme::isDark()) {
        painter.setBrush(QColor(0, 0, 0, 34));
        painter.drawEllipse(knob.adjusted(-0.4, 0.2, 0.4, 0.9));
    }
    painter.setBrush(on ? t.canvas
                        : (BomTheme::isDark() ? QColor(0xD6, 0xD6, 0xD3) : QColor(Qt::white)));
    painter.drawEllipse(knob);
    painter.restore();

    if (BomControls::hasKeyboardFocus(this)) {
        const QRectF ring = track.adjusted(-2.5, -2.5, 2.5, 2.5);
        BomControls::paintFocusRing(&painter, ring, ring.height() / 2);
    }
}

// BomChoiceRow

BomChoiceRow::BomChoiceRow(QWidget *parent) : QRadioButton(parent)
{
    setAttribute(Qt::WA_MacShowFocusRect, false);
}

QSize BomChoiceRow::sizeHint() const
{
    return { BomControls::RowInset + textWidth(font(), withoutMnemonic(text())) + TrailingGap
                     + CheckSize + BomControls::RowInset,
             BomControls::RowHeight };
}

QSize BomChoiceRow::minimumSizeHint() const
{
    return sizeHint();
}

bool BomChoiceRow::hitButton(const QPoint &pos) const
{
    return rect().contains(pos);
}

void BomChoiceRow::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    const BomTheme::Palette t = BomTheme::palette();
    const bool enabled = isEnabled();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    const QRectF check(width() - BomControls::RowInset - CheckSize, (height() - CheckSize) / 2.0,
                       CheckSize, CheckSize);
    const QRect textRect(BomControls::RowInset, 0,
                         qRound(check.left()) - TrailingGap - BomControls::RowInset, height());
    painter.setFont(font());
    painter.setPen(enabled ? t.ink : t.faint);
    painter.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter,
                     painter.fontMetrics().elidedText(withoutMnemonic(text()), Qt::ElideRight,
                                                      textRect.width()));
    if (isChecked()) {
        drawGlyph(painter, BomGlyph::Check, check, enabled ? t.ink : t.faint, 1.8);
    }
    if (BomControls::hasKeyboardFocus(this))
        BomControls::paintFocusRing(&painter, QRectF(rect()).adjusted(4, 4, -4, -4), 7);
}

// BomPopup

BomPopup::BomPopup(QWidget *parent) : QComboBox(parent)
{
#ifdef Q_OS_MACOS
    // The list is macOS's own menu, as the approved screens and every Mac popup have it
    setStyle(nativePopupStyle());
#endif
    setAttribute(Qt::WA_Hover);
    setAttribute(Qt::WA_MacShowFocusRect, false);
    // Layouts hear about added or removed items, which can change the width
    setSizeAdjustPolicy(QComboBox::AdjustToContents);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    // An item that can't be picked shows a stored value that isn't one of the choices, after
    // them. It goes as soon as a choice is current, so no list offers it again: Qt 5's native
    // macOS menu doesn't grey it out and lets it be chosen, which would take back that choice.
    // (Connected first, so whoever hears of the change after this finds the list as it stays.)
    connect(this, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &BomPopup::dropUnpickable);
}

bool BomPopup::isPickable(int index) const
{
    const QModelIndex item = model()->index(index, modelColumn(), rootModelIndex());
    return item.isValid() && (model()->flags(item) & Qt::ItemIsEnabled);
}

void BomPopup::dropUnpickable(int index)
{
    if (!isPickable(index))
        return;
    // Only those after it, so the current item keeps the index everyone is told
    for (int i = count() - 1; i > index; --i) {
        if (!isPickable(i))
            removeItem(i);
    }
}

void BomPopup::setReservedTexts(const QStringList &texts)
{
    reservedTexts = texts;
    updateGeometry();
}

QRect BomPopup::valueRect() const
{
    return { PopupValueLeft, 0, width() - PopupValueLeft - PopupChevronArea, height() };
}

QSize BomPopup::sizeHint() const
{
    const QFont &valueFont = font();
    int widest = 0;
    for (int i = 0; i < count(); ++i)
        widest = qMax(widest, textWidth(valueFont, itemText(i)));
    for (const QString &text : reservedTexts)
        widest = qMax(widest, textWidth(valueFont, text));
    // One more for rounding, so the value is never elided
    return { PopupValueLeft + widest + 1 + PopupChevronArea, ControlHeight };
}

QSize BomPopup::minimumSizeHint() const
{
    return sizeHint();
}

bool BomPopup::event(QEvent *event)
{
    switch (event->type()) {
    case QEvent::HoverEnter:
    case QEvent::HoverLeave:
        update();
        break;
    default:
        break;
    }
    return QComboBox::event(event);
}

void BomPopup::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    const BomTheme::Palette t = BomTheme::palette();
    const bool enabled = isEnabled();
    const bool hover = enabled && underMouse();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    if (hover) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(t.hover);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);
    }
    const QColor color = !enabled ? t.faint : (hover ? t.ink : t.muted);
    const QRect value = valueRect();
    painter.setFont(font());
    painter.setPen(color);
    painter.drawText(
            value, Qt::AlignRight | Qt::AlignVCenter,
            painter.fontMetrics().elidedText(currentText(), Qt::ElideRight, value.width()));
    drawGlyph(painter, BomGlyph::ChevronUpDown,
              QRectF(width() - PopupChevronArea / 2.0 - 1 - 6.5, height() / 2.0 - 6.5, 13, 13),
              color, 1.5);
    if (BomControls::hasKeyboardFocus(this))
        BomControls::paintFocusRing(&painter, QRectF(rect()), 7);
}

// BomRowButton

BomRowButton::BomRowButton(QWidget *parent) : QPushButton(parent)
{
    setAttribute(Qt::WA_Hover);
    setAttribute(Qt::WA_MacShowFocusRect, false);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void BomRowButton::setShowsChevron(bool showsChevron)
{
    chevron = showsChevron;
    updateGeometry();
    update();
}

void BomRowButton::setTrailingText(const QString &text)
{
    trailing = text;
    update();
}

QSize BomRowButton::sizeHint() const
{
    // The trailing note isn't counted: it takes what room is left
    return { BomControls::RowInset + textWidth(font(), withoutMnemonic(text()))
                     + (chevron ? TrailingGap + 12 : 0) + BomControls::RowInset,
             BomControls::RowHeight };
}

QSize BomRowButton::minimumSizeHint() const
{
    return sizeHint();
}

bool BomRowButton::event(QEvent *event)
{
    switch (event->type()) {
    case QEvent::HoverEnter:
    case QEvent::HoverLeave:
        update();
        break;
    default:
        break;
    }
    return QPushButton::event(event);
}

void BomRowButton::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    const BomTheme::Palette t = BomTheme::palette();
    const bool enabled = isEnabled();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF r(rect());
    paintCard(&painter, r);
    if (enabled && (underMouse() || isDown())) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(t.hover);
        painter.drawRoundedRect(r.adjusted(1, 1, -1, -1), BomControls::CardRadius - 1,
                                BomControls::CardRadius - 1);
    }
    const int end = width() - BomControls::RowInset - (chevron ? TrailingGap + 12 : 0);
    const QString label = withoutMnemonic(text());
    const QRect textRect(BomControls::RowInset, 0, end - BomControls::RowInset, height());
    painter.setFont(font());
    painter.setPen(enabled ? t.ink : t.faint);
    painter.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter,
                     painter.fontMetrics().elidedText(label, Qt::ElideRight, textRect.width()));
    if (!trailing.isEmpty()) {
        const int start = BomControls::RowInset + textWidth(font(), label) + TrailingGap;
        const QRect noteRect(start, 0, qMax(0, end - start), height());
        painter.setPen(t.muted);
        painter.drawText(
                noteRect, Qt::AlignRight | Qt::AlignVCenter,
                painter.fontMetrics().elidedText(trailing, Qt::ElideRight, noteRect.width()));
    }
    if (chevron) {
        drawGlyph(painter, BomGlyph::ChevronRight,
                  QRectF(width() - BomControls::RowInset - 12, height() / 2.0 - 6, 12, 12),
                  enabled ? t.muted : t.faint, 1.6);
    }
    if (BomControls::hasKeyboardFocus(this))
        BomControls::paintFocusRing(&painter, r, BomControls::CardRadius);
}

// BomSidebar

BomSidebar::BomSidebar(QWidget *parent) : QListWidget(parent)
{
    setFixedWidth(Width);
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setUniformItemSizes(true);
    setMouseTracking(true);
    viewport()->setAttribute(Qt::WA_Hover);
    setAttribute(Qt::WA_MacShowFocusRect, false);
    // The first item's fill starts 12 from the top; items are 10 from the sides
    setViewportMargins(10, 12 - ItemGap / 2, 10, 12);
    setItemDelegate(new SidebarDelegate(this));
}

void BomSidebar::addPage(BomGlyph glyph, const QString &text)
{
    auto *item = new QListWidgetItem(text, this);
    item->setData(Qt::UserRole, static_cast<int>(glyph));
}

// BomKeyCapDelegate

BomKeyCapDelegate::BomKeyCapDelegate(QObject *parent) : QStyledItemDelegate(parent) { }

QStringList BomKeyCapDelegate::keyCaps(const QModelIndex &index)
{
    return index.data(Qt::UserRole).toStringList();
}

int BomKeyCapDelegate::capsWidth(const QStringList &caps)
{
    const QFontMetricsF metrics(BomTheme::font(12, 500));
    int width = 0;
    for (const QString &cap : caps)
        width += qMax(22, qCeil(metrics.horizontalAdvance(cap)) + 14) + 6;
    return caps.isEmpty() ? 0 : width - 6;
}

QVector<QRectF> BomKeyCapDelegate::capRects(const QRect &cell, const QStringList &caps,
                                            bool *elided)
{
    return capRectsFor(cell, caps, BomControls::RowInset, elided);
}

QRectF BomKeyCapDelegate::ellipsisCap(const QRect &cell, const QVector<QRectF> &shown)
{
    const qreal right =
            shown.isEmpty() ? cell.right() + 1 - BomControls::RowInset : shown.first().left() - 6;
    return { right - 22, cell.top() + (cell.height() - 22) / 2.0, 22, 22 };
}

QSize BomKeyCapDelegate::sizeHint(const QStyleOptionViewItem &option,
                                  const QModelIndex &index) const
{
    QSize size = QStyledItemDelegate::sizeHint(option, index);
    size.setHeight(RowHeight);
    return size;
}

void BomKeyCapDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                              const QModelIndex &index) const
{
    const BomTheme::Palette t = BomTheme::palette();
    const auto *view = qobject_cast<const QAbstractItemView *>(option.widget);
    const bool enabled = index.flags() & Qt::ItemIsEnabled;
    const bool selected = option.state & QStyle::State_Selected;
    const QRect cell = option.rect;
    const int viewWidth = view ? view->viewport()->width() : cell.width();
    const int inset = BomControls::RowInset;

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    // The row's fill and hairline span both cells; each cell paints its own part of them, so a
    // cell repainted alone still shows them
    painter->setClipRect(cell);
    const QRectF row(0, cell.top(), viewWidth, cell.height());
    if (selected) {
        painter->setPen(Qt::NoPen);
        painter->setBrush(t.softHover);
        painter->drawRoundedRect(row.adjusted(6, 2, -6, -2), 7, 7);
    } else {
        const bool last = view && view->model() && index.row() == view->model()->rowCount() - 1;
        if (!last)
            painter->fillRect(QRectF(inset, cell.bottom(), viewWidth - 2 * inset, 1), t.hairline);
    }

    if (index.column() == 0) {
        painter->setPen(enabled ? t.ink : t.faint);
        painter->setFont(BomTheme::font(13, 400, -0.005));
        const QRect textRect = cell.adjusted(inset, 0, -8, 0);
        painter->drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter,
                          painter->fontMetrics().elidedText(index.data().toString(), Qt::ElideRight,
                                                            textRect.width()));
    } else {
        const QStringList caps = keyCaps(index);
        painter->setFont(BomTheme::font(12, 500));
        bool elided = false;
        QVector<QRectF> rects = capRects(cell, caps, &elided);
        QStringList shown = caps.mid(caps.count() - rects.count());
        // Those that don't fit are summed up in a "…" cap before the rest (the cell's tooltip has
        // them all)
        if (elided) {
            rects.prepend(ellipsisCap(cell, rects));
            shown.prepend(QStringLiteral("…"));
        }
        for (int i = 0; i < rects.count(); ++i) {
            painter->setPen(QPen(t.wellEdge, 1));
            painter->setBrush(t.chip);
            painter->drawRoundedRect(rects.at(i).adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);
            painter->setPen(enabled ? t.ink : t.faint);
            painter->drawText(rects.at(i), Qt::AlignCenter, shown.at(i));
        }
        if (caps.isEmpty()) {
            painter->setPen(t.faint);
            painter->drawText(cell.adjusted(0, 0, -inset, 0), Qt::AlignRight | Qt::AlignVCenter,
                              QStringLiteral("—"));
        }
    }
    // The keyboard's row gets the ring, again a part in each cell
    if (view && view->currentIndex().row() == index.row() && BomControls::hasKeyboardFocus(view))
        BomControls::paintFocusRing(painter, row.adjusted(6, 2, -6, -2), 7);
    painter->restore();
}
