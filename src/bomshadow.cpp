#include "bomshadow.h"

#include <QCache>
#include <QPaintDevice>
#include <QPainter>
#include <QVector>
#include <QtMath>

#include <cmath>

namespace {

// Room around the shape for the blur: three box blurs of radius blur / 2 reach 1.5 x blur
qreal shadowPadding(qreal blur)
{
    return std::ceil(blur * 1.5) + 2;
}

// One box blur of the given radius along a line of alpha values, with the ends held
void blurLine(uchar *values, int count, int stride, int radius, QVector<int> &buffer)
{
    for (int i = 0; i < count; ++i)
        buffer[i] = values[i * stride];
    const int window = 2 * radius + 1;
    int sum = 0;
    for (int i = -radius; i <= radius; ++i)
        sum += buffer[qBound(0, i, count - 1)];
    for (int i = 0; i < count; ++i) {
        values[i * stride] = static_cast<uchar>(sum / window);
        sum += buffer[qMin(i + radius + 1, count - 1)] - buffer[qMax(i - radius, 0)];
    }
}

// Three box blurs in each direction come close to a Gaussian blur
void blurAlpha(QVector<uchar> &alpha, int width, int height, int radius)
{
    QVector<int> buffer(qMax(width, height));
    for (int pass = 0; pass < 3; ++pass) {
        for (int y = 0; y < height; ++y)
            blurLine(alpha.data() + y * width, width, 1, radius, buffer);
        for (int x = 0; x < width; ++x)
            blurLine(alpha.data() + x, height, width, radius, buffer);
    }
}

// The cost is in KiB, so this holds about 16 MB of shadows
QCache<QString, QImage> &shadowCache()
{
    static QCache<QString, QImage> cache(16 * 1024);
    return cache;
}

} // namespace

QImage softShadowImage(const QSizeF &size, qreal radius, int alpha, qreal blur,
                       qreal devicePixelRatio)
{
    const qreal dpr = devicePixelRatio > 0 ? devicePixelRatio : 1;
    // Every value exactly (17 significant digits round-trip a double), so nearby inputs don't share
    // an image drawn for another
    const QString key = QString::asprintf("%.17g:%.17g:%.17g:%d:%.17g:%.17g", size.width(),
                                          size.height(), radius, alpha, blur, dpr);
    if (const QImage *cached = shadowCache().object(key))
        return *cached;

    const qreal padding = shadowPadding(blur);
    const QSize pixelSize(qCeil((size.width() + 2 * padding) * dpr),
                          qCeil((size.height() + 2 * padding) * dpr));
    QImage image(pixelSize, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.scale(dpr, dpr);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0, 0, 0, qBound(0, alpha, 255)));
        painter.drawRoundedRect(QRectF(QPointF(padding, padding), size), radius, radius);
    }

    const int blurRadius = qRound(blur * dpr / 2);
    if (blurRadius > 0) {
        const int width = image.width();
        const int height = image.height();
        QVector<uchar> values(width * height);
        for (int y = 0; y < height; ++y) {
            const auto *line = reinterpret_cast<const QRgb *>(image.constScanLine(y));
            for (int x = 0; x < width; ++x)
                values[y * width + x] = static_cast<uchar>(qAlpha(line[x]));
        }
        blurAlpha(values, width, height, blurRadius);
        // Black, so the premultiplied colour stays 0 whatever the alpha
        for (int y = 0; y < height; ++y) {
            auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
            for (int x = 0; x < width; ++x)
                line[x] = qRgba(0, 0, 0, values[y * width + x]);
        }
    }
    image.setDevicePixelRatio(dpr);

    const int cost = static_cast<int>(image.sizeInBytes() / 1024) + 1;
    shadowCache().insert(key, new QImage(image), cost);
    return image;
}

void drawSoftShadow(QPainter &painter, const QRectF &shape, qreal radius, int alpha, qreal blur,
                    qreal dy)
{
    if (shape.isEmpty() || alpha <= 0)
        return;

    const qreal dpr = painter.device() ? painter.device()->devicePixelRatioF() : 1.0;
    const QImage image = softShadowImage(shape.size(), radius, alpha, blur, dpr);
    const qreal padding = shadowPadding(blur);
    painter.drawImage(QPointF(shape.left() - padding, shape.top() - padding + dy), image);
}
