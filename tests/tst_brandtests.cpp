#include <QImage>
#include <QPainter>
#include <QSvgRenderer>
#include <QtTest>

class BrandTests : public QObject
{
    Q_OBJECT

private slots:
    void resourcesRender_data();
    void resourcesRender();
};

void BrandTests::resourcesRender_data()
{
    QTest::addColumn<QString>("path");
    QTest::addColumn<bool>("isWordmark");

    QTest::newRow("icon") << QStringLiteral(":/brand/bom-icon.svg") << false;
    QTest::newRow("wordmark") << QStringLiteral(":/brand/bom-wordmark.svg") << true;
    QTest::newRow("wordmark-light") << QStringLiteral(":/brand/bom-wordmark-light.svg") << true;
}

void BrandTests::resourcesRender()
{
    QFETCH(QString, path);
    QFETCH(bool, isWordmark);

    QSvgRenderer renderer(path);
    QVERIFY(renderer.isValid());
    const QSize size = renderer.defaultSize();
    QVERIFY(size.width() > 0);
    QVERIFY(size.height() > 0);

    // Comfortaa Bold with -3 % tracking, "bom": 2127 x 825 units
    if (isWordmark) {
        const double aspect = double(size.width()) / size.height();
        QVERIFY2(qAbs(aspect - 2.578) < 0.05, qPrintable(QString::number(aspect)));
    }

    // The artwork must actually draw something, not just parse
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    renderer.render(&painter);
    painter.end();
    int opaque = 0;
    for (int y = 0; y < image.height(); ++y) {
        const auto *line = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        for (int x = 0; x < image.width(); ++x)
            opaque += qAlpha(line[x]) > 0 ? 1 : 0;
    }
    QVERIFY2(opaque > image.width() * image.height() / 20, qPrintable(QString::number(opaque)));
}

QTEST_MAIN(BrandTests)
#include "tst_brandtests.moc"
