#ifndef BOMSHADOW_H
#define BOMSHADOW_H

#include <QImage>
#include <QRectF>

class QPainter;

// The soft shadow under things that float (spec §6.1): a black rounded rectangle the size of the
// shape, blurred and moved down by dy. Alpha is the rectangle's opacity before blurring (0-255);
// blur is the blur radius and radius the corner radius, both in the painter's units.
//
// The blurred image is cached, so repainting the same shape doesn't blur again. Only for the GUI
// thread.
void drawSoftShadow(QPainter &painter, const QRectF &shape, qreal radius, int alpha, qreal blur,
                    qreal dy);

// The image drawSoftShadow paints for a shape of this size, from the cache when it is there: the
// blurred rectangle with room for the blur around it, at the given device pixel ratio
QImage softShadowImage(const QSizeF &size, qreal radius, int alpha, qreal blur,
                       qreal devicePixelRatio);

#endif // BOMSHADOW_H
