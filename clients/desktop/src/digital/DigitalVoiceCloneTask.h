#pragma once

// 数字人声音克隆任务：上传人声样本、轮询复刻音色状态。
// 复刻模型固定 cosyvoice-v3.5-flash；样本会按接口要求转成 MP3 并限制时长。

#include <QObject>
#include <QString>

#include <atomic>

namespace Digital {

struct VoiceCloneRequest
{
    QString baseUrl;
    QString apiKey;
    QString samplePath;
    QString sampleLabel;
    QString name;
    QString workDir;
};

class VoiceCloneTask : public QObject
{
    Q_OBJECT

public:
    explicit VoiceCloneTask(const VoiceCloneRequest &request,
                            QObject *parent = nullptr);

public slots:
    void run();
    void cancel();

signals:
    void progressChanged(int percent, const QString &status);
    void finished(bool success, const QString &voiceId,
                  const QString &voiceModel, const QString &name,
                  const QString &error);

private:
    bool isCancelled() const { return m_cancelled.load(); }

    VoiceCloneRequest m_request;
    std::atomic_bool m_cancelled{false};
};

} // namespace Digital
