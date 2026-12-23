#include "NotificationSound.h"

#include "AppConfig.h"
#include "../services/TelemetryService.h"

#include <QAudioOutput>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMediaPlayer>
#include <QPointer>
#include <QStandardPaths>
#include <QUrl>
#include <QDebug>

namespace {

const QString kSoundResource = QStringLiteral(":/audio/notification-sound-default.mp3");
const QString kSoundFileName = QStringLiteral("notification-sound-default.mp3");

// 把内置提示音同步到缓存目录，返回可供 QMediaPlayer 播放的本地路径。
QString ensureLocalSoundPath()
{
    QFile resource(kSoundResource);
    if (!resource.exists() || !resource.open(QIODevice::ReadOnly)) {
        return QString();
    }
    const QByteArray data = resource.readAll();
    resource.close();
    if (data.isEmpty()) {
        return QString();
    }

    QString cacheDir =
        QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (cacheDir.isEmpty()) {
        cacheDir = QDir::tempPath();
    }
    cacheDir = QDir(cacheDir).filePath(QStringLiteral("sounds"));
    if (!QDir().mkpath(cacheDir)) {
        return QString();
    }
    const QString path = QDir(cacheDir).filePath(kSoundFileName);
    const QFileInfo cachedInfo(path);
    if (cachedInfo.exists() && cachedInfo.size() == data.size()) {
        QFile cached(path);
        if (cached.open(QIODevice::ReadOnly) && cached.readAll() == data) {
            return path;
        }
    }

    QFile target(path);
    if (!target.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return QString();
    }
    if (target.write(data) != data.size()) {
        target.close();
        return QString();
    }
    target.close();
    return path;
}

class SoundPlayer : public QObject
{
public:
    explicit SoundPlayer(QObject *parent) : QObject(parent)
    {
        m_audio = new QAudioOutput(this);
        m_audio->setVolume(1.0f);
        m_player = new QMediaPlayer(this);
        m_player->setAudioOutput(m_audio);
        connect(m_player, &QMediaPlayer::errorOccurred, this,
                [](QMediaPlayer::Error error, const QString &message) {
                    qWarning() << "Notification sound playback failed:" << error
                               << message;
                    Telemetry::reportDegraded(
                        QStringLiteral("notify"), QStringLiteral("提示音播放失败"),
                        QStringLiteral("errorCode=%1; error=%2")
                            .arg(static_cast<int>(error)).arg(message),
                        QString(), QStringLiteral("play"));
                });
    }

    void play()
    {
        const QString path = ensureLocalSoundPath();
        if (path.isEmpty()) {
            qWarning() << "Notification sound unavailable";
            Telemetry::reportDegraded(
                QStringLiteral("notify"), QStringLiteral("提示音资源不可用"),
                QStringLiteral("resource=%1").arg(kSoundResource), QString(),
                QStringLiteral("play"));
            return;
        }
        m_player->stop();
        m_player->setSource(QUrl::fromLocalFile(path));
        m_player->play();
    }

private:
    QMediaPlayer *m_player = nullptr;
    QAudioOutput *m_audio = nullptr;
};

SoundPlayer *soundPlayer()
{
    static QPointer<SoundPlayer> instance;
    if (!instance) {
        QObject *context = QCoreApplication::instance();
        if (!context) {
            return nullptr;
        }
        instance = new SoundPlayer(context);
    }
    return instance;
}

} // namespace

namespace NotificationSound {

void play()
{
    if (SoundPlayer *player = soundPlayer()) {
        player->play();
    }
}

void playIfEnabled(const ConfigStore *config)
{
    const bool enabled = config ? config->config().general.soundOnComplete : true;
    if (enabled) {
        play();
    }
}

} // namespace NotificationSound
