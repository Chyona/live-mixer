#pragma once

// 预置数字人视频下载任务：在独立线程解析素材地址并下载到本地缓存，
// 界面线程只接收进度与完成信号。

#include <QObject>
#include <QString>

#include <atomic>

namespace Digital {

class AvatarDownloadTask : public QObject
{
    Q_OBJECT

public:
    explicit AvatarDownloadTask(const QString &avatarId,
                                QObject *parent = nullptr);

    // 线程安全：只设置取消标记，下载中每 120ms 检查一次。
    void cancel();

public slots:
    void run();

signals:
    void progress(qint64 received, qint64 total);
    void finished(bool success, const QString &avatarId, const QString &error);

private:
    QString m_avatarId;
    std::atomic_bool m_cancelled{false};
};

} // namespace Digital
