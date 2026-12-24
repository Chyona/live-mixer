#pragma once

#include "../data/MediaTypes.h"

#include <QObject>
#include <QString>

#include <functional>

class QProcess;
class QTimer;

namespace MediaProbe {

// Blocking ffprobe call with a bounded timeout. Callers should show a wait
// cursor when invoking this from the UI thread.
ProbeInfo probe(const QString &filePath, int timeoutMs = 15000);

// 异步 ffprobe 探测：不阻塞事件循环，完成后在当前线程调用回调。
// 对象在回调结束后自动 deleteLater；调用方可提前销毁（或指定 parent）取消任务。
class ProbeTask : public QObject
{
public:
    using Callback = std::function<void(const ProbeInfo &)>;

    ProbeTask(const QString &filePath, int timeoutMs, Callback onFinished,
              QObject *parent = nullptr);
    ~ProbeTask() override;

    void start();
    void cancel();

private:
    void finish(const ProbeInfo &result);

    QString m_filePath;
    int m_timeoutMs = 15000;
    Callback m_onFinished;
    QProcess *m_process = nullptr;
    QTimer *m_timer = nullptr;
    bool m_started = false;
    bool m_done = false;
};

// 解复用统计的首条视频流（忽略 attached_pic 封面）与首条音频流包数。
// 缺失的流保持 -1；统计失败（ffprobe 不可用、超时、解析失败等）时 ok 为 false。
struct PacketCounts
{
    qint64 video = -1;
    qint64 audio = -1;
    bool ok = false;
};

// 会读完整段输入（不解码），长录像耗时较长，仅在需要核对完整性时作为兜底调用。
PacketCounts packetCounts(const QString &filePath, int timeoutMs = 5 * 60 * 1000);

} // namespace MediaProbe
