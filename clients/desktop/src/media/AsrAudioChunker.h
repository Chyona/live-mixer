#pragma once

// 文件作用：把源视频的音轨按「全局统一时间轴」流式解码为 16 kHz 单声道 PCM，
// 再按样本下标切成 ASR 分片。
//
// 关键不变量：
// 1. 解码滤镜沿用 extractMp3 的对齐逻辑（first_pts=0 + apad + -t），
//    样本下标 k 精确对应视频时间 k / 16000 秒；
// 2. 分片归属区间 [ownedStartSample, ownedEndSample) 互不重叠，
//    实际送入 ASR 的音频窗口在两侧各扩展 context，用于覆盖跨切点的整句；
// 3. 输出为无损 PCM（可写成 WAV），不存在 MP3/AAC 编码器延迟导致的时间偏移。

#include <QByteArray>
#include <QString>
#include <QtGlobal>

#include <functional>

constexpr int kAsrChunkSampleRate = 16000;
constexpr int kAsrChunkChannels = 1;

struct AsrAudioChunkOptions
{
    // 目标分片时长（默认 1 小时：分片更短可让上传与服务端识别并发执行，
    // 同时仍远低于厂商单次 5 小时 / 512MB 上限）。
    qint64 targetDurationMs = 1LL * 60 * 60 * 1000;
    // 在每个目标切点前后寻找静音的搜索半径。
    qint64 silenceSearchMs = 10LL * 1000;
    // 每个分片左右两侧额外携带的上下文时长，用于保证切点附近整句完整。
    qint64 contextMs = 15LL * 1000;
    // 自适应二分的最小分片时长。
    qint64 minSplitDurationMs = 60LL * 1000;
};

struct AsrAudioSlice
{
    // 该分片在全局时间轴上的归属区间（样本下标，左闭右开）。
    qint64 ownedStartSample = 0;
    qint64 ownedEndSample = 0;
    // 实际送入 ASR 的音频窗口（含左右上下文）。
    qint64 audioStartSample = 0;
    qint64 audioEndSample = 0;
    qint64 totalSamples = 0;
};

enum class AsrAudioChunkAction
{
    Accept,
    Split,
    Abort,
};

// 处理单个分片。pcm 为 audioStartSample..audioEndSample 的 s16le 单声道 PCM，
// 生命周期仅限本次回调；回调返回 Split 时会用同一份 PCM 二分后重新回调。
using AsrAudioChunkHandler = std::function<AsrAudioChunkAction(
    const AsrAudioSlice &slice, const QByteArray &pcm, QString *error)>;

// 流式解码 inputPath 并按样本切分，逐片调用 handler。
// durationMs 为源视频/时间轴时长；总样本数固定为 durationMs * 16。
bool streamAlignedPcmChunks(const QString &inputPath, qint64 durationMs,
                            const AsrAudioChunkOptions &options,
                            const AsrAudioChunkHandler &handler, QString *error);

// 把 s16le 单声道 PCM 写成标准 16 kHz / 16-bit / mono WAV。
bool writeAsrChunkWav(const QString &path, const QByteArray &pcm, QString *error);
