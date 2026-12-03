#include <QImageIOPlugin>

// Stands in for kimageformats' HEIF plugin in ImageFormatsTests, which only reads its metadata
// from the file; it reads no images and is never loaded
class FakeHeifPlugin : public QImageIOPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QImageIOHandlerFactoryInterface_iid FILE "fakeheifplugin.json")

public:
    Capabilities capabilities(QIODevice *, const QByteArray &) const override { return {}; }
    QImageIOHandler *create(QIODevice *, const QByteArray &) const override { return nullptr; }
};

#include "fakeheifplugin.moc"
