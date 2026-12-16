#include "ThumbProvider.h"
#include "core/Thumbs.h"
#include <QRunnable>
#include <QUrl>

namespace {
class Response : public QQuickImageResponse, public QRunnable {
public:
    Response(QString path, qint64 mtime, int box) : m_path(std::move(path)), m_mtime(mtime), m_box(box) { setAutoDelete(false); }
    QQuickTextureFactory *textureFactory() const override { return QQuickTextureFactory::textureFactoryForImage(m_image); }
    void run() override {
        m_image = Thumbs::load(m_path, m_mtime, m_box);
        emit finished();
    }
private:
    QString m_path;
    qint64 m_mtime;
    int m_box;
    QImage m_image;
};
}

ThumbProvider::ThumbProvider() { m_pool.setMaxThreadCount(2); }

QString ThumbProvider::url(const QString &path, qint64 mtimeMs) {
    if (path.isEmpty())
        return {};
    // Без QString::arg: в закодированном пути есть «%2F», arg принял бы его за свой номер.
    return QStringLiteral("image://thumb/") + QString::fromUtf8(QUrl::toPercentEncoding(path)) + QStringLiteral("?m=") + QString::number(mtimeMs);
}

QQuickImageResponse *ThumbProvider::requestImageResponse(const QString &id, const QSize &requestedSize) {
    const qsizetype q = id.lastIndexOf(QStringLiteral("?m="));
    const QString path = QUrl::fromPercentEncoding((q < 0 ? id : id.left(q)).toUtf8());
    const qint64 mtime = q < 0 ? 0 : id.mid(q + 3).toLongLong();
    const int want = qMax(requestedSize.width(), requestedSize.height());
    auto *r = new Response(path, mtime, want > 0 ? want : 480);
    m_pool.start(r);
    return r;
}
