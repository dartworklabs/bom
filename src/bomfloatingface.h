#ifndef BOMFLOATINGFACE_H
#define BOMFLOATINGFACE_H

#include <QPointer>
#include <QRegion>
#include <QWidget>

#include <functional>

// The rounded shape of a fully round pill of this size, two half circles joined by a band, for a
// floating control's mask
QRegion bomPillRegion(const QSize &size);

// Whether a point is on that shape, to a fraction of a pixel
bool bomPillContains(const QSizeF &size, const QPointF &point);

// What a control floating over the photo (the bar, a toast) shows of itself, painted from just
// under it. Such a control is exactly as big as its pill and masked to the pill's shape, so only
// the shape takes clicks, hover and drops and the photo keeps everything around it. A mask would
// cut the antialiased edge of its fill, and its shadow lies outside it, so this widget paints
// them: a sibling right under the control, Room larger on every side, that lets every mouse event
// through. It calls the painter with the control's pill in its own coordinates, and follows the
// control's geometry and stacking; its owner calls follow() when the control shows or hides, and
// deletes it with the control.
class BomFloatingFace : public QWidget
{
public:
    using Painter = std::function<void(QPainter &painter, const QRectF &pill)>;

    BomFloatingFace(QWidget *control, Painter painter);

    // Takes the control's geometry, visibility and place just under it
    void follow();

    // Room around the control for its shadow: 1.5 x a blur of 16, and the 6 it is moved down
    enum : int { Room = 34 };

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    QPointer<QWidget> control;
    Painter painter;
};

#endif // BOMFLOATINGFACE_H
