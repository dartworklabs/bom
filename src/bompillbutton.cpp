#include "bompillbutton.h"
#include "bomtheme.h"

#include <QFocusEvent>
#include <QFontMetricsF>
#include <QHelpEvent>
#include <QHoverEvent>
#include <QKeyEvent>
#include <QPainter>
#include <QtMath>

namespace {

// Space between the pill's edge and what comes first or last. They differ so that what you see
// is about 22 from the edge on both sides: the photo glyph has 2 of air on its left inside its
// box, the chevron 5 on its right.
constexpr int TextPadding = 22;
constexpr int LeadingGlyphPadding = 20;
constexpr int TrailingGlyphPadding = 17;

// The ink pill under the mouse and pressed: its fill moved this far towards the canvas
constexpr qreal InkHoverMix = 0.08;
constexpr qreal InkPressedMix = 0.16;

QColor mix(const QColor &from, const QColor &to, qreal amount)
{
    return QColor::fromRgbF(from.redF() + (to.redF() - from.redF()) * amount,
                            from.greenF() + (to.greenF() - from.greenF()) * amount,
                            from.blueF() + (to.blueF() - from.blueF()) * amount);
}

} // namespace

BomPillButton::BomPillButton(Style style, QWidget *parent)
    : QAbstractButton(parent), style(style), textPadding(TextPadding)
{
    // QAbstractButton takes its focus policy from the style, so Tab reaches the pill (on macOS
    // when full keyboard access is on, like other buttons)
    setAttribute(Qt::WA_Hover);
    connect(BomTheme::notifier(), &BomThemeNotifier::changed, this,
            QOverload<>::of(&QWidget::update));
}

void BomPillButton::setPillStyle(Style newStyle)
{
    style = newStyle;
    updateGeometry();
    update();
}

void BomPillButton::setLeadingGlyph(BomGlyph glyph)
{
    leadingGlyph = glyph;
    hasLeadingGlyph = true;
    updateGeometry();
    update();
}

void BomPillButton::setTrailingGlyph(BomGlyph glyph)
{
    trailingGlyph = glyph;
    hasTrailingGlyph = true;
    updateGeometry();
    update();
}

void BomPillButton::setLabelPointSize(qreal pointSize)
{
    labelPointSize = pointSize;
    updateGeometry();
    update();
}

void BomPillButton::setPillHeight(int height, int newTextPadding)
{
    pillHeight = height;
    textPadding = newTextPadding;
    updateGeometry();
    update();
}

void BomPillButton::setTone(Tone newTone)
{
    tone = newTone;
    update();
}

void BomPillButton::setIconOnly(bool newIconOnly)
{
    if (newIconOnly == iconOnly)
        return;
    iconOnly = newIconOnly;
    updateGeometry();
    update();
}

bool BomPillButton::showsFocusRing() const
{
    return hasFocus() && focusFromKeyboard;
}

QFont BomPillButton::labelFont() const
{
    // Button and pill text: 600, -0.005em (spec §6.1); a text link a step lighter, as it is quieter
    return BomTheme::font(this, labelPointSize, style == Style::Text ? 500 : 600, -0.005);
}

QSize BomPillButton::sizeHint() const
{
    return iconOnly ? QSize(pillHeight, pillHeight) : labelledSizeHint();
}

QSize BomPillButton::labelledSizeHint() const
{
    const QFontMetricsF metrics(labelFont());
    qreal width = metrics.horizontalAdvance(text());
    width += hasLeadingGlyph ? LeadingGlyphPadding + GlyphSize + GlyphGap : textPadding;
    width += hasTrailingGlyph ? GlyphGap + GlyphSize + TrailingGlyphPadding : textPadding;
    return QSize(qCeil(width), pillHeight);
}

bool BomPillButton::shapeContains(const QPointF &pos) const
{
    // Two half circles joined by a band: the nearest point of the band's centre line is within
    // the radius
    const qreal radius = height() / 2.0;
    const qreal nearestX = qBound(radius, pos.x(), qMax(radius, width() - radius));
    const qreal dx = pos.x() - nearestX;
    const qreal dy = pos.y() - radius;
    return dx * dx + dy * dy <= radius * radius;
}

void BomPillButton::setHovered(bool newHovered)
{
    if (newHovered == hovered)
        return;
    hovered = newHovered;
    update();
}

bool BomPillButton::hitButton(const QPoint &pos) const
{
    return shapeContains(pos);
}

bool BomPillButton::event(QEvent *event)
{
    switch (event->type()) {
    case QEvent::HoverEnter:
    case QEvent::HoverMove: {
        const auto *hoverEvent = static_cast<QHoverEvent *>(event);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        setHovered(shapeContains(hoverEvent->position()));
#else
        setHovered(shapeContains(hoverEvent->posF()));
#endif
        break;
    }
    case QEvent::HoverLeave:
        setHovered(false);
        break;
    case QEvent::Hide:
        // Hidden mid-press (a relayout): come back up, so the release after it reappears
        // doesn't click
        setDown(false);
        setHovered(false);
        break;
    case QEvent::ToolTip:
        // Only over the pill itself
        if (!shapeContains(static_cast<QHelpEvent *>(event)->pos())) {
            event->ignore();
            return true;
        }
        break;
    case QEvent::FocusOut:
        update();
        break;
    default:
        break;
    }
    return QAbstractButton::event(event);
}

void BomPillButton::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)

    const BomTheme::Palette colors =
            tone == Tone::Theme ? BomTheme::palette() : BomTheme::paletteFor(tone == Tone::Dark);
    const bool enabled = isEnabled();
    const bool lit = enabled && (isDown() || hovered);
    QColor fill;
    QColor foreground;
    // Over the fill: the chip's hover face and edge
    QColor overlay;
    QColor edge;
    switch (style) {
    case Style::Ink:
        fill = !enabled    ? colors.faint
                : isDown() ? mix(colors.ink, colors.canvas, InkPressedMix)
                : hovered  ? mix(colors.ink, colors.canvas, InkHoverMix)
                           : colors.ink;
        foreground = colors.canvas;
        break;
    case Style::Soft:
        fill = lit ? colors.softHover : colors.soft;
        foreground = enabled ? colors.ink : colors.faint;
        break;
    case Style::Chip:
        fill = colors.chip;
        if (lit)
            overlay = colors.hover;
        edge = colors.wellEdge;
        foreground = enabled ? colors.ink : colors.faint;
        break;
    case Style::Text:
        fill = lit ? colors.hover : QColor(Qt::transparent);
        foreground = enabled ? colors.muted : colors.faint;
        break;
    }

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF pill = rect();
    const qreal radius = pill.height() / 2;
    painter.setPen(Qt::NoPen);
    painter.setBrush(fill);
    painter.drawRoundedRect(pill, radius, radius);
    if (overlay.isValid()) {
        painter.setBrush(overlay);
        painter.drawRoundedRect(pill, radius, radius);
    }
    if (edge.isValid()) {
        painter.setPen(QPen(edge, 1));
        painter.setBrush(Qt::NoBrush);
        const QRectF inside = pill.adjusted(0.5, 0.5, -0.5, -0.5);
        painter.drawRoundedRect(inside, inside.height() / 2, inside.height() / 2);
        painter.setPen(Qt::NoPen);
    }

    if (showsFocusRing()) {
        painter.setPen(QPen(palette().color(QPalette::Highlight), 2));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(pill.adjusted(1, 1, -1, -1), radius - 1, radius - 1);
    }

    const qreal centerY = pill.center().y();
    if (iconOnly) {
        const QRectF box(pill.center().x() - GlyphSize / 2.0, centerY - GlyphSize / 2.0, GlyphSize,
                         GlyphSize);
        drawGlyph(painter, hasLeadingGlyph ? leadingGlyph : trailingGlyph, box, foreground);
        return;
    }

    // The content as sizeHint() measures it, centred if the pill is wider
    const QFont font = labelFont();
    const QFontMetricsF metrics(font);
    qreal x = qMax(0, width() - sizeHint().width()) / 2.0;
    if (hasLeadingGlyph) {
        x += LeadingGlyphPadding;
        drawGlyph(painter, leadingGlyph, QRectF(x, centerY - GlyphSize / 2.0, GlyphSize, GlyphSize),
                  foreground);
        x += GlyphSize + GlyphGap;
    } else {
        x += textPadding;
    }
    painter.setFont(font);
    painter.setPen(foreground);
    painter.drawText(QPointF(x, centerY + (metrics.ascent() - metrics.descent()) / 2), text());
    if (hasTrailingGlyph) {
        x += metrics.horizontalAdvance(text()) + GlyphGap;
        drawGlyph(painter, trailingGlyph,
                  QRectF(x, centerY - GlyphSize / 2.0, GlyphSize, GlyphSize), foreground);
    }
}

void BomPillButton::keyPressEvent(QKeyEvent *event)
{
    // Space is QAbstractButton's; Return and Enter press the pill too
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
        && !event->isAutoRepeat()) {
        click();
        event->accept();
        return;
    }
    QAbstractButton::keyPressEvent(event);
}

void BomPillButton::focusInEvent(QFocusEvent *event)
{
    switch (event->reason()) {
    case Qt::TabFocusReason:
    case Qt::BacktabFocusReason:
    case Qt::ShortcutFocusReason:
        focusFromKeyboard = true;
        break;
    case Qt::ActiveWindowFocusReason:
    case Qt::PopupFocusReason:
    case Qt::MenuBarFocusReason:
        // Coming back to the window or from a menu: the ring stays as it was
        break;
    default:
        focusFromKeyboard = false;
        break;
    }
    QAbstractButton::focusInEvent(event);
    update();
}
