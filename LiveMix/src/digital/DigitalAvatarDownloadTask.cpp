// 预置数字人视频下载任务实现。

#include "DigitalAvatarDownloadTask.h"

#include "DigitalAvatarCache.h"
#include "../api/HttpClient.h"

namespace Digital {

AvatarDownloadTask::AvatarDownloadTask(const QString &avatarId,
                                       QObject *parent)
    : QObject(parent)
    , m_avatarId(avatarId)
{
}

void AvatarDownloadTask::cancel()
{
    m_cancelled.store(true);
}

void AvatarDownloadTask::run()
{
    HttpClient http;
    DigitalData::DigitalAvatar avatar;
    avatar.id = m_avatarId;
    avatar.preset = true;

    QString localPath;
    QString error;
    const bool success = AvatarCache::ensureVideo(
        &http, avatar, &localPath, &error,
        [this](qint64 received, qint64 total) {
            emit progress(received, total);
        },
        [this] { return m_cancelled.load(); });

    if (m_cancelled.load()) {
        emit finished(false, m_avatarId, QStringLiteral("下载已取消"));
        return;
    }
    emit finished(success, m_avatarId, success ? QString() : error);
}

} // namespace Digital
