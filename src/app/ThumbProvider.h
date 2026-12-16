#pragma once
#include <QQuickAsyncImageProvider>
#include <QThreadPool>

// image://thumb/<путь в процентах>?m=<время файла, мс> — миниатюра читается в фоне, окно не ждёт.
class ThumbProvider : public QQuickAsyncImageProvider {
public:
    ThumbProvider();
    QQuickImageResponse *requestImageResponse(const QString &id, const QSize &requestedSize) override;
    static QString url(const QString &path, qint64 mtimeMs);
private:
    QThreadPool m_pool;
};
