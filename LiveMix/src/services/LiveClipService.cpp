// 文件作用：直播切片流水线实现，串起 ASR、LLM、ffmpeg 与剪映小助手。
// 录制源处理：HLS/TS 只用于录制恢复；成片前先无损合成完整 MP4（已存在时
// 直接复用），之后的音频提取、ASR 与裁剪都按本地 MP4 处理。
// 选片策略：指定成片数量 N 时，把素材按 N 均分为等长时间窗，每个窗口生成
// 一条成片（窗口时长 = 总时长 / N，条数范围保证其落在 5–60 分钟）；自动模式
// 默认按每 30 分钟素材生成 1 条成片。切点尽量落在句号上。
// ASR 分片 1 小时、最多 5 段并发提交；LLM 选片与草稿创建各最多 3 路并发；
// 遇到服务端限流（429 / 限流文案）时按指数退避 + 抖动重试。
// 模型返回句段索引与标题/描述/话题，再把每个选中句段独立裁剪（按前后句缓冲，
// 不合并相邻片段，裁剪时对音轨做 loudnorm 响度归一化）并拼成一条草稿；字幕按
// 所属片段起点与倍速对齐时间轴。
// 平台去重开启时，主轨每段随机放大，并在主视频与字幕之间叠低透明度随机图片。
#include "LiveClipService.h"

#include "../api/AsrClient.h"
#include "../api/AssetsClient.h"
#include "../api/CapCutMateClient.h"
#include "../api/HttpClient.h"
#include "../api/LlmClient.h"
#include "../core/MediaUtils.h"
#include "../data/MediaRepository.h"
#include "../media/AsrAudioChunker.h"
#include "../media/FfmpegUtils.h"
#include "../services/TelemetryService.h"
#include "CaptionTiming.h"

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMap>
#include <QMutex>
#include <QRandomGenerator>
#include <QSet>
#include <QSize>
#include <QStringList>
#include <QThread>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <initializer_list>

namespace {

// 在每段目标切点前后各 5 分钟内寻找句号。
constexpr qint64 kChunkSplitSearchMs = 5LL * 60 * 1000;

// AI 选片后的裁剪缓冲：开始向前推 200ms，结束向后推 600ms，避免把首尾的字
// 吞掉一半；开始缓冲切进前一句时取两句中点，结束缓冲最多延伸到下一句开始。
constexpr qint64 kClipLeadInMs = 200;
constexpr qint64 kClipTailOutMs = 600;

// 直播片段音频响度归一化滤镜（与 clipflow-ai 一致）。在裁剪单条成片时应用，
// 避免提前对整段长录像重编码音轨。
constexpr char kLiveClipAudioFilter[] = "loudnorm=I=-23:LRA=7:TP=-2";

// 整片识别返回后，至少让“解析结果”阶段可见约 900ms，
// 与过程页的解析动画保持一致；期间完成 SQLite 缓存写入。
constexpr int kAsrResultMinDisplayMs = 900;

// ASR 分片目标时长；并发上限定义在 ClipTaskRules.h（任务内外共用）。
constexpr qint64 kAsrChunkTargetDurationMs = 1LL * 60 * 60 * 1000;

// 限流/瞬时错误退避：指数增长 + 抖动，服务端返回 Retry-After 时优先遵守。
constexpr int kAsrMaxTransientAttempts = 5;
constexpr int kAsrBackoffBaseMs = 1500;
constexpr int kAsrBackoffMaxMs = 20000;

// 草稿画布固定为横屏 / 竖屏两档，按源视频宽高比选择最接近的一档。
constexpr int kLandscapeCanvasWidth = 1920;
constexpr int kLandscapeCanvasHeight = 1080;
constexpr int kPortraitCanvasWidth = 1080;
constexpr int kPortraitCanvasHeight = 1920;

QSize nearestDraftCanvasSize(int sourceWidth, int sourceHeight)
{
    // 探测不到源尺寸时沿用横屏保底，与旧行为一致。
    if (sourceWidth <= 0 || sourceHeight <= 0) {
        return QSize(kLandscapeCanvasWidth, kLandscapeCanvasHeight);
    }

    constexpr double landscapeRatio =
        double(kLandscapeCanvasWidth) / double(kLandscapeCanvasHeight);
    constexpr double portraitRatio =
        double(kPortraitCanvasWidth) / double(kPortraitCanvasHeight);
    const double sourceRatio = double(sourceWidth) / double(sourceHeight);
    if (std::abs(sourceRatio - portraitRatio)
        < std::abs(sourceRatio - landscapeRatio)) {
        return QSize(kPortraitCanvasWidth, kPortraitCanvasHeight);
    }
    return QSize(kLandscapeCanvasWidth, kLandscapeCanvasHeight);
}

// 工作目录在任务结束（无论成功或失败）后自动清理。
class WorkDirCleanup
{
public:
    explicit WorkDirCleanup(const QString &dir)
        : m_dir(dir)
    {
    }

    ~WorkDirCleanup()
    {
        if (!m_dir.isEmpty()) {
            QDir(m_dir).removeRecursively();
        }
    }

private:
    QString m_dir;
};

QString formatSeconds(qint64 milliseconds)
{
    return MediaUtils::formatDuration(qMax<qint64>(0, milliseconds));
}

qint64 totalDuration(const QVector<ClipRange> &ranges)
{
    qint64 total = 0;
    for (const ClipRange &range : ranges) {
        total += range.durationMs();
    }
    return total;
}

int transcriptCharCount(const AsrTranscript &transcript)
{
    int chars = 0;
    for (const AsrUtterance &utterance : transcript.utterances) {
        chars += utterance.text.size();
    }
    return chars;
}

// 过程页展示的 ASR 识别任务 ID；由本次运行随机生成，缓存命中时也保持一致。
QString makeAsrJobId()
{
    const QString suffix =
        QString::number(QRandomGenerator::global()->generate(), 16).toUpper().right(6);
    return QStringLiteral("job_asr_%1").arg(suffix.rightJustified(6, QLatin1Char('0')));
}

bool containsAnyInsensitive(const QString &message,
                            std::initializer_list<const char *> needles)
{
    const QString lower = message.toLower();
    for (const char *needle : needles) {
        if (lower.contains(QString::fromLatin1(needle))) {
            return true;
        }
    }
    return false;
}

// 厂商/网关因单次音频过长、过大或识别超时而拒识：把分片二分后重试。
bool isSplitWorthyAsrError(const QString &message)
{
    return containsAnyInsensitive(message,
                                  {"45000132", "45000001", "45000002", "512",
                                   "5小时", "5 小时", "too long", "too large",
                                   "过长", "过大", "太大", "时长", "duration",
                                   "length", "413", "音频超过", "音频文件",
                                   "size limit", "audio size", "超时", "timeout",
                                   "timed out"});
}

bool isRateLimitError(int httpStatus, const QString &message)
{
    if (httpStatus == 429) {
        return true;
    }
    return containsAnyInsensitive(message,
                                  {"429", "rate limit", "too many requests",
                                   "限流", "请求过于频繁", "访问频繁", "频率限制"});
}

bool isTransientServerError(int httpStatus, const QString &message)
{
    if (httpStatus == 429 || (httpStatus >= 500 && httpStatus < 600)) {
        return true;
    }
    return containsAnyInsensitive(message,
                                  {"连接", "网络", "connection", "network",
                                   "502", "503", "504", "429", "rate limit",
                                   "限流", "繁忙", "busy", "temporarily",
                                   "http 5", "请求过于频繁", "访问频繁"});
}

int computeBackoffDelayMs(int attempt, int baseMs, int maxMs,
                          int retryAfterMs = 0)
{
    if (retryAfterMs > 0) {
        return qBound(500, retryAfterMs, 60000);
    }
    const qint64 exponential = qint64(baseMs) << qMin(attempt, 10);
    const int capped = int(qMin<qint64>(maxMs, exponential));
    const int spread = qMax(1, capped / 4);
    return qMax(200, capped - spread
                         + QRandomGenerator::global()->bounded(spread * 2 + 1));
}

bool sleepInterruptible(int milliseconds, const std::atomic<bool> *abortFlag)
{
    int remaining = milliseconds;
    while (remaining > 0) {
        if (abortFlag && abortFlag->load()) {
            return false;
        }
        const int slice = qMin(remaining, 100);
        QThread::msleep(static_cast<unsigned long>(slice));
        remaining -= slice;
    }
    return !(abortFlag && abortFlag->load());
}

bool isRetryableOperationError(const QString &message)
{
    if (isTransientServerError(0, message)) {
        return true;
    }
    return containsAnyInsensitive(message,
                                  {"超时", "timeout", "timed out", "temporarily",
                                   "服务器暂时不可用"});
}

template <typename Fn>
bool runWithBackoff(const Fn &operation, QString *error,
                    const std::atomic<bool> *abortFlag = nullptr,
                    int maxAttempts = 4)
{
    QString lastError;
    for (int attempt = 0; attempt < maxAttempts; ++attempt) {
        if (abortFlag && abortFlag->load()) {
            if (error) {
                *error = QStringLiteral("已取消");
            }
            return false;
        }
        QString attemptError;
        if (operation(&attemptError)) {
            return true;
        }
        lastError = attemptError;
        if (attempt + 1 >= maxAttempts
            || !isRetryableOperationError(attemptError)) {
            break;
        }
        const int delayMs = computeBackoffDelayMs(attempt, 1000, 10000);
        qInfo() << "Live clip request rate-limited/transient; retry in"
                << delayMs << "ms:" << attemptError;
        if (!sleepInterruptible(delayMs, abortFlag)) {
            if (error) {
                *error = QStringLiteral("已取消");
            }
            return false;
        }
    }
    if (error) {
        *error = lastError;
    }
    return false;
}

QString asrChunkCacheKey(const QString &fingerprint, const AsrAudioSlice &slice)
{
    return QStringLiteral("asr-v3|%1|%2|%3|%4|%5|%6")
        .arg(fingerprint)
        .arg(slice.ownedStartSample)
        .arg(slice.ownedEndSample)
        .arg(slice.audioStartSample)
        .arg(slice.audioEndSample)
        .arg(AsrClient::modelName());
}

QVector<AsrUtterance> trimmedOwnedUtterances(const AsrTranscript &localTranscript,
                                             const AsrAudioSlice &slice)
{
    const qint64 offsetMs =
        qRound64(double(slice.audioStartSample) * 1000.0
                 / double(kAsrChunkSampleRate));
    const bool leftCut = slice.audioStartSample > 0;
    const bool rightCut = slice.audioEndSample < slice.totalSamples;
    const qint64 localDurationMs = qRound64(
        double(slice.audioEndSample - slice.audioStartSample) * 1000.0
        / double(kAsrChunkSampleRate));
    constexpr qint64 kEdgeToleranceMs = 150;
    QVector<AsrUtterance> kept;
    for (AsrUtterance utterance : localTranscript.utterances) {
        // 贴在内部窗口边缘的句段可能被截断：丢弃，由相邻重叠分片完整拥有。
        if (leftCut && utterance.startMs <= kEdgeToleranceMs) {
            continue;
        }
        if (rightCut && utterance.endMs >= localDurationMs - kEdgeToleranceMs) {
            continue;
        }
        utterance.startMs += offsetMs;
        utterance.endMs += offsetMs;
        for (AsrWord &word : utterance.words) {
            word.startMs += offsetMs;
            word.endMs += offsetMs;
        }
        const qint64 midMs =
            utterance.startMs + (utterance.endMs - utterance.startMs) / 2;
        const qint64 midSample = midMs * kAsrChunkSampleRate / 1000;
        if (midSample < slice.ownedStartSample
            || midSample >= slice.ownedEndSample) {
            continue;
        }
        kept.append(utterance);
    }
    std::stable_sort(kept.begin(), kept.end(),
                     [](const AsrUtterance &a, const AsrUtterance &b) {
                         return a.startMs < b.startMs;
                     });
    return kept;
}

void appendWavLE16(QByteArray &out, quint16 value)
{
    out.append(char(value & 0xff));
    out.append(char((value >> 8) & 0xff));
}

void appendWavLE32(QByteArray &out, quint32 value)
{
    out.append(char(value & 0xff));
    out.append(char((value >> 8) & 0xff));
    out.append(char((value >> 16) & 0xff));
    out.append(char((value >> 24) & 0xff));
}

// 从已有 16kHz/单声道/16-bit WAV 中截取一段 PCM 数据并写成新的 WAV。
// 使用固定大小缓冲区流式复制，避免分片二分时把整段 PCM 读入内存。
bool writeWavSliceFromFile(const QString &sourcePath, qint64 dataOffsetBytes,
                           qint64 dataLengthBytes, const QString &targetPath,
                           QString *error)
{
    const auto fail = [&](const QString &message) {
        if (error) {
            *error = message;
        }
        return false;
    };
    if (dataOffsetBytes < 0 || dataLengthBytes <= 0
        || dataLengthBytes % 2 != 0) {
        return fail(QStringLiteral("拆分 WAV 分片的音频范围无效。"));
    }
    if (dataLengthBytes > qint64(0xffffffffu) - 36) {
        return fail(QStringLiteral("拆分后的 WAV 分片过大。"));
    }
    QFile source(sourcePath);
    if (!source.open(QIODevice::ReadOnly)) {
        return fail(QStringLiteral("无法读取 WAV 分片：%1").arg(source.errorString()));
    }
    const qint64 sourceSize = source.size();
    if (sourceSize < 44) {
        return fail(QStringLiteral("WAV 分片格式无效。"));
    }
    if (dataOffsetBytes + dataLengthBytes > sourceSize - 44) {
        return fail(QStringLiteral("拆分 WAV 分片时音频范围越界。"));
    }
    const QByteArray riff = source.read(12);
    if (riff.size() < 12 || !riff.startsWith("RIFF")
        || riff.mid(8, 4) != "WAVE") {
        return fail(QStringLiteral("WAV 分片格式无效。"));
    }
    if (!source.seek(0)) {
        return fail(QStringLiteral("无法定位 WAV 分片。"));
    }

    const QFileInfo targetInfo(targetPath);
    if (!QDir().mkpath(targetInfo.absolutePath())) {
        return fail(QStringLiteral("无法创建 WAV 输出目录：%1")
                        .arg(targetInfo.absolutePath()));
    }
    QFile target(targetPath);
    if (!target.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return fail(QStringLiteral("无法写入 WAV 文件：%1").arg(target.errorString()));
    }

    QByteArray header;
    header.reserve(44);
    header.append("RIFF", 4);
    appendWavLE32(header, quint32(36 + dataLengthBytes));
    header.append("WAVE", 4);
    header.append("fmt ", 4);
    appendWavLE32(header, 16u);
    appendWavLE16(header, 1u); // PCM
    appendWavLE16(header, quint16(kAsrChunkChannels));
    appendWavLE32(header, quint32(kAsrChunkSampleRate));
    appendWavLE32(header,
                  quint32(kAsrChunkSampleRate * kAsrChunkChannels * 2));
    appendWavLE16(header, quint16(kAsrChunkChannels * 2));
    appendWavLE16(header, 16u);
    header.append("data", 4);
    appendWavLE32(header, quint32(dataLengthBytes));
    if (target.write(header) != header.size()) {
        target.close();
        QFile::remove(targetPath);
        return fail(QStringLiteral("写入 WAV 文件失败：%1").arg(target.errorString()));
    }
    if (!source.seek(44 + dataOffsetBytes)) {
        target.close();
        QFile::remove(targetPath);
        return fail(QStringLiteral("无法定位 WAV 分片音频数据。"));
    }
    constexpr qint64 kCopyBufferBytes = 4LL * 1024 * 1024;
    qint64 remaining = dataLengthBytes;
    while (remaining > 0) {
        const QByteArray chunk =
            source.read(qMin<qint64>(remaining, kCopyBufferBytes));
        if (chunk.isEmpty()) {
            target.close();
            QFile::remove(targetPath);
            return fail(QStringLiteral("读取 WAV 分片数据失败。"));
        }
        if (target.write(chunk) != chunk.size()) {
            target.close();
            QFile::remove(targetPath);
            return fail(QStringLiteral("写入 WAV 文件失败：%1")
                            .arg(target.errorString()));
        }
        remaining -= chunk.size();
    }
    if (!target.flush()) {
        target.close();
        QFile::remove(targetPath);
        return fail(QStringLiteral("写入 WAV 文件失败：%1").arg(target.errorString()));
    }
    target.close();
    return true;
}

bool validateChunkTranscript(const AsrTranscript &chunk, const AsrAudioSlice &slice,
                             QString *error);
QString transcriptTextFromUtterances(const QVector<AsrUtterance> &utterances);

struct AsrChunkJobInput
{
    int serial = 0;
    int ordinal = 0;
    QString wavPath;
    QString databasePath;
    QString gatewayBaseUrl;
    QString apiKey;
    QString fingerprint;
    qint64 sourceId = -1;
    AsrAudioSlice slice;
    AsrAudioChunkOptions options;
};

struct AsrChunkJobResult
{
    int ordinal = 0;
    bool ok = false;
    bool cached = false;
    QString error;
    QVector<AsrUtterance> utterances;
    qint64 ownedStartMs = 0;
    qint64 ownedEndMs = 0;
};

// 每个 ASR 分片在独立工作线程中执行：使用线程内独立的 HttpClient 与 SQLite
// 连接；缓存命中时跳过上传与识别；失败时二分重试；限流时退避重试。
AsrChunkJobResult executeAsrChunkJob(
    const AsrChunkJobInput &input, std::atomic<bool> *abortFlag, QMutex *dbMutex,
    const std::function<void(const QString &)> &onStatus)
{
    AsrChunkJobResult result;
    result.ordinal = input.ordinal;
    result.ownedStartMs =
        qRound64(double(input.slice.ownedStartSample) * 1000.0
                 / double(kAsrChunkSampleRate));
    result.ownedEndMs =
        qRound64(double(input.slice.ownedEndSample) * 1000.0
                 / double(kAsrChunkSampleRate));

    const auto aborted = [abortFlag] {
        return abortFlag && abortFlag->load();
    };
    const auto setError = [&result](const QString &message) {
        result.ok = false;
        result.error = message;
    };

    MediaRepository repository(input.databasePath);
    QString repoError;
    {
        QMutexLocker locker(dbMutex);
        if (!repository.open(&repoError)) {
            setError(QStringLiteral("本地数据库不可用：%1").arg(repoError));
            return result;
        }
    }

    HttpClient http;
    CapCutMateClient capcut(&http);
    AsrClient asr(&http);

    std::function<bool(const AsrAudioSlice &, const QString &, int,
                       QVector<AsrUtterance> *, bool *)>
        processSlice;

    processSlice = [&](const AsrAudioSlice &slice, const QString &wavPath,
                       int depth, QVector<AsrUtterance> *ownedOut,
                       bool *cacheHit) -> bool {
        *cacheHit = false;
        if (aborted()) {
            setError(QStringLiteral("已取消"));
            return false;
        }

        const QString cacheKey = asrChunkCacheKey(input.fingerprint, slice);
        const qint64 ownedLength = slice.ownedEndSample - slice.ownedStartSample;
        const qint64 minSplitSamples =
            qMax<qint64>(1, input.options.minSplitDurationMs)
            * (kAsrChunkSampleRate / 1000);
        const bool canSplit =
            ownedLength > minSplitSamples && depth < 20;

        // 校验缓存：命中则直接返回，不再上传。
        AsrTranscript cachedChunk;
        bool cacheFound = false;
        QString cacheError;
        {
            QMutexLocker locker(dbMutex);
            if (!repository.loadCachedAsrChunk(input.sourceId, cacheKey,
                                               &cachedChunk, &cacheFound,
                                               &cacheError)) {
                qWarning() << "读取分片 ASR 缓存失败，忽略缓存:" << cacheError;
                Telemetry::reportDegraded(
                    QStringLiteral("liveclip"), QStringLiteral("读取分片 ASR 缓存失败"),
                    QStringLiteral("sourceId=%1; error=%2")
                        .arg(input.sourceId).arg(cacheError),
                    QString::number(input.sourceId), QStringLiteral("asr_cache"));
                cacheFound = false;
            }
        }
        if (cacheFound) {
            *ownedOut = cachedChunk.utterances;
            *cacheHit = true;
            return true;
        }

        const auto splitAndProcess = [&](const QString &reason) -> bool {
            if (!canSplit) {
                setError(reason);
                return false;
            }
            const qint64 mid = slice.ownedStartSample + ownedLength / 2;
            const qint64 contextSamples =
                qMax<qint64>(0, input.options.contextMs)
                * (kAsrChunkSampleRate / 1000);
            const qint64 totalSamples = slice.totalSamples;
            const auto makeChild = [&](qint64 childOwnedStart,
                                       qint64 childOwnedEnd) {
                AsrAudioSlice child;
                child.ownedStartSample = childOwnedStart;
                child.ownedEndSample = childOwnedEnd;
                child.audioStartSample =
                    qMax<qint64>(0, childOwnedStart - contextSamples);
                child.audioEndSample =
                    qMin(totalSamples, childOwnedEnd + contextSamples);
                child.totalSamples = totalSamples;
                return child;
            };
            const AsrAudioSlice leftSlice =
                makeChild(slice.ownedStartSample, mid);
            const AsrAudioSlice rightSlice =
                makeChild(mid, slice.ownedEndSample);
            const qint64 parentAudioBytes =
                (slice.audioEndSample - slice.audioStartSample) * 2;
            const auto childRange = [&](const AsrAudioSlice &child,
                                        qint64 *offsetBytes,
                                        qint64 *lengthBytes) -> bool {
                const qint64 startByte =
                    (child.audioStartSample - slice.audioStartSample) * 2;
                const qint64 byteLength =
                    (child.audioEndSample - child.audioStartSample) * 2;
                if (startByte < 0 || byteLength <= 0
                    || startByte + byteLength > parentAudioBytes) {
                    return false;
                }
                *offsetBytes = startByte;
                *lengthBytes = byteLength;
                return true;
            };
            qint64 leftOffset = 0;
            qint64 leftLength = 0;
            qint64 rightOffset = 0;
            qint64 rightLength = 0;
            if (!childRange(leftSlice, &leftOffset, &leftLength)
                || !childRange(rightSlice, &rightOffset, &rightLength)) {
                setError(QStringLiteral("拆分 ASR 分片失败：音频范围无效。"));
                return false;
            }
            const QString base =
                wavPath.endsWith(QLatin1String(".wav"), Qt::CaseInsensitive)
                    ? wavPath.left(wavPath.size() - 4)
                    : wavPath;
            const QString leftPath =
                QStringLiteral("%1_s%2_l.wav").arg(base).arg(depth + 1);
            const QString rightPath =
                QStringLiteral("%1_s%2_r.wav").arg(base).arg(depth + 1);
            // 直接从父 WAV 流式截取左右子分片，不再把整段 PCM 读入内存。
            QString writeError;
            if (!writeWavSliceFromFile(wavPath, leftOffset, leftLength, leftPath,
                                       &writeError)
                || !writeWavSliceFromFile(wavPath, rightOffset, rightLength,
                                          rightPath, &writeError)) {
                QFile::remove(leftPath);
                QFile::remove(rightPath);
                setError(writeError);
                return false;
            }
            qInfo() << "ASR 分片二分重试:" << reason << "ordinal:"
                    << input.ordinal << "owned:" << slice.ownedStartSample
                    << slice.ownedEndSample;
            QVector<AsrUtterance> leftOwned;
            QVector<AsrUtterance> rightOwned;
            bool leftCached = false;
            bool rightCached = false;
            const bool leftOk =
                processSlice(leftSlice, leftPath, depth + 1, &leftOwned,
                             &leftCached);
            QFile::remove(leftPath);
            if (!leftOk) {
                QFile::remove(rightPath);
                return false;
            }
            if (aborted()) {
                QFile::remove(rightPath);
                setError(QStringLiteral("已取消"));
                return false;
            }
            const bool rightOk =
                processSlice(rightSlice, rightPath, depth + 1, &rightOwned,
                             &rightCached);
            QFile::remove(rightPath);
            if (!rightOk) {
                return false;
            }
            ownedOut->clear();
            ownedOut->reserve(leftOwned.size() + rightOwned.size());
            ownedOut->append(leftOwned);
            ownedOut->append(rightOwned);
            std::stable_sort(ownedOut->begin(), ownedOut->end(),
                             [](const AsrUtterance &a, const AsrUtterance &b) {
                                 return a.startMs < b.startMs;
                             });
            return true;
        };

        // 上传分片音频；CapCutMateClient 内部对限流/瞬时错误做退避重试。
        QString audioUrl;
        QString uploadError;
        const bool uploadOk = capcut.uploadFile(
            wavPath, input.apiKey, &audioUrl, &uploadError,
            [&] { return aborted(); });
        if (!uploadOk) {
            if (aborted()) {
                setError(QStringLiteral("已取消"));
                return false;
            }
            if (isSplitWorthyAsrError(uploadError)) {
                return splitAndProcess(uploadError);
            }
            setError(uploadError.isEmpty()
                         ? QStringLiteral("音频分片上传失败。")
                         : uploadError);
            return false;
        }

        AsrTranscript localTranscript;
        QString transcribeError;
        bool transcribed = false;
        bool validationRetryAvailable = true;
        int transientAttempts = 0;
        while (true) {
            if (aborted()) {
                setError(QStringLiteral("已取消"));
                return false;
            }
            int httpStatus = 0;
            int retryAfterMs = 0;
            AsrTranscript candidate;
            QString attemptError;
            bool taskSubmitted = false;
            bool taskTerminalFailure = false;
            if (asr.transcribeAsync(
                    audioUrl, input.gatewayBaseUrl, input.apiKey, &candidate,
                    &attemptError, &httpStatus, &retryAfterMs,
                    [&] { return aborted(); }, &taskSubmitted,
                    &taskTerminalFailure)) {
                QString validationError;
                if (validateChunkTranscript(candidate, slice,
                                            &validationError)) {
                    localTranscript = candidate;
                    transcribed = true;
                    break;
                }
                transcribeError = validationError;
                if (validationRetryAvailable) {
                    validationRetryAvailable = false;
                    continue;
                }
                return splitAndProcess(validationError);
            }
            if (aborted()) {
                setError(QStringLiteral("已取消"));
                return false;
            }
            transcribeError = attemptError;
            // 异步任务已经在网关侧创建：查询阶段的瞬时错误/等待超时不能再
            // 重发或二分（服务端任务可能仍在执行并计费）；只有任务明确进入
            // 终态失败时才允许沿用原来的重试/二分策略。
            if (taskSubmitted && !taskTerminalFailure) {
                break;
            }
            const bool rateLimited =
                isRateLimitError(httpStatus, attemptError);
            if (!rateLimited && isSplitWorthyAsrError(attemptError)) {
                return splitAndProcess(attemptError);
            }
            if (rateLimited || isTransientServerError(httpStatus, attemptError)) {
                if (transientAttempts + 1 < kAsrMaxTransientAttempts) {
                    const int delayMs = computeBackoffDelayMs(
                        transientAttempts, kAsrBackoffBaseMs,
                        kAsrBackoffMaxMs, retryAfterMs);
                    ++transientAttempts;
                    if (onStatus) {
                        onStatus(QStringLiteral("%1，%2 秒后重试（%3/%4）…")
                                     .arg(rateLimited
                                              ? QStringLiteral("服务限流")
                                              : QStringLiteral("请求波动"))
                                     .arg(qMax(1, (delayMs + 999) / 1000))
                                     .arg(transientAttempts + 1)
                                     .arg(kAsrMaxTransientAttempts));
                    }
                    if (!sleepInterruptible(delayMs, abortFlag)) {
                        setError(QStringLiteral("已取消"));
                        return false;
                    }
                    continue;
                }
                break;
            }
            break;
        }
        if (!transcribed) {
            setError(transcribeError.isEmpty()
                         ? QStringLiteral("ASR 识别失败。")
                         : transcribeError);
            return false;
        }

        const QVector<AsrUtterance> kept =
            trimmedOwnedUtterances(localTranscript, slice);
        AsrTranscript ownedChunk;
        ownedChunk.utterances = kept;
        ownedChunk.text = transcriptTextFromUtterances(kept);
        QString saveError;
        {
            QMutexLocker locker(dbMutex);
            if (!repository.saveAsrChunk(input.sourceId, cacheKey, ownedChunk,
                                         &saveError)) {
                qWarning() << "保存分片 ASR 缓存失败:" << saveError;
                Telemetry::reportDegraded(
                    QStringLiteral("liveclip"), QStringLiteral("保存分片 ASR 缓存失败"),
                    QStringLiteral("sourceId=%1; error=%2")
                        .arg(input.sourceId).arg(saveError),
                    QString::number(input.sourceId), QStringLiteral("asr_cache"));
            }
        }
        *ownedOut = kept;
        return true;
    };

    QVector<AsrUtterance> owned;
    bool cacheHit = false;
    const bool ok =
        processSlice(input.slice, input.wavPath, 0, &owned, &cacheHit);
    QFile::remove(input.wavPath);
    if (!ok) {
        if (abortFlag) {
            abortFlag->store(true);
        }
        if (result.error.isEmpty()) {
            result.error = QStringLiteral("ASR 分片处理失败。");
        }
        return result;
    }
    result.ok = true;
    result.cached = cacheHit;
    result.utterances = owned;
    return result;
}

bool validateChunkTranscript(const AsrTranscript &chunk, const AsrAudioSlice &slice,
                             QString *error)
{
    const qint64 durationMs = qRound64(
        double(slice.audioEndSample - slice.audioStartSample) * 1000.0
        / double(kAsrChunkSampleRate));
    constexpr qint64 kToleranceMs = 3000;
    for (const AsrUtterance &utterance : chunk.utterances) {
        if (utterance.endMs <= utterance.startMs) {
            if (error) {
                *error = QStringLiteral("ASR 返回的句段起止时间无效。");
            }
            return false;
        }
        if (utterance.startMs < 0 || utterance.endMs > durationMs + kToleranceMs) {
            if (error) {
                *error = QStringLiteral("ASR 返回的时间戳越界（%1–%2ms，分片时长 %3ms）。")
                             .arg(utterance.startMs)
                             .arg(utterance.endMs)
                             .arg(durationMs);
            }
            return false;
        }
        for (const AsrWord &word : utterance.words) {
            if (word.startMs < 0 || word.endMs > durationMs + kToleranceMs) {
                if (error) {
                    *error = QStringLiteral("ASR 返回的逐词时间戳越界。");
                }
                return false;
            }
        }
    }
    return true;
}

QString transcriptTextFromUtterances(const QVector<AsrUtterance> &utterances)
{
    QStringList texts;
    texts.reserve(utterances.size());
    for (const AsrUtterance &utterance : utterances) {
        texts.append(utterance.text);
    }
    return texts.join(QString());
}

QString normalizeUtteranceText(const QString &text)
{
    QString normalized;
    normalized.reserve(text.size());
    for (const QChar ch : text) {
        if (ch.isLetterOrNumber()) {
            normalized.append(ch.toLower());
        }
    }
    return normalized;
}

// 相邻分片在切点两侧有重叠上下文；ASR 对重叠区的切句可能略有差异，
// 或时间戳有几十毫秒抖动。这里在合并时做一次保守去重：时间明显重叠且
// 文本相同/包含（或几乎完全重叠）的两句只保留信息更完整的一条。
void appendMergedUtterance(QVector<AsrUtterance> &merged,
                           const AsrUtterance &utterance)
{
    const QString newNorm = normalizeUtteranceText(utterance.text);
    const int checkStart = qMax(0, int(merged.size()) - 100);
    for (int i = int(merged.size()) - 1; i >= checkStart; --i) {
        const AsrUtterance &prev = merged.at(i);
        const qint64 overlap =
            qMin(prev.endMs, utterance.endMs) - qMax(prev.startMs, utterance.startMs);
        if (overlap <= 0) {
            continue;
        }
        const qint64 prevDur = qMax<qint64>(1, prev.endMs - prev.startMs);
        const qint64 newDur = qMax<qint64>(1, utterance.endMs - utterance.startMs);
        const qint64 minDur = qMin(prevDur, newDur);
        const QString prevNorm = normalizeUtteranceText(prev.text);
        const bool related = !newNorm.isEmpty() && !prevNorm.isEmpty()
            && (newNorm == prevNorm || prevNorm.contains(newNorm)
                || newNorm.contains(prevNorm));
        const bool duplicate = (related && overlap * 2 >= minDur)
            || overlap * 10 >= minDur * 9;
        if (!duplicate) {
            continue;
        }
        if (newNorm.size() > prevNorm.size()) {
            merged[i] = utterance;
        }
        return;
    }
    merged.append(utterance);
}

PipelineUi::Candidate candidateFromProject(const SelectedProject &project, int index,
                                           int segmentIndex = 0)
{
    PipelineUi::Candidate candidate;
    candidate.index = index;
    candidate.segmentIndex = segmentIndex;
    candidate.title = project.title.isEmpty() ? QStringLiteral("直播切片") : project.title;
    candidate.description = project.description;
    candidate.topics = project.topics;
    candidate.durationMs = totalDuration(project.ranges);
    candidate.rangeCount = project.ranges.size();
    candidate.captionCount = project.captions.size();
    candidate.sourceSentenceCount = project.captions.size();
    if (!project.ranges.isEmpty()) {
        candidate.startMs = project.ranges.first().startMs;
        candidate.endMs = project.ranges.last().endMs;
        candidate.range = PipelineUi::formatRange(candidate.startMs, candidate.endMs);
    }
    return candidate;
}

// 每条成片从下列样式中随机挑一种，字体与动画名称均为剪映小助手支持的值。
const QVector<CapCutCaptionStyle> &captionStylePresets()
{
    static const QVector<CapCutCaptionStyle> presets = {
        {QStringLiteral("新青年体"), 8, QStringLiteral("#ffffff"),
         QStringLiteral("#000000"), QString()},
        {QStringLiteral("飞扬行书"), 8, QStringLiteral("#ffde00"),
         QStringLiteral("#000000"), QString()},
        {QStringLiteral("荔枝体"), 8, QStringLiteral("#ffffff"),
         QStringLiteral("#000000"), QStringLiteral("打字机 II")},
        {QStringLiteral("金陵体"), 8, QStringLiteral("#000000"),
         QStringLiteral("#ffffff"), QStringLiteral("向右缓入")},
        {QStringLiteral("后现代体"), 8, QStringLiteral("#ffffff"),
         QStringLiteral("#fe8a80"), QString()},
        {QStringLiteral("墩墩体"), 8, QStringLiteral("#ffffff"),
         QStringLiteral("#ff1837"), QStringLiteral("打字光标")},
        {QStringLiteral("文研体"), 8, QStringLiteral("#ffffff"),
         QStringLiteral("#ff1837"), QStringLiteral("向右擦除")},
        {QStringLiteral("古印宋简"), 8, QStringLiteral("#ffffff"),
         QStringLiteral("#000000"), QStringLiteral("日出")},
        {QStringLiteral("山雁体"), 8, QStringLiteral("#ffffff"),
         QStringLiteral("#000000"), QStringLiteral("波浪弹入")},
        {QStringLiteral("俊雅体"), 8, QStringLiteral("#ffffff"),
         QStringLiteral("#000000"), QString()},
        {QStringLiteral("风雅宋"), 8, QStringLiteral("#ab4a37"),
         QStringLiteral("#ffffff"), QString()},
        {QStringLiteral("挥墨体"), 8, QStringLiteral("#ab4a37"),
         QStringLiteral("#ffffff"), QStringLiteral("渐显")},
    };
    return presets;
}

CapCutCaptionStyle randomCaptionStyle()
{
    const QVector<CapCutCaptionStyle> &presets = captionStylePresets();
    return presets.at(QRandomGenerator::global()->bounded(int(presets.size())));
}

// 自动成片包装：特效候选池（名称与剪映桌面端一致）及各自的时长约束。
// 与 clipflow-ai v3 advanced 模板保持同一份名单。
struct EffectPreset
{
    const char *title;
    qint64 minUs = 3'000'000;
    qint64 maxUs = 5'000'000;
};

const QVector<EffectPreset> &effectPresets()
{
    static const QVector<EffectPreset> presets = {
        {"发光 II"},
        {"ktv灯光"},
        {"三格漫画"},
        {"人鱼滤镜"},
        {"仙女变身 II"},
        {"夸夸弹幕"},
        {"小花花"},
        {"少女心"},
        {"少女星闪"},
        {"庆祝彩带"},
        {"彩虹射线"},
        {"抖动"},
        {"撒星星"},
        {"撒星星 II"},
        {"撕纸涂鸦边框"},
        {"星光"},
        {"星光 II"},
        {"星光绽放"},
        {"星星闪烁"},
        {"星雨"},
        {"暗角"},
        {"变清晰"},
        {"镜像"},
        {"录制边框 II"},
        {"录制边框 III"},
        {"录制边框 IIII"},
        {"简约边框"},
        {"手绘拍摄器"},
        {"白色线框"},
        {"秋日暖黄"},
        {"渐渐放大"},
        // 闪光类特效只停留一瞬，缩短时长避免盖住整句解说。
        {"咔嚓", 100'000, 1'000'000},
        {"温柔细闪"},
        {"细闪 II"},
        {"星夜"},
    };
    return presets;
}

// 自动贴纸：与 clipflow-ai v3 advanced/medium 模板保持同一份素材池与坐标。
// 单次成片随机挑一张，贴在 3–10 秒的字幕窗口上。
struct StickerPreset
{
    const char *name;
    const char *stickerId;
    int transformX = 0;
    int transformY = 0;
    double scale = 1.0;
};

constexpr qint64 kStickerMinDurationUs = 3'000'000;
constexpr qint64 kStickerMaxDurationUs = 10'000'000;

const QVector<StickerPreset> &stickerPresets()
{
    static const QVector<StickerPreset> presets = {
        {"WOW英文发光手写字", "7446241135808400664", -597, 1437, 0.6},
        {"Wow 哇哦 爆炸框", "7451806976591351066", 450, -1290, 1.5},
        {"东北话嘎嘎香好好吃点赞", "7320536109421743396", -660, 1500, 1.0},
        {"促销-推荐", "7511614047159209278", -660, 1500, 1.0},
        {"互动引导推荐", "7457470334497770776", -660, 1500, 1.0},
        {"美妆情绪表达太美啦", "7419883362036321555", -660, 1500, 1.0},
        {"超Nice", "7576165100781079870", -660, 1500, 1.0},
        {"爆款推荐", "7427495509792738610", -660, 1500, 1.0},
        {"强烈推荐", "7419269230199065895", -660, 1500, 1.0},
        {"膨胀风互动引导橙色推荐", "7332009879277817100", -660, 1500, 1.0},
        {"星星跳跃", "7640102113392987416", -660, 1500, 1.0},
        {"促销-千万别错过", "7511630681584274712", -660, 1500, 1.0},
        {"促销-好物分享", "7511668505528241432", -660, 1500, 1.0},
        {"燃爆全场爆炸贴文字", "7429213485097143564", -660, 1500, 1.0},
        {"满分", "7511728644570598718", -660, 1500, 1.0},
        {"wow", "7021054635322395934", -660, 1500, 0.6},
    };
    return presets;
}

// 自动成片包装：滤镜候选池，与 v3 模板一致。
const QStringList &filterTitles()
{
    static const QStringList titles = {
        QStringLiteral("画质高清"), QStringLiteral("清透感"),
        QStringLiteral("电影镜头"), QStringLiteral("电影画质"),
        QStringLiteral("电影柔光"), QStringLiteral("电影感增强"),
        QStringLiteral("电影光感"), QStringLiteral("甜妹感"),
        QStringLiteral("漫空"),     QStringLiteral("港风夜景"),
    };
    return titles;
}

// 自动成片包装：转场候选池，与 clipflow-ai v3 advanced 模板保持同一份名单。
const QStringList &transitionTitles()
{
    static const QStringList titles = {
        QStringLiteral("叠化"),     QStringLiteral("叠加"),
        QStringLiteral("闪黑"),     QStringLiteral("闪白"),
        QStringLiteral("相片切换"), QStringLiteral("翻页"),
        QStringLiteral("左移"),     QStringLiteral("立体旋转"),
        QStringLiteral("右移"),     QStringLiteral("卡片弹出"),
        QStringLiteral("上下翻页"), QStringLiteral("上移"),
        QStringLiteral("下移"),     QStringLiteral("旋转圆盘"),
        QStringLiteral("立体翻转"), QStringLiteral("推近"),
        QStringLiteral("拉远"),     QStringLiteral("向左"),
        QStringLiteral("向右"),     QStringLiteral("抖动"),
        QStringLiteral("吸入"),     QStringLiteral("放射"),
        QStringLiteral("震动"),     QStringLiteral("向下"),
        QStringLiteral("向上"),     QStringLiteral("顺时针旋转"),
        QStringLiteral("逆时针旋转"), QStringLiteral("向右下"),
        QStringLiteral("向左下"),   QStringLiteral("向下拖拽"),
        QStringLiteral("向下抖动"), QStringLiteral("旋转震动"),
        QStringLiteral("扭曲弹动"), QStringLiteral("眨眼"),
        QStringLiteral("流光"),
    };
    return titles;
}

// 自动 BGM：音量沿用 clipflow-ai v3 模板的 DEFAULT_BGM_VOLUME（0–1）。
constexpr double kBgmVolume = 0.1;

// 与 v3 的 build_bgm_audio_infos 一致：BGM 长于成片时截断为单段；短于成片时
// 按整首长度循环铺轨，末段不足一整首时仍用同一 URL 铺满剩余时长。
QVector<CapCutAudioInfo> buildBgmAudioInfos(qint64 videoDurationUs,
                                            qint64 bgmDurationUs,
                                            const QString &audioUrl)
{
    QVector<CapCutAudioInfo> infos;
    const QString url = audioUrl.trimmed();
    if (videoDurationUs <= 0 || bgmDurationUs <= 0 || url.isEmpty()) {
        return infos;
    }

    qint64 positionUs = 0;
    while (positionUs < videoDurationUs) {
        const qint64 segmentEndUs =
            positionUs + qMin(bgmDurationUs, videoDurationUs - positionUs);
        infos.append({url, positionUs, segmentEndUs, kBgmVolume});
        positionUs = segmentEndUs;
    }
    return infos;
}

// 自动音效：音量沿用 clipflow-ai v3 advanced 模板的 0.1。
constexpr double kSfxVolume = 0.1;

// 内置音效目录只有名称与资源 ID；选择语义沿用 v3 模板，按名称补齐 usage_hint。
QString sfxUsageHintForName(const QString &name)
{
    static const QHash<QString, QString> hints = {
        {QStringLiteral("一滴水滴声"),
         QStringLiteral("口语闲聊轻氛围音：日常叙述、过渡、普通讲解")},
        {QStringLiteral("字幕音效-嘭"),
         QStringLiteral("重点强调重音音效：卖点、数字、结论、强强调")},
        {QStringLiteral("悬疑咚声"),
         QStringLiteral("场景描述氛围感音效：画面感、环境、情绪氛围描写")},
        {QStringLiteral("诡异的滴水声"),
         QStringLiteral("引流引导互动音效：引导关注、点赞、下单、互动号召")},
        {QStringLiteral("读评论提示音"),
         QStringLiteral("用于视频中朗读用户评论时的入场或切换提示")},
        {QStringLiteral("服装分类别场景金币声"),
         QStringLiteral("用于服装类视频的分类切换、商品展示或奖励提示")},
        {QStringLiteral("呼转场音效"),
         QStringLiteral("用于悬疑或惊悚类视频的转场，营造不稳定的过渡效果")},
        {QStringLiteral("划重点拳击声"),
         QStringLiteral("用于强调关键信息、划重点，增强冲击力和注意力吸引")},
        {QStringLiteral("讲卖点"),
         QStringLiteral("用于引出或强调产品卖点，区别于普通重音，带有引导性")},
        {QStringLiteral("开篇提示水滴声"),
         QStringLiteral("用于视频开头吸引注意、引入主题，或章节起始提示")},
        {QStringLiteral("写字幕场景打字声"),
         QStringLiteral("配合字幕逐字出现，模拟打字机效果，增强文字节奏感")},
        {QStringLiteral("抓特写场景弹簧声"),
         QStringLiteral("用于镜头拉近、特写切换或细节突出，增加弹性动感")},
        {QStringLiteral("综艺卡通biu"),
         QStringLiteral("综艺感强调、趣味转场或亮点提示")},
    };
    return hints.value(name,
                       QStringLiteral("通用音效：仅在字幕语义明显匹配时使用"));
}

// 内置音效目录：资源 ID 与展示名称，顺序即音效类别 ID。
// 音频地址与时长仍由素材服务按资源 ID 返回；客户端不依赖 sfx.json 文件。
struct SfxCatalogEntry
{
    QString resourceId;
    QString name;
};

const QVector<SfxCatalogEntry> &sfxCatalog()
{
    static const QVector<SfxCatalogEntry> entries = {
        {QStringLiteral("2123770113113985024"), QStringLiteral("读评论提示音")},
        {QStringLiteral("2123770111855693824"), QStringLiteral("诡异的滴水声")},
        {QStringLiteral("2123770110643539968"), QStringLiteral("讲卖点")},
        {QStringLiteral("2123770109427191808"), QStringLiteral("综艺卡通biu")},
        {QStringLiteral("2123770108227620864"),
         QStringLiteral("服装分类别场景金币声")},
        {QStringLiteral("2123770106927386624"),
         QStringLiteral("抓特写场景弹簧声")},
        {QStringLiteral("2123770105622958080"), QStringLiteral("悬疑咚声")},
        {QStringLiteral("2123770104381444096"),
         QStringLiteral("开篇提示水滴声")},
        {QStringLiteral("2123770103022489600"), QStringLiteral("字幕音效-嘭")},
        {QStringLiteral("2123770101801947136"), QStringLiteral("呼转场音效")},
        {QStringLiteral("2123770100271026176"), QStringLiteral("划重点拳击声")},
        {QStringLiteral("2123770098878517248"),
         QStringLiteral("写字幕场景打字声")},
        {QStringLiteral("2123770097435676672"), QStringLiteral("一滴水滴声")},
    };
    return entries;
}

// 按内置目录的资源 ID 匹配素材服务返回的地址与时长。
QVector<SfxCategory> buildSfxCategories(const QVector<SfxAsset> &assets)
{
    QHash<QString, SfxAsset> byResourceId;
    for (const SfxAsset &asset : assets) {
        byResourceId.insert(asset.resourceId, asset);
    }

    QVector<SfxCategory> categories;
    for (const SfxCatalogEntry &entry : sfxCatalog()) {
        const auto it = byResourceId.constFind(entry.resourceId);
        if (it == byResourceId.constEnd()) {
            qWarning() << "SFX asset not found in assets service:" << entry.name
                       << entry.resourceId;
            Telemetry::reportDegraded(
                QStringLiteral("liveclip"), QStringLiteral("内置音效缺少素材服务资源"),
                QStringLiteral("name=%1; resourceId=%2")
                    .arg(entry.name, entry.resourceId),
                QString(), QStringLiteral("sfx_catalog"));
            continue;
        }
        categories.append({it->name, it->resourceId, it->url, it->durationMs,
                           sfxUsageHintForName(it->name)});
    }
    return categories;
}

bool audioRangesOverlap(const CapCutAudioInfo &left, const CapCutAudioInfo &right)
{
    return left.startUs < right.endUs && right.startUs < left.endUs;
}

// 与 v3 的 dedupe_same_sfx_non_overlapping 一致：同一 URL 在时间轴上重叠时
// 只保留先出现的一条。
QVector<CapCutAudioInfo> dedupeSfxInfos(QVector<CapCutAudioInfo> infos)
{
    std::sort(infos.begin(), infos.end(),
              [](const CapCutAudioInfo &left, const CapCutAudioInfo &right) {
                  return left.startUs < right.startUs;
              });
    QVector<CapCutAudioInfo> kept;
    for (const CapCutAudioInfo &info : infos) {
        bool overlap = false;
        for (const CapCutAudioInfo &existing : kept) {
            if (existing.url == info.url && audioRangesOverlap(info, existing)) {
                overlap = true;
                break;
            }
        }
        if (!overlap) {
            kept.append(info);
        }
    }
    return kept;
}

// 与 v3 的 group_sfx_audio_infos_for_add_audios 一致：同一批内不得有时间线
// 重叠，重叠条目分到不同批次逐次调用 add_audios。
QVector<QVector<CapCutAudioInfo>> groupSfxBatches(QVector<CapCutAudioInfo> infos)
{
    std::sort(infos.begin(), infos.end(),
              [](const CapCutAudioInfo &left, const CapCutAudioInfo &right) {
                  return left.startUs < right.startUs;
              });

    QVector<QVector<CapCutAudioInfo>> batches;
    for (const CapCutAudioInfo &info : infos) {
        bool placed = false;
        for (QVector<CapCutAudioInfo> &batch : batches) {
            bool overlap = false;
            for (const CapCutAudioInfo &existing : batch) {
                if (audioRangesOverlap(info, existing)) {
                    overlap = true;
                    break;
                }
            }
            if (!overlap) {
                batch.append(info);
                placed = true;
                break;
            }
        }
        if (!placed) {
            batches.append(QVector<CapCutAudioInfo>{info});
        }
    }
    return batches;
}

// 片段在成片播放轴上的时长（微秒）；有 scene 区间时以其为准。
qint64 videoPlaybackDurationUs(const CapCutVideoInfo &video)
{
    if (video.sceneStartUs >= 0 && video.sceneEndUs > video.sceneStartUs) {
        return video.sceneEndUs - video.sceneStartUs;
    }
    return video.endUs - video.startUs;
}

// 与 v3 模板一致：每个草稿只随机挑一对相邻切片、只用一种转场，时长 800ms。
// 两段都需长于转场时长，避免转场吞掉过短的片段。
constexpr qint64 kTransitionDurationUs = 800'000;

// 返回可加转场的左段索引；所有相邻组合都不满足时长时返回 -1。
int pickTransitionPairIndex(const QVector<CapCutVideoInfo> &videos, qint64 minUs)
{
    QVector<int> candidates;
    for (int i = 0; i + 1 < videos.size(); ++i) {
        if (videoPlaybackDurationUs(videos.at(i)) <= minUs) {
            continue;
        }
        if (videoPlaybackDurationUs(videos.at(i + 1)) <= minUs) {
            continue;
        }
        candidates.append(i);
    }
    if (candidates.isEmpty()) {
        return -1;
    }
    return candidates.at(
        QRandomGenerator::global()->bounded(int(candidates.size())));
}

// 平台去重参数：与 v3 素材库成片（clipflow-ai
// src/clip_editor/dedup/constants.py）固定口径一致。
// 每次成片注入 5 张、单张 20 秒、透明度 3%、原始尺寸、位置在画布中心附近随机。
constexpr int kDedupImageCount = 5;
constexpr qint64 kDedupImageDurationUs = 20'000'000;
constexpr double kDedupImageAlpha = 0.03;
constexpr double kDedupImageScale = 1.0;
// 位置随机范围：capcut-mate 的 transform 像素单位，原点在画布中心、y 轴向上。
constexpr int kDedupTransformXMin = -1080;
constexpr int kDedupTransformXMax = 1080;
constexpr int kDedupTransformYMin = -1920;
constexpr int kDedupTransformYMax = 1920;
// 每段切片独立等比放大 0%–10%（系数 [1.0, 1.1]）。
constexpr double kDedupRandomScaleMin = 1.0;
constexpr double kDedupRandomScaleMax = 1.1;
// 素材服务中「去重」标签的图片；运营侧摘掉标签即可停用叠层，无需发版。
const QString kDedupImageTag = QStringLiteral("去重");

// 单张去重图片的落点：时间窗 + 位置。
struct DedupImagePlacement
{
    QString resourceId;
    QString url; // 仅作为参考；写入草稿前优先用 resourceId 重新获取
    qint64 startUs = 0;
    qint64 endUs = 0;
    int transformX = 0;
    int transformY = 0;
};

double randomDedupScale()
{
    return kDedupRandomScaleMin
        + (kDedupRandomScaleMax - kDedupRandomScaleMin)
            * QRandomGenerator::global()->generateDouble();
}

// 在 [0, totalUs - durationUs] 内随机取起点；窗口不大于 0 时固定为 0。
qint64 randomDedupStartUs(qint64 totalUs, qint64 durationUs)
{
    const qint64 window = totalUs - durationUs;
    if (window <= 0) {
        return 0;
    }
    return qint64(QRandomGenerator::global()->generateDouble() * double(window));
}

// 两端各收 1，严格落在开区间 (min, max) 内，与参考实现一致。
int randomDedupTransform(int min, int max)
{
    return QRandomGenerator::global()->bounded(min + 1, max);
}

// 为每张图片生成随机时间窗与随机坐标；短成片自动把时长钳到总时长。
QVector<DedupImagePlacement> buildDedupPlacements(const QVector<ImageAsset> &images,
                                                  qint64 totalUs)
{
    QVector<DedupImagePlacement> placements;
    if (totalUs <= 0) {
        return placements;
    }
    const qint64 durationUs = qMin(kDedupImageDurationUs, totalUs);
    for (const ImageAsset &image : images) {
        if (image.url.trimmed().isEmpty()) {
            continue;
        }
        DedupImagePlacement placement;
        placement.resourceId = image.resourceId;
        placement.url = image.url;
        placement.startUs = randomDedupStartUs(totalUs, durationUs);
        placement.endUs = placement.startUs + durationUs;
        placement.transformX =
            randomDedupTransform(kDedupTransformXMin, kDedupTransformXMax);
        placement.transformY =
            randomDedupTransform(kDedupTransformYMin, kDedupTransformYMax);
        placements.append(placement);
    }
    return placements;
}

struct CaptionWindow
{
    int startIndex = 0;
    int endIndex = 0;
};

// 与 v3 的 select_random_effect_time_range_us 一致：在字幕时间轴上枚举所有
// 时长落在 [minUs, maxUs] 的连续窗口并随机挑一段，让特效贴着解说节奏出现。
// 没有满足条件的窗口时跳过本次特效。
bool pickRandomEffectWindow(const QVector<CapCutCaption> &captions, qint64 minUs,
                            qint64 maxUs, qint64 *startUs, qint64 *endUs)
{
    QVector<CaptionWindow> windows;
    for (int start = 0; start < captions.size(); ++start) {
        for (int end = start; end < captions.size(); ++end) {
            const qint64 spanUs =
                captions.at(end).endUs - captions.at(start).startUs;
            if (spanUs < minUs) {
                continue;
            }
            if (spanUs > maxUs) {
                break;
            }
            windows.append({start, end});
        }
    }
    if (windows.isEmpty()) {
        return false;
    }
    const CaptionWindow window =
        windows.at(QRandomGenerator::global()->bounded(int(windows.size())));
    *startUs = captions.at(window.startIndex).startUs;
    *endUs = captions.at(window.endIndex).endUs;
    return true;
}

// 单条字幕最多 15 个字；超长 ASR 句段在拆分阶段切成多条独立字幕，
// 不再用换行写进同一条字幕。英文译文跟随中文字幕，不预折行，
// 过长时由剪映自动换行。
constexpr int kCaptionMaxChars = 15;

bool containsCjkCharacter(const QString &text)
{
    for (const QChar ch : text) {
        const ushort code = ch.unicode();
        if ((code >= 0x3400 && code <= 0x4DBF)
            || (code >= 0x4E00 && code <= 0x9FFF)
            || (code >= 0xF900 && code <= 0xFAFF)) {
            return true;
        }
    }
    return false;
}

// 英文字幕沿用中文的颜色与描边，换成更清晰的无衬线字体与略小字号。
CapCutCaptionStyle englishCaptionStyle(const CapCutCaptionStyle &chineseStyle)
{
    CapCutCaptionStyle style = chineseStyle;
    style.font = QStringLiteral("Inter-SemiBold");
    style.fontSize = qMax(5, chineseStyle.fontSize - 2);
    return style;
}

// 英文轨跟随中文字幕：按中文折行后的行数估算位置。行高按字号 ×5 像素，
// 双语行间留白 25px；英文不预折行，按单行估算高度。剪映小助手的
// transform_y 数值约为屏幕像素的 2 倍，单行中文 + 单行英文时结果为 -920，
// 与手工调好的间距一致。
double englishCaptionTransformY(const CapCutCaptionStyle &chineseStyle,
                                int englishFontSize, int chineseLines,
                                int canvasHeight)
{
    const double chineseLinePx = chineseStyle.fontSize * 5.0;
    const double englishLinePx = englishFontSize * 5.0;
    const double chineseCenterPx = -chineseStyle.transformY / 2.0;
    double englishCenterPx = chineseCenterPx
        + chineseLinePx * chineseLines / 2.0 + 25.0 + englishLinePx / 2.0;
    // 英文底部至少留 10px，避免字幕跑出画布。
    const double maxCenterPx = canvasHeight / 2.0 - 10.0 - englishLinePx / 2.0;
    englishCenterPx = qMin(englishCenterPx, maxCenterPx);
    return -2.0 * englishCenterPx;
}

// 判断一句转写是否以句末标点结尾；允许句号后跟引号、括号等收尾符号。
bool endsWithSentenceEnd(const QString &text)
{
    QString trimmed = text.trimmed();
    static const QString trailingMarks = QStringLiteral("”’」』）)》】\"'");
    while (!trimmed.isEmpty() && trailingMarks.contains(trimmed.at(trimmed.size() - 1))) {
        trimmed.chop(1);
    }
    if (trimmed.isEmpty()) {
        return false;
    }
    const QChar last = trimmed.at(trimmed.size() - 1);
    return last == QChar(0x3002)      // 。
        || last == QChar(0xFF01)      // ！
        || last == QChar(0xFF1F)      // ？
        || last == QLatin1Char('.')
        || last == QLatin1Char('!')
        || last == QLatin1Char('?');
}

// 按裁剪规则扩展选中片段 [start, end]：
// 1. 开始向前推 200ms，结束向后推 600ms；
// 2. 开始时间本来为 0 时保持 0，避免出现负值；
// 3. 若 start - 200ms < 前一句结束时间 b1，则开始时间取 (b1 + start) / 2；
// 4. 若有后一句，结束时间取 min(end + 600ms, 后一句开始时间)，避免切入下一句；
//    没有后一句时取 end + 600ms。
ClipRange padSelectedRange(const ClipRange &range,
                           const QVector<AsrUtterance> &utterances)
{
    ClipRange padded = range;

    if (range.startMs <= 0) {
        padded.startMs = 0;
    } else {
        const qint64 candidateStartMs = range.startMs - kClipLeadInMs;
        const AsrUtterance *previous = nullptr;
        for (const AsrUtterance &utterance : utterances) {
            if (utterance.startMs >= range.startMs) {
                break;
            }
            if (utterance.endMs <= range.startMs) {
                previous = &utterance;
            }
        }
        if (previous && candidateStartMs < previous->endMs) {
            padded.startMs = (previous->endMs + range.startMs) / 2;
        } else {
            padded.startMs = qMax<qint64>(0, candidateStartMs);
        }
    }

    const qint64 candidateEndMs = range.endMs + kClipTailOutMs;
    const AsrUtterance *next = nullptr;
    for (const AsrUtterance &utterance : utterances) {
        if (utterance.startMs >= range.endMs) {
            next = &utterance;
            break;
        }
    }
    if (next) {
        // 不取两句中点：最多延伸到下一句开始，保证不覆盖下一句语音。
        padded.endMs = qMin(candidateEndMs, next->startMs);
    } else {
        padded.endMs = candidateEndMs;
    }
    return padded;
}

// 返回目标切点之后一段的起始句索引。优先在 searchRadiusMs 内找离目标最近的
// 句号，找不到时退回离目标最近的句段边界；searchFrom 保证多段切分时索引持续
// 前进，不会切出空段。searchRadiusMs 由单段窗口时长决定：窗口越小，允许的
// 句号偏移越小，避免把 5 分钟的窗口切成 1 分钟或 9 分钟。
int splitIndexNear(const QVector<AsrUtterance> &utterances, qint64 targetMs,
                   int searchFrom, qint64 searchRadiusMs)
{
    int periodSplit = 0;
    qint64 periodDistance = searchRadiusMs + 1;
    int nearestSplit = qMax(1, searchFrom);
    qint64 nearestDistance = -1;

    for (int i = qMax(1, searchFrom); i < utterances.size(); ++i) {
        const qint64 boundaryDistance = qAbs(utterances.at(i).startMs - targetMs);
        if (nearestDistance < 0 || boundaryDistance < nearestDistance) {
            nearestDistance = boundaryDistance;
            nearestSplit = i;
        }

        if (!endsWithSentenceEnd(utterances.at(i - 1).text)) {
            continue;
        }
        // 切点落在上一句的句号之后，按句号结束时间衡量与目标的距离。
        const qint64 distance = qAbs(utterances.at(i - 1).endMs - targetMs);
        if (distance <= searchRadiusMs
            && (periodSplit == 0 || distance < periodDistance)) {
            periodDistance = distance;
            periodSplit = i;
        }
    }

    return periodSplit > 0 ? periodSplit : nearestSplit;
}

} // namespace

LiveClipService::LiveClipService(const LiveClipRequest &request, QObject *parent)
    : QObject(parent)
    , m_request(request)
{
}

void LiveClipService::run()
{
    qInfo() << "Live clip job started for source" << m_request.sourceId;
    qInfo() << "Live clip job config: model"
            << (m_request.llmModel.trimmed().isEmpty()
                    ? QStringLiteral("auto")
                    : m_request.llmModel.trimmed())
            << "promptLabel" << m_request.promptLabel
            << "promptChars" << m_request.promptText.size()
            << "targetClipCount" << m_request.targetClipCount;

    // 失败原因是写进 clip_tasks 并展示给用户的；同时打到应用日志，
    // 避免像之前那样数据库里有记录、日志里却只有一句 job started。
    const auto fail = [this](const QString &message) {
        qWarning() << "Live clip job failed for source" << m_request.sourceId
                   << ":" << message;
        emit finished(false, message);
    };

    m_workDir = QDir(m_request.cacheDir)
                    .filePath(QStringLiteral("clip-jobs/task_%1_source_%2_%3")
                                  .arg(qMax<qint64>(0, m_request.taskId))
                                  .arg(m_request.sourceId)
                                  .arg(QDateTime::currentMSecsSinceEpoch()));
    if (!QDir().mkpath(m_workDir)) {
        fail(QStringLiteral("无法创建临时工作目录：%1").arg(m_workDir));
        return;
    }
    WorkDirCleanup cleanup(m_workDir);

    if (!m_request.budget) {
        m_request.budget = std::make_shared<ClipConcurrencyBudget>();
    }
    if (isCancelRequested()) {
        fail(QStringLiteral("已取消"));
        return;
    }

    if (m_request.apiKey.trimmed().isEmpty()) {
        fail(QStringLiteral(
            "尚未配置 API 密钥，请先到「设置 → 服务连接」填写。"));
        return;
    }
    if (m_request.gatewayBaseUrl.trimmed().isEmpty()) {
        fail(QStringLiteral("API 地址为空，请检查「设置 → 服务连接」。"));
        return;
    }
    if (m_request.promptText.trimmed().isEmpty()) {
        fail(QStringLiteral("未选择选片提示词，请重试。"));
        return;
    }

    // 工作线程内单独打开数据库连接；SQLite 连接不能跨线程复用。
    MediaRepository repository(m_request.databasePath);
    QString error;
    if (!repository.open(&error)) {
        fail(QStringLiteral("本地数据库不可用：%1").arg(error));
        return;
    }

    const MediaSource source = repository.source(m_request.sourceId, &error);
    if (source.id < 0) {
        fail(error);
        return;
    }
    if (source.status != SourceStatus::Ready) {
        fail(source.status == SourceStatus::Recording
                 ? QStringLiteral("源视频仍在录制，请等待录制完成后再生成成片。")
                 : QStringLiteral("源视频不可用，请重新录制或导入。"));
        return;
    }
    const QFileInfo inputInfo(source.localPath);
    if (source.localPath.isEmpty() || !inputInfo.exists() || !inputInfo.isFile()) {
        fail(QStringLiteral("源视频文件不存在：%1").arg(source.localPath));
        return;
    }

    m_sourceDurationMs = qMax<qint64>(0, source.durationMs);
    // 少数来源可能没有写入时长；补一次探测，确保数量规则能生效。
    if (m_sourceDurationMs <= 0 && !source.localPath.isEmpty()) {
        qint64 probedMs = 0;
        if (FfmpegUtils::mediaDurationMs(source.localPath, &probedMs)
            && probedMs > 0) {
            m_sourceDurationMs = probedMs;
        }
    }

    const int requestedClips = m_request.targetClipCount;
    // 成片数量受素材时长约束：每 5 分钟素材最多 1 条，每条最多 60 分钟素材。
    // 弹窗已按同一规则限制输入，这里再做一次防御校验，避免重试/任务恢复绕过。
    if (requestedClips > 0 && m_sourceDurationMs > 0) {
        const int minAllowed = minClipCountForDuration(m_sourceDurationMs);
        const int maxAllowed = maxClipCountForDuration(m_sourceDurationMs);
        if (requestedClips < minAllowed || requestedClips > maxAllowed) {
            fail(QStringLiteral(
                     "素材时长 %1，成片数量需在 %2–%3 条之间：每 5 分钟素材最多"
                     "生成 1 条，数量过多会导致切片重复，可能被抖音等平台判违规；"
                     "每条最多使用 60 分钟素材，数量过少会浪费素材。")
                     .arg(MediaUtils::formatDuration(m_sourceDurationMs))
                     .arg(minAllowed)
                     .arg(maxAllowed));
            return;
        }
    }
    // 自动模式：默认每 30 分钟素材生成 1 条成片。
    const int estimatedChunks = defaultClipCountForDuration(m_sourceDurationMs);

    PipelineUi::Event runStarted;
    runStarted.type = PipelineUi::EventType::RunStarted;
    runStarted.sourceTitle = source.title;
    runStarted.promptLabel = m_request.promptLabel;
    runStarted.durationMs = m_sourceDurationMs;
    // ASR 返回前先按源视频时长预判段数；指定数量时窗口数就是目标条数。
    const int plannedCount = requestedClips > 0 ? requestedClips : estimatedChunks;
    runStarted.count = plannedCount;
    runStarted.segmentCount = plannedCount;
    runStarted.clipTarget = requestedClips > 0 ? requestedClips : -1;
    runStarted.targetClipCount = plannedCount;
    emit pipelineEvent(runStarted);

    // ---- 第零步：准备本地 MP4 ---------------------------------------------
    // 录制阶段只保留 HLS/TS 便于断点恢复；成片前一次性合成完整 MP4，
    // 之后的音频提取、ASR 与裁剪都按本地 MP4 处理。已合成时直接复用。
    if (source.localPath.endsWith(QLatin1String(".m3u8"), Qt::CaseInsensitive)) {
        emit progress(0, QStringLiteral("正在准备完整 MP4…"), 0);
    }
    QString draftInputPath = resolveDraftInputPath(source, &error);
    if (draftInputPath.isEmpty()) {
        fail(QStringLiteral("准备完整 MP4 失败：%1").arg(error));
        return;
    }
    if (isCancelRequested()) {
        fail(QStringLiteral("已取消"));
        return;
    }

    // 录制期间网络断流重连会让源流时间戳跳变，ffmpeg 转封装会修正跳变，
    // 使完整 MP4 的时间轴短于按播放列表 EXTINF 累加的时长。后续 ASR 与裁剪
    // 都以实际 MP4 为时间基准，这里同步修正内存时长并回写数据库，避免列表
    // 显示、进度估算与裁剪时间轴不一致。
    qint64 actualDurationMs = 0;
    if (FfmpegUtils::mediaDurationMs(draftInputPath, &actualDurationMs)
        && actualDurationMs > 0
        && qAbs(actualDurationMs - m_sourceDurationMs) > 2000) {
        qWarning() << "Source duration differs from prepared MP4 timeline:"
                   << m_sourceDurationMs << "->" << actualDurationMs
                   << "for source" << source.id;
        m_sourceDurationMs = actualDurationMs;
        QString updateError;
        if (!repository.updateSourceDuration(source.id, actualDurationMs, &updateError)) {
            qWarning() << "Unable to persist corrected source duration:" << updateError;
            Telemetry::reportRuntimeError(
                QStringLiteral("persistence"), QStringLiteral("保存修正后的素材时长失败"),
                QStringLiteral("sourceId=%1; durationMs=%2; error=%3")
                    .arg(source.id)
                    .arg(actualDurationMs)
                    .arg(updateError),
                QString::number(source.id), QStringLiteral("update_source_duration"));
        }
    }

    // ---- 第一步：ASR 转写（命中缓存时不重复计费） --------------------------
    // 音频从本地 MP4 提取；缓存指纹仍使用录制源，重新合成 MP4 不会触发重新识别。
    // 响度归一化改在裁剪单条成片时应用，不再对整段长录像提前重编码音轨。
    AsrTranscript transcript;
    if (!ensureTranscript(&repository, draftInputPath,
                          source.localPath, &transcript, &error)) {
        fail(error);
        return;
    }
    if (isCancelRequested()) {
        fail(QStringLiteral("已取消"));
        return;
    }

    // 指定数量时，素材按目标条数均分为等长时间窗：每条成片独占一个窗口，
    // 窗口时长 = 素材总时长 / 条数（60 分钟选 2 条 → 每条 30 分钟素材）。
    // 自动模式默认每 30 分钟素材生成 1 条成片，与弹窗展示保持一致。
    const qint64 asrDurationMs = transcript.durationMs();
    const int autoClips = defaultClipCountForDuration(
        m_sourceDurationMs > 0 ? m_sourceDurationMs : asrDurationMs);
    const int utteranceCount = int(transcript.utterances.size());
    if (utteranceCount <= 0) {
        fail(QStringLiteral("转写结果中没有可用于选片的语句。"));
        return;
    }
    int targetTotal = requestedClips > 0 ? requestedClips : autoClips;
    // 防御：源时长缺失或元数据异常时，确保单个窗口不超过 60 分钟素材上限。
    const int llmWindowCount = minClipCountForDuration(asrDurationMs);
    if (targetTotal < llmWindowCount) {
        qWarning() << "Clip count raised to keep each LLM window <= 60 min:"
                   << targetTotal << "->" << llmWindowCount;
        targetTotal = llmWindowCount;
    }
    // 极短素材或识别句数不足时，窗口数不能超过可用句数。
    targetTotal = qBound(1, targetTotal, utteranceCount);

    const QVector<TranscriptChunk> chunks = buildChunks(transcript, targetTotal);
    if (chunks.isEmpty()) {
        fail(QStringLiteral("转写结果中没有可用于选片的语句。"));
        return;
    }

    const int chunkCount = chunks.size();
    if (targetTotal != chunkCount) {
        qWarning() << "Clip window count adjusted from" << targetTotal << "to"
                   << chunkCount;
        targetTotal = chunkCount;
    }
    // 每个时间窗只生成一条成片，不再需要把多条成片分配到同一段。
    QVector<int> allocation(chunkCount, 1);

    // 先把分段方案交给过程页，候选卡片在 AI 开始前就能展示“等待评估”。
    PipelineUi::Event selectPlan;
    selectPlan.type = PipelineUi::EventType::SelectPlanned;
    selectPlan.count = targetTotal;
    selectPlan.segmentCount = chunkCount;
    selectPlan.clipTarget = requestedClips > 0 ? requestedClips : -1;
    selectPlan.targetClipCount = targetTotal;
    selectPlan.sentenceCount = transcript.utterances.size();
    selectPlan.charCount = transcriptCharCount(transcript);
    selectPlan.candidates.reserve(targetTotal);
    {
        int ordinal = 0;
        for (int i = 0; i < chunkCount; ++i) {
            const TranscriptChunk &chunk = chunks.at(i);
            for (int slot = 0; slot < allocation.at(i); ++slot) {
                PipelineUi::Candidate candidate;
                candidate.index = ++ordinal;
                candidate.segmentIndex = i + 1;
                candidate.startMs = chunk.startMs;
                candidate.endMs = chunk.endMs;
                candidate.durationMs = qMax<qint64>(0, chunk.endMs - chunk.startMs);
                candidate.range = PipelineUi::formatRange(chunk.startMs, chunk.endMs);
                candidate.sourceSentenceCount = chunk.segments.size();
                // 尚未真正选出内容，已选句数保持 0，只把候选池句数放在
                // sourceSentenceCount。
                candidate.captionCount = 0;
                selectPlan.candidates.append(candidate);
            }
        }
    }
    emit pipelineEvent(selectPlan);

    // ---- 第二步：最多 3 段并发调用 LLM；每段不超过 60 分钟，长转写按总时长均衡切分 ----
    QVector<SelectedProject> projects;
    projects.reserve(targetTotal);
    qint64 totalCompletionTokens = 0;
    int candidateOrdinal = 0;

    struct SelectTaskSpec
    {
        int chunkIndex = 0;
        int slot = 0;
        int candidateOrdinal = 0;
    };
    QVector<SelectTaskSpec> selectTasks;
    selectTasks.reserve(targetTotal);
    for (int i = 0; i < chunkCount; ++i) {
        if (allocation.at(i) <= 0) {
            continue;
        }
        for (int slot = 0; slot < allocation.at(i); ++slot) {
            ++candidateOrdinal;
            selectTasks.append({i, slot, candidateOrdinal});
        }
    }
    if (selectTasks.isEmpty()) {
        fail(QStringLiteral("AI 没有选出可用的切片，请更换提示词后重试。"));
        return;
    }

    struct SelectTaskState
    {
        SelectTaskSpec spec;
        bool started = false;
        bool completed = false;
        bool ok = false;
        QString error;
        LlmSelectionResult result;
        QThread *thread = nullptr;
    };
    QVector<SelectTaskState> selectStates;
    selectStates.resize(selectTasks.size());
    for (int t = 0; t < selectTasks.size(); ++t) {
        selectStates[t].spec = selectTasks.at(t);
    }

    QVector<QSet<int>> chunkUsedIndices(chunkCount);
    QVector<QThread *> selectThreads;
    std::atomic<bool> selectAbort{false};
    std::atomic<int> selectFocus{-1};
    int nextTaskToStart = 0;
    int nextTaskToApply = 0;
    int activeSelectTasks = 0;
    int appliedSelectCount = 0;
    bool selectFailed = false;
    QString selectError;
    int failedTaskIndex = -1;
    int lastSelectPercent = 0;

    const auto updateSelectFocus = [&]() {
        if (selectFailed) {
            selectFocus.store(-1);
            return;
        }
        int focusOrdinal = -1;
        for (const SelectTaskState &state : selectStates) {
            if (state.started && !state.completed) {
                focusOrdinal = state.spec.candidateOrdinal;
                break;
            }
        }
        selectFocus.store(focusOrdinal);
    };

    // 过程页的实时思考与状态只展示当前聚焦任务，避免多路并发流互相打断。
    const auto postSelectEvent = [this, &selectFocus](
                                     int candidateOrdinalValue,
                                     int targetTotalValue, int chunkIndex,
                                     bool isThought, const QString &text) {
        QMetaObject::invokeMethod(
            this,
            [this, &selectFocus, candidateOrdinalValue, targetTotalValue,
             chunkIndex, isThought, text]() {
                if (selectFocus.load() != candidateOrdinalValue) {
                    return;
                }
                PipelineUi::Event event;
                event.type = isThought
                    ? PipelineUi::EventType::SelectThought
                    : PipelineUi::EventType::SelectStatus;
                event.index = candidateOrdinalValue;
                event.count = targetTotalValue;
                event.segmentIndex = chunkIndex + 1;
                event.text = text;
                emit pipelineEvent(event);
            },
            Qt::QueuedConnection);
    };

    std::function<void(int)> startSelectTask;
    std::function<void(int, bool, QString, LlmSelectionResult)> handleSelectOutcome;
    const auto postSelectOutcome =
        [this, &handleSelectOutcome](int taskIndex, bool ok, QString error,
                                     LlmSelectionResult result) {
        QMetaObject::invokeMethod(
            this,
            [&handleSelectOutcome, taskIndex, ok, error = std::move(error),
             result = std::move(result)]() mutable {
                handleSelectOutcome(taskIndex, ok, std::move(error),
                                    std::move(result));
            },
            Qt::QueuedConnection);
    };

    const auto applySelectResults = [&]() {
        while (nextTaskToApply < selectStates.size()) {
            const SelectTaskState &state = selectStates.at(nextTaskToApply);
            if (!state.completed) {
                break;
            }
            ++nextTaskToApply;
            if (selectFailed) {
                continue;
            }
            if (!state.ok) {
                continue;
            }
            ++appliedSelectCount;
            const SelectTaskSpec spec = state.spec;
            const int chunkIndex = spec.chunkIndex;
            const TranscriptChunk &chunk = chunks.at(chunkIndex);
            const LlmSelectionResult &result = state.result;
            totalCompletionTokens += result.completionTokens;

            if (result.indices.isEmpty()) {
                qInfo() << "LLM returned no indices for chunk" << chunkIndex;
                PipelineUi::Event skipped;
                skipped.type = PipelineUi::EventType::SelectBatchSkipped;
                skipped.index = spec.candidateOrdinal;
                skipped.count = targetTotal;
                skipped.segmentIndex = chunkIndex + 1;
                skipped.segmentCount = chunkCount;
                skipped.startMs = chunk.startMs;
                skipped.endMs = chunk.endMs;
                skipped.sentenceCount = chunk.segments.size();
                skipped.tokenCount = result.completionTokens;
                skipped.text = QStringLiteral("该段没有符合提示词的片段");
                emit pipelineEvent(skipped);
                continue;
            }

            // 按模型返回顺序把索引映射成时间区间；越界索引直接忽略。
            // 模型偶尔会重复返回同一个索引，重复句段会生成时间完全相同的字幕，
            // 剪映小助手按轨道写入时判定片段重叠并整批拒绝（2019 字幕添加失败），
            // 因此这里先按索引去重。
            QVector<ClipRange> ranges;
            QVector<AsrUtterance> captions;
            QSet<int> pickedIndices;
            QSet<int> &usedIndices = chunkUsedIndices[chunkIndex];
            for (int index : result.indices) {
                if (index < 0 || index >= chunk.segments.size()
                    || pickedIndices.contains(index)
                    || usedIndices.contains(index)) {
                    continue;
                }
                const AsrUtterance &seg = chunk.segments.at(index);
                if (seg.endMs <= seg.startMs) {
                    continue;
                }
                pickedIndices.insert(index);
                usedIndices.insert(index);
                ranges.append({seg.startMs, seg.endMs});
                captions.append(seg);
            }
            if (ranges.isEmpty()) {
                PipelineUi::Event skipped;
                skipped.type = PipelineUi::EventType::SelectBatchSkipped;
                skipped.index = spec.candidateOrdinal;
                skipped.count = targetTotal;
                skipped.segmentIndex = chunkIndex + 1;
                skipped.segmentCount = chunkCount;
                skipped.startMs = chunk.startMs;
                skipped.endMs = chunk.endMs;
                skipped.sentenceCount = chunk.segments.size();
                skipped.tokenCount = result.completionTokens;
                skipped.text = QStringLiteral("该段没有有效的裁剪区间");
                emit pipelineEvent(skipped);
                continue;
            }
            // 每个选中句段独立成一个裁剪片段，不做相邻片段合并；
            // 再按相邻句边界扩展裁剪区间，避免切片把首尾的字吞掉一半。
            // ranges 与 captions 保持一一对应，供后续逐片段对齐字幕。
            for (ClipRange &range : ranges) {
                range = padSelectedRange(range, transcript.utterances);
            }

            SelectedProject project;
            project.ranges = ranges;
            project.captions = captions;
            project.title = sanitizeTitle(result.title);
            project.description = sanitizeDescription(result.description);
            project.topics = sanitizeTopics(result.topics);
            projects.append(project);

            PipelineUi::Event batchFinished;
            batchFinished.type = PipelineUi::EventType::SelectBatchFinished;
            batchFinished.index = spec.candidateOrdinal;
            batchFinished.count = targetTotal;
            batchFinished.segmentIndex = chunkIndex + 1;
            batchFinished.segmentCount = chunkCount;
            batchFinished.startMs = chunk.startMs;
            batchFinished.endMs = chunk.endMs;
            batchFinished.tokenCount = result.completionTokens;
            batchFinished.candidates.append(
                candidateFromProject(project, spec.candidateOrdinal,
                                     chunkIndex + 1));
            emit pipelineEvent(batchFinished);

            const QString displayTitle =
                project.title.isEmpty() ? QStringLiteral("直播切片") : project.title;
            const int percent =
                100 * appliedSelectCount / qMax(1, targetTotal);
            lastSelectPercent = qMax(lastSelectPercent, percent);
            emit progress(1,
                          QStringLiteral("第 %1/%2 条成片已选出：%3（%4 段，共 %5）")
                              .arg(spec.candidateOrdinal)
                              .arg(targetTotal)
                              .arg(displayTitle)
                              .arg(project.ranges.size())
                              .arg(formatSeconds(totalDuration(project.ranges))),
                          lastSelectPercent);
        }
    };

    startSelectTask = [&](int taskIndex) {
        SelectTaskState &state = selectStates[taskIndex];
        if (state.started || selectAbort.load()) {
            return;
        }
        state.started = true;
        ++activeSelectTasks;
        const SelectTaskSpec spec = state.spec;
        const TranscriptChunk &chunk = chunks.at(spec.chunkIndex);
        updateSelectFocus();

        PipelineUi::Event batchStarted;
        batchStarted.type = PipelineUi::EventType::SelectBatchStarted;
        batchStarted.index = spec.candidateOrdinal;
        batchStarted.count = targetTotal;
        batchStarted.segmentIndex = spec.chunkIndex + 1;
        batchStarted.segmentCount = chunkCount;
        batchStarted.clipTarget = requestedClips > 0 ? requestedClips : -1;
        batchStarted.targetClipCount = targetTotal;
        batchStarted.startMs = chunk.startMs;
        batchStarted.endMs = chunk.endMs;
        batchStarted.sentenceCount = chunk.segments.size();
        emit pipelineEvent(batchStarted);
        emit progress(
            1,
            QStringLiteral("正在分析第 %1/%2 条成片（第 %3/%4 段 · %5 – %6）…")
                .arg(spec.candidateOrdinal)
                .arg(targetTotal)
                .arg(spec.chunkIndex + 1)
                .arg(chunkCount)
                .arg(formatSeconds(chunk.startMs), formatSeconds(chunk.endMs)),
            lastSelectPercent);

        const int candidateOrdinalValue = spec.candidateOrdinal;
        const int chunkIndex = spec.chunkIndex;
        const int targetTotalValue = targetTotal;
        const QString gatewayBaseUrl = m_request.gatewayBaseUrl;
        const QString apiKey = m_request.apiKey;
        const QString llmModel = m_request.llmModel;
        const QString promptText = m_request.promptText;
        const TranscriptChunk *chunkPtr = &chunk;

        QThread *thread = QThread::create(
            [taskIndex, candidateOrdinalValue, chunkIndex,
             targetTotalValue, chunkPtr, gatewayBaseUrl, apiKey, llmModel,
             promptText, &selectAbort, &selectFocus, &postSelectEvent,
             &postSelectOutcome]() {
                HttpClient workerHttp;
                LlmClient workerLlm(&workerHttp);
                LlmSelectionRequest request;
                request.baseUrl = gatewayBaseUrl;
                request.apiKey = apiKey;
                request.model = llmModel;
                request.systemPrompt = promptText;
                request.segments = chunkPtr->segments;

                const auto onThought = [&](const QString &text) {
                    if (text.isEmpty() || selectAbort.load()) {
                        return;
                    }
                    if (selectFocus.load() != candidateOrdinalValue) {
                        return;
                    }
                    postSelectEvent(candidateOrdinalValue, targetTotalValue,
                                    chunkIndex, true, text);
                };
                const auto onStatus = [&](const QString &text) {
                    if (text.isEmpty() || selectAbort.load()) {
                        return;
                    }
                    if (selectFocus.load() != candidateOrdinalValue) {
                        return;
                    }
                    postSelectEvent(candidateOrdinalValue, targetTotalValue,
                                    chunkIndex, false, text);
                };

                LlmSelectionResult result;
                QString llmError;
                bool selected = workerLlm.selectProject(
                    request, &result, &llmError, onThought, onStatus,
                    [&selectAbort] { return selectAbort.load(); });
                if (!selected && !selectAbort.load()) {
                    // 只有模型输出无法解析时才用严格模式再试一次；网络/限流失败
                    // 已在 LlmClient 内部退避重试，不应再叠加一整轮等待。
                    const bool parseFailure =
                        llmError.contains(QStringLiteral("无法解析"))
                        || llmError.contains(QStringLiteral("返回内容为空"))
                        || llmError.contains(QStringLiteral("未返回最终选片结果"));
                    if (parseFailure) {
                        qWarning() << "LLM selection retry with strict JSON prompt: candidate"
                                   << candidateOrdinalValue << "/" << targetTotalValue
                                   << "chunk" << (chunkIndex + 1)
                                   << "model"
                                   << (llmModel.trimmed().isEmpty()
                                           ? QStringLiteral("auto")
                                           : llmModel.trimmed())
                                   << "firstError:" << llmError;
                        request.strictJson = true;
                        onStatus(QStringLiteral(
                            "首次输出无法解析，正在用严格模式重试…"));
                        selected = workerLlm.selectProject(
                            request, &result, &llmError, onThought, onStatus,
                            [&selectAbort] { return selectAbort.load(); });
                    }
                }
                if (selected) {
                    qInfo() << "LLM selection succeeded: candidate"
                            << candidateOrdinalValue << "/" << targetTotalValue
                            << "chunk" << (chunkIndex + 1)
                            << "selectedSegments" << result.indices.size();
                } else if (!selectAbort.load()) {
                    qWarning() << "LLM selection failed: candidate"
                               << candidateOrdinalValue << "/" << targetTotalValue
                               << "chunk" << (chunkIndex + 1)
                               << "model"
                               << (llmModel.trimmed().isEmpty()
                                       ? QStringLiteral("auto")
                                       : llmModel.trimmed())
                               << "error:" << llmError;
                }
                postSelectOutcome(taskIndex, selected, llmError,
                                  std::move(result));
            });
        state.thread = thread;
        selectThreads.append(thread);
        thread->start();
    };

    std::function<void()> startQueuedSelectTasks;
    handleSelectOutcome = [&](int taskIndex, bool ok, QString error,
                              LlmSelectionResult result) {
        SelectTaskState &state = selectStates[taskIndex];
        if (state.completed) {
            return;
        }
        state.completed = true;
        state.ok = ok;
        state.error = error;
        state.result = std::move(result);
        --activeSelectTasks;
        m_request.budget->release(ClipConcurrencyBudget::LlmSelection);
        if (!ok && !selectFailed) {
            selectFailed = true;
            selectError = error;
            failedTaskIndex = taskIndex;
            selectAbort.store(true);
            selectFocus.store(-1);
        }
        updateSelectFocus();
        if (!selectFailed) {
            startQueuedSelectTasks();
        }
        applySelectResults();
    };

    startQueuedSelectTasks = [&]() {
        while (nextTaskToStart < selectStates.size()
               && activeSelectTasks < kMaxConcurrentLlmSelections
               && !selectAbort.load() && !selectFailed) {
            if (!m_request.budget->tryAcquire(ClipConcurrencyBudget::LlmSelection)) {
                break;
            }
            startSelectTask(nextTaskToStart);
            ++nextTaskToStart;
        }
    };
    startQueuedSelectTasks();

    const auto allSelectDone = [&]() {
        if (activeSelectTasks > 0) {
            return false;
        }
        return selectFailed || nextTaskToStart >= selectStates.size();
    };
    if (!allSelectDone()) {
        QEventLoop loop;
        QTimer poll;
        poll.setInterval(50);
        QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
            if (isCancelRequested() && !selectAbort.load()) {
                selectAbort.store(true);
                selectFocus.store(-1);
                if (!selectFailed) {
                    selectFailed = true;
                    selectError = QStringLiteral("已取消");
                    failedTaskIndex = 0;
                    for (int i = 0; i < selectStates.size(); ++i) {
                        if (!selectStates.at(i).completed) {
                            failedTaskIndex = i;
                            break;
                        }
                    }
                }
            }
            startQueuedSelectTasks();
            if (allSelectDone()) {
                loop.quit();
            }
        });
        poll.start();
        loop.exec();
    }
    for (QThread *thread : selectThreads) {
        if (!thread) {
            continue;
        }
        thread->wait();
        delete thread;
    }
    selectThreads.clear();

    if (isCancelRequested()) {
        fail(QStringLiteral("已取消"));
        return;
    }

    if (selectFailed) {
        const int safeIndex =
            qBound(0, failedTaskIndex, int(selectStates.size()) - 1);
        const SelectTaskSpec spec = selectStates.at(safeIndex).spec;
        fail(QStringLiteral("第 %1/%2 条成片选片失败（第 %3 段）：%4")
                 .arg(spec.candidateOrdinal)
                 .arg(targetTotal)
                 .arg(spec.chunkIndex + 1)
                 .arg(selectError));
        return;
    }

    if (projects.isEmpty()) {
        fail(QStringLiteral("AI 没有选出可用的切片，请更换提示词后重试。"));
        return;
    }

    PipelineUi::Event selectFinished;
    selectFinished.type = PipelineUi::EventType::SelectFinished;
    selectFinished.count = projects.size();
    selectFinished.segmentCount = chunkCount;
    selectFinished.targetClipCount = targetTotal;
    selectFinished.clipTarget = requestedClips > 0 ? requestedClips : -1;
    selectFinished.tokenCount = totalCompletionTokens;
    selectFinished.sentenceCount = chunkCount;
    selectFinished.text = QStringLiteral("已锁定 %1 条切片").arg(projects.size());
    emit pipelineEvent(selectFinished);

    if (isCancelRequested()) {
        fail(QStringLiteral("已取消"));
        return;
    }

    // ---- 第三步：最多 3 条并发裁剪、上传并生成剪映草稿 -----------------------
    const int draftCount = projects.size();
    PipelineUi::Event draftPlan;
    draftPlan.type = PipelineUi::EventType::DraftPlan;
    draftPlan.count = draftCount;
    draftPlan.candidates.reserve(draftCount);
    for (int i = 0; i < draftCount; ++i) {
        draftPlan.candidates.append(candidateFromProject(projects.at(i), i + 1));
    }
    emit pipelineEvent(draftPlan);

    struct DraftTaskState
    {
        int index = 0; // projects 下标（0-based）
        double speed = 1.0;
        bool started = false;
        bool completed = false;
        bool ok = false;
        QString error;
        ClipDraft record;
        QThread *thread = nullptr;
    };
    QVector<DraftTaskState> draftStates;
    draftStates.resize(draftCount);
    for (int i = 0; i < draftCount; ++i) {
        draftStates[i].index = i;
        // 成片倍速：自动模式下每条成片在 1.0×–1.5× 内独立随机。
        // 跳过 1.00×，避免抽到原速让「自动倍速」看起来没有生效。
        const double speed = m_request.speedAuto
            ? 1.05 + 0.01 * QRandomGenerator::global()->bounded(46)
            : qBound(0.5, m_request.fixedSpeed, 2.0);
        draftStates[i].speed = speed;
        qInfo() << "Draft" << i + 1 << "playback speed:" << speed
                << "auto:" << m_request.speedAuto;
    }

    QVector<QThread *> draftThreads;
    int nextDraftToStart = 0;
    int activeDraftTasks = 0;
    int completedDraftCount = 0;
    std::atomic<bool> draftAbort{false};
    bool draftFailed = false;
    QString draftError;
    int failedDraftIndex = -1;
    int lastDraftPercent = 0;

    const auto emitDraftProgress = [&](int percent, const QString &message) {
        lastDraftPercent = qBound(0, qMax(lastDraftPercent, percent), 100);
        emit progress(2, message, lastDraftPercent);
    };

    const auto emitDraftStep = [this](int draftIndex, int step,
                                      PipelineUi::StepStatus status, int percent,
                                      const QString &detail, qint64 durationMs) {
        PipelineUi::Event event;
        event.type = PipelineUi::EventType::DraftStep;
        event.index = draftIndex + 1;
        event.step = step;
        event.status = static_cast<int>(status);
        event.percent = qBound(0, percent, 100);
        event.detail = detail;
        event.durationMs = durationMs;
        emit pipelineEvent(event);
    };

    std::function<void(int)> startDraftTask;
    std::function<void(int, bool, QString, ClipDraft)> handleDraftOutcome;
    const auto postDraftOutcome =
        [this, &handleDraftOutcome](int taskIndex, bool ok, QString error,
                                    ClipDraft record) {
        QMetaObject::invokeMethod(
            this,
            [&handleDraftOutcome, taskIndex, ok, error = std::move(error),
             record = std::move(record)]() mutable {
                handleDraftOutcome(taskIndex, ok, std::move(error),
                                   std::move(record));
            },
            Qt::QueuedConnection);
    };

    startDraftTask = [&](int taskIndex) {
        DraftTaskState &state = draftStates[taskIndex];
        if (state.started || draftFailed) {
            return;
        }
        state.started = true;
        ++activeDraftTasks;
        const int index = state.index;
        const double speed = state.speed;
        const SelectedProject &project = projects.at(index);
        const QString displayTitle =
            project.title.isEmpty() ? QStringLiteral("直播切片") : project.title;

        PipelineUi::Event draftStarted;
        draftStarted.type = PipelineUi::EventType::DraftStarted;
        draftStarted.index = index + 1;
        draftStarted.count = draftCount;
        draftStarted.candidates.append(candidateFromProject(project, index + 1));
        emit pipelineEvent(draftStarted);
        emitDraftProgress(100 * completedDraftCount / qMax(1, draftCount),
                          QStringLiteral("正在生成第 %1/%2 条草稿：%3")
                              .arg(index + 1)
                              .arg(draftCount)
                              .arg(displayTitle));

        const SelectedProject *projectPtr = &project;
        const QString inputPathCopy = draftInputPath;
        QThread *thread = QThread::create(
            [this, taskIndex, index, speed, projectPtr, inputPathCopy,
             &draftAbort, &postDraftOutcome]() {
                // 每条草稿使用独立网络客户端，避免跨线程共享 QNetworkAccessManager。
                HttpClient workerHttp;
                CapCutMateClient workerCapcut(&workerHttp);
                LlmClient workerLlm(&workerHttp);
                ClipDraft record;
                QString error;
                const bool ok = createDraftForProject(
                    &workerCapcut, &workerLlm, &workerHttp, inputPathCopy,
                    *projectPtr, index, speed, &record, &error, &draftAbort);
                postDraftOutcome(taskIndex, ok, error, record);
            });
        state.thread = thread;
        draftThreads.append(thread);
        thread->start();
    };

    std::function<void()> startQueuedDraftTasks;
    handleDraftOutcome = [&](int taskIndex, bool ok, QString error,
                             ClipDraft record) {
        DraftTaskState &state = draftStates[taskIndex];
        if (state.completed) {
            return;
        }
        state.completed = true;
        --activeDraftTasks;
        m_request.budget->release(ClipConcurrencyBudget::DraftBuild);
        const int index = state.index;
        const SelectedProject &project = projects.at(index);
        const QString displayTitle =
            project.title.isEmpty() ? QStringLiteral("直播切片") : project.title;

        if (ok) {
            // 第 5 步「保存草稿记录」在服务线程执行，数据库连接不跨线程。
            emitDraftStep(index, 5, PipelineUi::StepStatus::Running, 0,
                          QStringLiteral("保存草稿记录"), 0);
            QElapsedTimer saveClock;
            saveClock.start();
            record.createdAtMs = QDateTime::currentMSecsSinceEpoch();
            QString saveError;
            const qint64 rowId = repository.addClipDraft(record, &saveError);
            if (rowId < 0) {
                const QString detail = saveError.isEmpty()
                    ? QStringLiteral("保存草稿记录失败")
                    : saveError;
                emitDraftStep(index, 5, PipelineUi::StepStatus::Failed, 0, detail,
                              saveClock.elapsed());
                state.ok = false;
                state.error = detail;
                draftAbort.store(true);
                if (!draftFailed) {
                    draftFailed = true;
                    draftError = detail;
                    failedDraftIndex = index;
                }
            } else {
                emitDraftStep(index, 5, PipelineUi::StepStatus::Done, 100,
                              QStringLiteral("草稿已保存 · 可在成片结果中打开"),
                              saveClock.elapsed());
                state.ok = true;
                state.record = record;
                emit draftCreated(rowId);
                ++completedDraftCount;
                PipelineUi::Event draftFinished;
                draftFinished.type = PipelineUi::EventType::DraftFinished;
                draftFinished.index = index + 1;
                draftFinished.count = draftCount;
                emit pipelineEvent(draftFinished);
                emitDraftProgress(
                    100 * completedDraftCount / qMax(1, draftCount),
                    QStringLiteral("第 %1/%2 条草稿已生成：%3")
                        .arg(index + 1)
                        .arg(draftCount)
                        .arg(displayTitle));
            }
        } else {
            state.ok = false;
            state.error = error.isEmpty() ? QStringLiteral("草稿生成失败") : error;
            draftAbort.store(true);
            if (!draftFailed) {
                draftFailed = true;
                draftError = state.error;
                failedDraftIndex = index;
            }
            qWarning() << "Draft creation failed:" << index + 1 << state.error;
        }

        // 任一条失败后不再启动排队中的草稿；已在途的草稿完成后仍正常保存。
        if (!draftFailed) {
            startQueuedDraftTasks();
        }
    };

    startQueuedDraftTasks = [&]() {
        while (nextDraftToStart < draftStates.size()
               && activeDraftTasks < kMaxConcurrentDraftBuilds
               && !draftAbort.load() && !draftFailed) {
            if (!m_request.budget->tryAcquire(ClipConcurrencyBudget::DraftBuild)) {
                break;
            }
            startDraftTask(nextDraftToStart);
            ++nextDraftToStart;
        }
    };
    startQueuedDraftTasks();

    const auto allDraftsDone = [&]() {
        if (activeDraftTasks > 0) {
            return false;
        }
        return draftFailed || nextDraftToStart >= draftStates.size();
    };
    if (!allDraftsDone()) {
        QEventLoop loop;
        QTimer poll;
        poll.setInterval(50);
        QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
            if (isCancelRequested() && !draftAbort.load()) {
                draftAbort.store(true);
                if (!draftFailed) {
                    draftFailed = true;
                    draftError = QStringLiteral("已取消");
                    failedDraftIndex = 0;
                    for (int i = 0; i < draftStates.size(); ++i) {
                        if (!draftStates.at(i).completed) {
                            failedDraftIndex = i;
                            break;
                        }
                    }
                }
            }
            startQueuedDraftTasks();
            if (allDraftsDone()) {
                loop.quit();
            }
        });
        poll.start();
        loop.exec();
    }
    for (QThread *thread : draftThreads) {
        if (!thread) {
            continue;
        }
        thread->wait();
        delete thread;
    }
    draftThreads.clear();

    if (isCancelRequested()) {
        fail(QStringLiteral("已取消"));
        return;
    }

    if (draftFailed) {
        const int safeIndex = qBound(0, failedDraftIndex, int(projects.size()) - 1);
        fail(QStringLiteral("第 %1 条草稿生成失败：%2")
                 .arg(safeIndex + 1)
                 .arg(draftError));
        return;
    }

    qInfo() << "Live clip job finished, drafts:" << projects.size();
    emit finished(true,
                  QStringLiteral("已生成 %1 条剪映草稿，可在「AI 成片结果」中查看。")
                      .arg(projects.size()));
}

bool LiveClipService::ensureTranscript(MediaRepository *repository,
                                       const QString &mediaPath,
                                       const QString &fingerprintPath,
                                       AsrTranscript *transcript, QString *error)
{
    if (isCancelRequested()) {
        if (error) {
            *error = QStringLiteral("已取消");
        }
        return false;
    }
    // 指纹仍绑定录制源（HLS 播放列表），同一录像重新合成 MP4 时不会重复识别。
    const QString fingerprint = sourceFingerprint(fingerprintPath);
    const QString jobId = makeAsrJobId();

    bool cached = false;
    if (!repository->loadCachedAsr(m_request.sourceId, fingerprint, transcript, &cached,
                                   error)) {
        return false;
    }
    const qint64 audioDurationMs = qMax(m_sourceDurationMs, transcript->durationMs());

    const auto emitPrepared = [this, &jobId](int step, qint64 durationMs, bool cachedFlag,
                                             const QString &note) {
        PipelineUi::Event event;
        event.type = PipelineUi::EventType::AsrPrepared;
        event.step = step;
        event.durationMs = durationMs;
        event.jobId = jobId;
        event.flag = cachedFlag;
        event.text = note;
        emit pipelineEvent(event);
    };

    if (cached) {
        emitPrepared(2, audioDurationMs, true,
                     QStringLiteral("已命中本地 ASR 缓存，跳过重复识别"));

        PipelineUi::Event done;
        done.type = PipelineUi::EventType::AsrFinished;
        done.jobId = jobId;
        done.count = transcript->utterances.size();
        done.charCount = transcriptCharCount(*transcript);
        done.durationMs = audioDurationMs;
        done.confidence = transcript->averageConfidence();
        done.speakerCount = transcript->speakerCount();
        done.flag = true;
        done.text = QStringLiteral("转写结果来自本地缓存");
        emit pipelineEvent(done);

        emit progress(0, QStringLiteral("已命中本地 ASR 缓存，跳过重复识别"), 100);
        return true;
    }

    // 全局时间轴以本次实际裁剪的本地 MP4 为准，与后续 cutClip 使用同一时间基准。
    qint64 timelineDurationMs = 0;
    if (!FfmpegUtils::mediaDurationMs(mediaPath, &timelineDurationMs)
        || timelineDurationMs <= 0) {
        timelineDurationMs = m_sourceDurationMs;
    }
    if (timelineDurationMs <= 0) {
        if (error) {
            *error = QStringLiteral("无法读取源视频时长，无法对齐字幕时间轴。");
        }
        return false;
    }
    const qint64 totalSamples =
        timelineDurationMs * kAsrChunkSampleRate / 1000;

    // 本地样本级分片：每片 1 小时目标、静音优先切点、两侧上下文重叠，
    // 最多 5 段并发上传与识别，缩短长录像的准备与等待时间，并消除厂商单次 ≤5 小时 / <512MB 限制，
    // 也避免整片同步请求超时。
    emitPrepared(0, m_sourceDurationMs, false,
                 QStringLiteral("正在提取对齐音频并规划分片…"));
    emit progress(0, QStringLiteral("正在提取对齐音频并规划分片…"), 5);
    emitPrepared(1, m_sourceDurationMs, false, QStringLiteral("正在准备分段识别…"));
    emit progress(0, QStringLiteral("正在准备分段识别…"), 10);

    PipelineUi::Event submitted;
    submitted.type = PipelineUi::EventType::AsrSubmitted;
    submitted.jobId = jobId;
    submitted.durationMs = m_sourceDurationMs;
    submitted.text = QStringLiteral("分段识别任务已提交");
    emit pipelineEvent(submitted);
    emit progress(0, QStringLiteral("正在分段识别…"), 15);

    AsrAudioChunkOptions options;
    options.targetDurationMs = kAsrChunkTargetDurationMs;
    options.silenceSearchMs = 10LL * 1000;
    options.contextMs = 15LL * 1000;
    options.minSplitDurationMs = 60LL * 1000;
    const qint64 targetSamples =
        options.targetDurationMs * kAsrChunkSampleRate / 1000;
    const int estimatedTotalChunks = int(qMax<qint64>(
        1, (totalSamples + targetSamples - 1) / qMax<qint64>(1, targetSamples)));

    QVector<AsrUtterance> mergedUtterances;
    // 并发分片按完成顺序返回，先按分片序号保存，结束后按时间顺序统一合并。
    QHash<int, QVector<AsrUtterance>> ownedChunksByOrdinal;
    int completedChunks = 0;
    int emittedChunks = 0;
    int chunkFileSerial = 0;
    qint64 completedSamples = 0;
    int lastProgressPercent = 15;
    QElapsedTimer progressEmitClock;
    progressEmitClock.start();

    struct AsrActiveJob
    {
        int ordinal = 0;
        qint64 ownedStartSample = 0;
        qint64 ownedEndSample = 0;
        qint64 ownedStartMs = 0;
        qint64 ownedEndMs = 0;
        qint64 estimatedMs = 60000;
        QElapsedTimer clock;
        QString statusText;
        QThread *thread = nullptr;
    };
    QHash<int, AsrActiveJob> activeJobs;
    QList<QThread *> workerThreads;
    std::atomic<bool> abortRequested{false};
    QMutex dbMutex;
    QString firstError;

    const auto emitAsrProgress = [&](int index, int total, int percent,
                                     qint64 startMs, qint64 endMs,
                                     const QString &text) {
        const int computed = qBound(0, percent, 95);
        lastProgressPercent = qBound(0, qMax(lastProgressPercent, computed), 95);
        const int boundedPercent = lastProgressPercent;
        emit progress(0, text, boundedPercent);
        PipelineUi::Event event;
        event.type = PipelineUi::EventType::AsrProgress;
        event.jobId = jobId;
        event.index = index;
        event.count = total;
        event.percent = boundedPercent;
        event.durationMs = m_sourceDurationMs;
        event.startMs = startMs;
        event.endMs = endMs;
        event.text = text;
        emit pipelineEvent(event);
        progressEmitClock.restart();
    };

    const auto aggregatePercent = [&]() -> int {
        const double totalWeight = double(qMax<qint64>(1, totalSamples));
        double doneWeight = double(qMax<qint64>(0, completedSamples));
        for (auto it = activeJobs.constBegin(); it != activeJobs.constEnd(); ++it) {
            const AsrActiveJob &job = it.value();
            const qint64 weight =
                qMax<qint64>(1, job.ownedEndSample - job.ownedStartSample);
            const double ratio = job.clock.isValid()
                ? double(job.clock.elapsed())
                    / double(qMax<qint64>(1, job.estimatedMs))
                : 0.0;
            const double fraction =
                qBound(0.0, 1.0 - std::exp(-2.5 * ratio), 0.90);
            doneWeight += double(weight) * fraction;
        }
        const int computed =
            15 + int(75.0 * qBound(0.0, doneWeight / totalWeight, 1.0));
        return qBound(15, qMax(lastProgressPercent, computed), 95);
    };

    const auto progressText = [&]() -> QString {
        if (activeJobs.isEmpty()) {
            return QString();
        }
        const int displayTotal = qMax(estimatedTotalChunks, emittedChunks);
        QString text;
        if (activeJobs.size() > 1) {
            text = QStringLiteral("并发识别 %1 段 · 已完成 %2/%3 段")
                       .arg(activeJobs.size())
                       .arg(completedChunks)
                       .arg(displayTotal);
        } else {
            const AsrActiveJob &job = *activeJobs.constBegin();
            text = QStringLiteral("正在识别第 %1/%2 段（%3–%4）…")
                       .arg(qMax(1, completedChunks + 1))
                       .arg(displayTotal)
                       .arg(PipelineUi::formatClock(job.ownedStartMs),
                            PipelineUi::formatClock(job.ownedEndMs));
        }
        for (const AsrActiveJob &job : activeJobs) {
            if (!job.statusText.isEmpty()) {
                text += QStringLiteral(" · ") + job.statusText;
                break;
            }
        }
        return text;
    };

    const std::function<void(bool)> emitAggregateProgress = [&](bool force) {
        if (activeJobs.isEmpty()) {
            return;
        }
        if (!force && progressEmitClock.elapsed() < 1200) {
            return;
        }
        const AsrActiveJob &sample = *activeJobs.constBegin();
        const int displayTotal = qMax(estimatedTotalChunks, emittedChunks);
        const int displayIndex =
            qMin(displayTotal, qMax(1, completedChunks + 1));
        emitAsrProgress(displayIndex, displayTotal, aggregatePercent(),
                        sample.ownedStartMs, sample.ownedEndMs, progressText());
    };

    const auto runUntil = [&](const std::function<bool()> &done) {
        if (done()) {
            return;
        }
        QEventLoop loop;
        QTimer poll;
        poll.setInterval(80);
        QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
            if (isCancelRequested() && !abortRequested.load()) {
                abortRequested.store(true);
                if (firstError.isEmpty()) {
                    firstError = QStringLiteral("已取消");
                }
            }
            emitAggregateProgress(false);
            if (done()) {
                loop.quit();
            }
        });
        poll.start();
        loop.exec();
    };

    const auto handleAsrJobResult = [&](AsrChunkJobResult result) {
        auto it = activeJobs.find(result.ordinal);
        if (it == activeJobs.end()) {
            return;
        }
        const AsrActiveJob job = it.value();
        activeJobs.erase(it);
        m_request.budget->release(ClipConcurrencyBudget::AsrChunk);
        if (result.ok) {
            ownedChunksByOrdinal.insert(result.ordinal, result.utterances);
            completedSamples +=
                qMax<qint64>(0, job.ownedEndSample - job.ownedStartSample);
            ++completedChunks;
            const int displayTotal = qMax(estimatedTotalChunks, emittedChunks);
            QString doneText;
            if (result.cached) {
                doneText = QStringLiteral("第 %1 段命中缓存（%2–%3）")
                               .arg(result.ordinal)
                               .arg(PipelineUi::formatClock(job.ownedStartMs),
                                    PipelineUi::formatClock(job.ownedEndMs));
            } else {
                doneText = QStringLiteral("第 %1/%2 段识别完成（%3–%4）")
                               .arg(result.ordinal)
                               .arg(displayTotal)
                               .arg(PipelineUi::formatClock(job.ownedStartMs),
                                    PipelineUi::formatClock(job.ownedEndMs));
            }
            if (!activeJobs.isEmpty()) {
                doneText += QStringLiteral(" · 仍有 %1 段识别中")
                                .arg(activeJobs.size());
            }
            emitAsrProgress(qMin(displayTotal, qMax(1, completedChunks)),
                            displayTotal, aggregatePercent(), job.ownedStartMs,
                            job.ownedEndMs, doneText);
        } else {
            const QString workerError = result.error.isEmpty()
                ? QStringLiteral("ASR 识别失败。")
                : result.error;
            const bool cancelled =
                workerError == QStringLiteral("已取消");
            if (!cancelled
                && (firstError.isEmpty()
                    || firstError == QStringLiteral("ASR 识别已中止。")
                    || firstError == QStringLiteral("已取消"))) {
                firstError = workerError;
            } else if (firstError.isEmpty()) {
                firstError = workerError;
            }
            abortRequested.store(true);
            qWarning() << "ASR 分片任务失败:" << result.ordinal << workerError;
        }
    };

    const auto postResult = [this, &handleAsrJobResult](AsrChunkJobResult result) {
        QMetaObject::invokeMethod(
            this,
            [&handleAsrJobResult, result = std::move(result)]() mutable {
                handleAsrJobResult(std::move(result));
            },
            Qt::QueuedConnection);
    };
    const auto postStatus = [this, &activeJobs, &emitAggregateProgress](
                                int ordinal, const QString &text) {
        QMetaObject::invokeMethod(
            this,
            [&activeJobs, &emitAggregateProgress, ordinal, text]() {
                auto it = activeJobs.find(ordinal);
                if (it == activeJobs.end()) {
                    return;
                }
                it.value().statusText = text;
                emitAggregateProgress(true);
            },
            Qt::QueuedConnection);
    };

    const auto launchAsrJob = [&](const AsrAudioSlice &slice,
                                  const QString &wavPath, int ordinal) {
        AsrChunkJobInput input;
        input.ordinal = ordinal;
        input.wavPath = wavPath;
        input.databasePath = m_request.databasePath;
        input.gatewayBaseUrl = m_request.gatewayBaseUrl;
        input.apiKey = m_request.apiKey;
        input.fingerprint = fingerprint;
        input.sourceId = m_request.sourceId;
        input.slice = slice;
        input.options = options;

        AsrActiveJob job;
        job.ordinal = ordinal;
        job.ownedStartSample = slice.ownedStartSample;
        job.ownedEndSample = slice.ownedEndSample;
        job.ownedStartMs =
            qRound64(double(slice.ownedStartSample) * 1000.0
                     / double(kAsrChunkSampleRate));
        job.ownedEndMs =
            qRound64(double(slice.ownedEndSample) * 1000.0
                     / double(kAsrChunkSampleRate));
        job.estimatedMs =
            PipelineUi::estimateAsrRecognizeMs(job.ownedEndMs - job.ownedStartMs);
        job.clock.start();
        activeJobs.insert(ordinal, job);

        QThread *thread = QThread::create(
            [input, &abortRequested, &dbMutex, &postResult, &postStatus] {
                const int ordinal = input.ordinal;
                const auto onStatus = [&postStatus, ordinal](const QString &text) {
                    if (!text.isEmpty()) {
                        postStatus(ordinal, text);
                    }
                };
                AsrChunkJobResult result = executeAsrChunkJob(
                    input, &abortRequested, &dbMutex, onStatus);
                postResult(std::move(result));
            });
        activeJobs[ordinal].thread = thread;
        workerThreads.append(thread);
        thread->start();
    };

    const auto handleChunk = [&](const AsrAudioSlice &slice, const QByteArray &pcm,
                                 QString *chunkError) -> AsrAudioChunkAction {
        if (isCancelRequested() && !abortRequested.load()) {
            abortRequested.store(true);
            if (firstError.isEmpty()) {
                firstError = QStringLiteral("已取消");
            }
        }
        if (abortRequested.load()) {
            *chunkError = firstError.isEmpty()
                ? QStringLiteral("ASR 识别已中止。")
                : firstError;
            return AsrAudioChunkAction::Abort;
        }
        const int ordinal = ++emittedChunks;
        const qint64 ownedStartMs =
            qRound64(double(slice.ownedStartSample) * 1000.0
                     / double(kAsrChunkSampleRate));
        const qint64 ownedEndMs =
            qRound64(double(slice.ownedEndSample) * 1000.0
                     / double(kAsrChunkSampleRate));

        const QString cacheKey = asrChunkCacheKey(fingerprint, slice);
        AsrTranscript cachedChunk;
        bool cacheFound = false;
        QString cacheError;
        {
            QMutexLocker locker(&dbMutex);
            if (!repository->loadCachedAsrChunk(m_request.sourceId, cacheKey,
                                               &cachedChunk, &cacheFound,
                                               &cacheError)) {
                qWarning() << "读取分片 ASR 缓存失败，忽略缓存:" << cacheError;
                Telemetry::reportDegraded(
                    QStringLiteral("liveclip"), QStringLiteral("读取分片 ASR 缓存失败"),
                    QStringLiteral("sourceId=%1; error=%2")
                        .arg(m_request.sourceId).arg(cacheError),
                    QString::number(m_request.sourceId), QStringLiteral("asr_cache"));
                cacheFound = false;
            }
        }
        if (cacheFound) {
            ownedChunksByOrdinal.insert(ordinal, cachedChunk.utterances);
            completedSamples +=
                qMax<qint64>(0, slice.ownedEndSample - slice.ownedStartSample);
            ++completedChunks;
            const int displayTotal = qMax(estimatedTotalChunks, emittedChunks);
            const QString doneText =
                QStringLiteral("第 %1 段命中缓存（%2–%3）")
                    .arg(ordinal)
                    .arg(PipelineUi::formatClock(ownedStartMs),
                         PipelineUi::formatClock(ownedEndMs));
            emitAsrProgress(qMin(displayTotal, qMax(1, completedChunks)),
                            displayTotal, aggregatePercent(), ownedStartMs,
                            ownedEndMs, doneText);
            return AsrAudioChunkAction::Accept;
        }

        // 同时满足任务内并发上限与跨任务全局 ASR 预算后才启动新分片。
        bool budgetAcquired = false;
        while (!abortRequested.load()) {
            if (activeJobs.size() >= kMaxConcurrentAsrChunks) {
                runUntil([&] {
                    return activeJobs.size() < kMaxConcurrentAsrChunks
                        || abortRequested.load();
                });
                continue;
            }
            if (m_request.budget->tryAcquire(ClipConcurrencyBudget::AsrChunk)) {
                budgetAcquired = true;
                break;
            }
            runUntil([&] {
                return m_request.budget->hasCapacity(ClipConcurrencyBudget::AsrChunk)
                    || abortRequested.load();
            });
        }
        if (!budgetAcquired) {
            *chunkError = firstError.isEmpty()
                ? QStringLiteral("ASR 识别已中止。")
                : firstError;
            return AsrAudioChunkAction::Abort;
        }

        const int fileSerial = ++chunkFileSerial;
        const QString wavPath = QDir(m_workDir).filePath(
            QStringLiteral("asr_chunk_%1.wav").arg(fileSerial));
        QString writeError;
        if (!writeAsrChunkWav(wavPath, pcm, &writeError)) {
            m_request.budget->release(ClipConcurrencyBudget::AsrChunk);
            if (firstError.isEmpty()) {
                firstError = writeError;
            }
            abortRequested.store(true);
            *chunkError = writeError;
            return AsrAudioChunkAction::Abort;
        }
        launchAsrJob(slice, wavPath, ordinal);
        emitAggregateProgress(true);
        return AsrAudioChunkAction::Accept;
    };

    QString decodeError;
    const bool streamOk =
        streamAlignedPcmChunks(mediaPath, timelineDurationMs, options, handleChunk,
                               &decodeError);
    if (!streamOk) {
        const bool alreadyAborting = abortRequested.load();
        abortRequested.store(true);
        if (!alreadyAborting && firstError.isEmpty()) {
            firstError = decodeError.isEmpty()
                ? QStringLiteral("音频分片识别失败。")
                : decodeError;
        }
    }
    runUntil([&] { return activeJobs.isEmpty(); });
    for (QThread *thread : workerThreads) {
        if (!thread) {
            continue;
        }
        thread->wait();
        delete thread;
    }
    workerThreads.clear();
    if (isCancelRequested()) {
        if (error) {
            *error = QStringLiteral("已取消");
        }
        return false;
    }
    if (!streamOk || !firstError.isEmpty()) {
        if (error) {
            *error = firstError.isEmpty()
                ? QStringLiteral("音频分片识别失败。")
                : firstError;
        }
        return false;
    }
    for (int ordinal = 1; ordinal <= emittedChunks; ++ordinal) {
        const QVector<AsrUtterance> utterances =
            ownedChunksByOrdinal.value(ordinal);
        for (const AsrUtterance &utterance : utterances) {
            appendMergedUtterance(mergedUtterances, utterance);
        }
    }
    if (mergedUtterances.isEmpty()) {
        if (error) {
            *error = QStringLiteral("ASR 未识别到语音内容。");
        }
        return false;
    }
    std::stable_sort(mergedUtterances.begin(), mergedUtterances.end(),
                     [](const AsrUtterance &a, const AsrUtterance &b) {
                         return a.startMs < b.startMs;
                     });
    AsrTranscript result;
    result.utterances = mergedUtterances;
    result.text = transcriptTextFromUtterances(mergedUtterances);

    int utterancesWithWords = 0;
    for (const AsrUtterance &utterance : result.utterances) {
        if (!utterance.words.isEmpty()) {
            ++utterancesWithWords;
        }
    }
    if (utterancesWithWords == 0) {
        // 不影响成片：字幕会退回按文字长度分摊。出现这条日志通常说明
        // ASR 网关还没有把上游的 words 透传下来。
        qWarning() << "ASR response has no word timestamps; caption timing falls back "
                      "to proportional allocation";
    } else {
        qInfo() << "ASR word timestamps available for" << utterancesWithWords << "of"
                << result.utterances.size() << "utterances";
    }

    // 结果返回后进入“解析结果”阶段：先把完整转写稿写入 SQLite，
    // 再让该阶段至少可见约 900ms，与交互设计保持一致。
    QElapsedTimer resultPhaseClock;
    resultPhaseClock.start();

    PipelineUi::Event resultReady;
    resultReady.type = PipelineUi::EventType::AsrResult;
    resultReady.jobId = jobId;
    resultReady.durationMs = qMax(m_sourceDurationMs, result.durationMs());
    resultReady.count = result.utterances.size();
    resultReady.charCount = transcriptCharCount(result);
    resultReady.confidence = result.averageConfidence();
    resultReady.speakerCount = result.speakerCount();
    resultReady.text = QStringLiteral("识别完成，正在解析逐句时间轴…");
    emit pipelineEvent(resultReady);
    emit progress(0, QStringLiteral("识别完成，正在解析转写结果…"), 90);

    emit progress(0, QStringLiteral("正在保存 ASR 缓存…"), 95);
    if (!repository->saveAsrResult(m_request.sourceId, fingerprint, result, error)) {
        return false;
    }
    *transcript = result;

    const qint64 remainingMs = kAsrResultMinDisplayMs - resultPhaseClock.elapsed();
    if (remainingMs > 0) {
        QThread::msleep(static_cast<unsigned long>(remainingMs));
    }

    PipelineUi::Event done;
    done.type = PipelineUi::EventType::AsrFinished;
    done.jobId = jobId;
    done.count = result.utterances.size();
    done.charCount = transcriptCharCount(result);
    done.durationMs = qMax(m_sourceDurationMs, result.durationMs());
    done.confidence = result.averageConfidence();
    done.speakerCount = result.speakerCount();
    done.text = QStringLiteral("语音转写完成");
    emit pipelineEvent(done);

    emit progress(0, QStringLiteral("语音转写完成，共 %1 句").arg(result.utterances.size()),
                  100);
    return true;
}

QVector<LiveClipService::TranscriptChunk>
LiveClipService::buildChunks(const AsrTranscript &transcript, int chunkCount) const
{
    QVector<TranscriptChunk> chunks;
    const QVector<AsrUtterance> &utterances = transcript.utterances;
    if (utterances.isEmpty()) {
        return chunks;
    }

    // 按目标成片数量把转写均分为等长时间窗（60 分钟选 2 条 → 2×30 分钟）。
    // 条数范围由 5–60 分钟/条的素材预算保证，因此窗口不会超过 60 分钟上限。
    // 切点尽量落在句号上，避免把一句话拆到两个窗口。
    const qint64 asrDurationMs = transcript.durationMs();
    const int utteranceCount = int(utterances.size());
    chunkCount = qBound(1, chunkCount, utteranceCount);

    const auto appendChunk = [&chunks](const QVector<AsrUtterance> &segments) {
        if (segments.isEmpty()) {
            return;
        }
        TranscriptChunk chunk;
        chunk.startMs = segments.first().startMs;
        chunk.endMs = segments.last().endMs;
        chunk.segments = segments;
        chunks.append(chunk);
    };

    if (chunkCount <= 1) {
        appendChunk(utterances);
        return chunks;
    }

    // 句号对齐的搜索半径限制在窗口时长的 1/10，避免小窗口被切得忽长忽短。
    const qint64 windowMs = asrDurationMs / qMax(1, chunkCount);
    const qint64 searchRadiusMs =
        qMin(kChunkSplitSearchMs, qMax<qint64>(1000, windowMs / 10));

    int previousSplit = 0;
    for (int i = 1; i < chunkCount; ++i) {
        const qint64 targetMs = asrDurationMs * i / chunkCount;
        // 剩余段至少各占一句，避免切点越过末尾。
        const int maxSplit = utteranceCount - (chunkCount - i);
        int split = splitIndexNear(utterances, targetMs, previousSplit + 1,
                                   searchRadiusMs);
        split = qBound(previousSplit + 1, split, maxSplit);
        appendChunk(utterances.mid(previousSplit, split - previousSplit));
        previousSplit = split;
    }
    appendChunk(utterances.mid(previousSplit));
    return chunks;
}

QString LiveClipService::sanitizeTitle(const QString &raw) const
{
    QString title = raw.trimmed();
    if (title.size() > 12) {
        title.truncate(12);
    }
    return title.size() >= 2 ? title : QString();
}

QString LiveClipService::sanitizeDescription(const QString &raw) const
{
    QString description = raw.trimmed();
    if (description.size() > 128) {
        description.truncate(128);
    }
    return description;
}

QStringList LiveClipService::sanitizeTopics(const QStringList &raw) const
{
    QStringList topics;
    QSet<QString> seen;
    for (const QString &item : raw) {
        QString topic = item.trimmed();
        while (topic.startsWith(QLatin1Char('#'))
               || topic.startsWith(QChar(0xFF03))) {
            topic.remove(0, 1);
            topic = topic.trimmed();
        }
        if (topic.isEmpty()) {
            continue;
        }
        if (topic.size() > 12) {
            topic.truncate(12);
        }
        if (topic.size() < 2 || seen.contains(topic)) {
            continue;
        }
        seen.insert(topic);
        topics.append(topic);
        if (topics.size() >= 6) {
            break;
        }
    }
    return topics;
}

QString LiveClipService::resolveDraftInputPath(const MediaSource &source,
                                               QString *error)
{
    if (!source.localPath.endsWith(QLatin1String(".m3u8"), Qt::CaseInsensitive)) {
        return source.localPath;
    }

    // HLS 的输入 seek 落在分片/关键帧边界时会偏后，导致切片时长短于请求值。
    // 成片阶段统一使用录制目录里的完整 MP4；没有时由 ensureRecordingMp4()
    // 复用预览缓存或无损合成一次，后续任务直接复用该文件。
    const QFileInfo playlist(source.localPath);
    const QString dirPath = playlist.absolutePath();
    const QString sourceBase =
        QFileInfo(QUrl(source.sourceUri).path()).completeBaseName();
    // 兼容旧版本/外部工具在录制目录里生成的 MP4；标准产物 index.mp4
    // 交给 ensureRecordingMp4() 按播放列表完成度和生成时间统一校验。
    QStringList candidates;
    candidates << QDir(dirPath).filePath(
                      MediaUtils::sanitizeFileComponent(source.title, 80)
                      + QStringLiteral(".mp4"));
    candidates << QDir(dirPath).filePath(playlist.absoluteDir().dirName()
                                         + QStringLiteral(".mp4"));
    if (!sourceBase.isEmpty()) {
        candidates << QDir(dirPath).filePath(
            MediaUtils::sanitizeFileComponent(sourceBase, 80)
            + QStringLiteral(".mp4"));
    }
    candidates << QDir(dirPath).filePath(QStringLiteral("recording.mp4"));
    for (const QString &candidate : candidates) {
        // 中断恢复的录像最后一段可能被截断，允许少一个分片（6000ms）；
        // 时长偏短但包数与输入一致（时间戳跳变）同样视为完整。
        if (!FfmpegUtils::recordingMp4IsComplete(candidate, source.localPath, 6000)) {
            continue;
        }
        qInfo() << "Draft clips will be cut from existing MP4:" << candidate;
        return candidate;
    }

    QString mp4Path;
    bool promoted = true;
    if (!FfmpegUtils::ensureRecordingMp4(source.localPath, &mp4Path, error, &promoted)) {
        return QString();
    }
    if (mp4Path.isEmpty()) {
        if (error) {
            *error = QStringLiteral("无法准备完整 MP4 文件。");
        }
        return QString();
    }
    if (!promoted) {
        qWarning() << "Using un-promoted complete MP4 part for draft cutting:"
                   << mp4Path;
    }
    qInfo() << "Draft clips will be cut from MP4:" << mp4Path;
    return mp4Path;
}

bool LiveClipService::createDraftForProject(CapCutMateClient *capcut,
                                            LlmClient *llm, HttpClient *http,
                                            const QString &inputPath,
                                            const SelectedProject &project, int index,
                                            double speed, ClipDraft *draftRecord,
                                            QString *error,
                                            const std::atomic<bool> *abortFlag)
{
    const double boundedSpeed = qBound(0.5, speed, 2.0);

    // 草稿生成的过程页按真实执行顺序拆成 6 步；每步开始/结束时上报，
    // 单次接口调用没有内部进度，用 0/100 表示开始与完成。
    // 本函数可在工作线程并发执行：步骤事件通过队列投递回服务线程再发射。
    QElapsedTimer stepClock;
    int currentStep = 0;
    auto emitStep = [this, index, &stepClock, &currentStep](
                        int step, PipelineUi::StepStatus status, int percent,
                        const QString &detail) {
        currentStep = step;
        PipelineUi::Event event;
        event.type = PipelineUi::EventType::DraftStep;
        event.index = index + 1;
        event.step = step;
        event.status = static_cast<int>(status);
        event.percent = qBound(0, percent, 100);
        event.detail = detail;
        event.durationMs = stepClock.isValid() ? stepClock.elapsed() : 0;
        QMetaObject::invokeMethod(
            this, [this, event]() { emit pipelineEvent(event); },
            Qt::QueuedConnection);
    };
    auto emitFailure = [&](int step, const QString &fallback) {
        emitStep(step, PipelineUi::StepStatus::Failed, 0,
                 (error && !error->isEmpty()) ? *error : fallback);
    };
    const auto aborted = [abortFlag] {
        return abortFlag && abortFlag->load();
    };
    const auto failIfAborted = [&]() -> bool {
        if (!aborted()) {
            return false;
        }
        if (error) {
            *error = QStringLiteral("已取消");
        }
        emitFailure(currentStep, QStringLiteral("已取消"));
        return true;
    };

    if (failIfAborted()) {
        return false;
    }
    if (project.ranges.isEmpty()) {
        if (error) {
            *error = QStringLiteral("成片没有可用的视频片段。");
        }
        emitFailure(0, QStringLiteral("视频裁剪失败"));
        return false;
    }
    if (!draftRecord) {
        if (error) {
            *error = QStringLiteral("草稿记录输出为空。");
        }
        emitFailure(5, QStringLiteral("保存草稿记录失败"));
        return false;
    }

    QVector<CapCutVideoInfo> videos;
    QVector<CapCutCaption> captions;
    // 与 captions 一一对应的未折行文本，用于翻译（折行后的 \n 不适合放进提示词）。
    QStringList captionTexts;
    QStringList clipPaths;
    // 切片真实时长（原速，作为 add_videos 的素材时长）与成片播放轴时长（除以倍速）。
    QVector<qint64> sourceDurations;
    QVector<qint64> playbackDurations;
    int canvasWidth = kLandscapeCanvasWidth;
    int canvasHeight = kLandscapeCanvasHeight;
    bool hasCanvasSize = false;

    const int rangeCount = project.ranges.size();
    // 每个裁剪片段与一个选中句段一一对应：按所属句段断句并取词级时间，
    // 后续只在该片段内换算时间轴，避免跨片段串字幕或时间线错位。
    QVector<QVector<TimedCaption>> rangeTimedCaptions;
    rangeTimedCaptions.reserve(rangeCount);
    for (int i = 0; i < rangeCount; ++i) {
        if (i < project.captions.size()) {
            rangeTimedCaptions.append(CaptionTiming::splitUtterance(
                project.captions.at(i), kCaptionMaxChars));
        } else {
            rangeTimedCaptions.append(QVector<TimedCaption>());
        }
    }

    // 1. 按时间范围裁剪并重新编码为剪映兼容的 H.264/AAC MP4。
    stepClock.start();
    emitStep(0, PipelineUi::StepStatus::Running, 0,
             QStringLiteral("准备裁入 %1 段视频").arg(rangeCount));
    for (int i = 0; i < rangeCount; ++i) {
        if (failIfAborted()) {
            return false;
        }
        const ClipRange &range = project.ranges.at(i);
        const QString clipPath = QDir(m_workDir).filePath(
            QStringLiteral("clip_%1_%2.mp4").arg(index + 1).arg(i + 1));

        emitStep(0, PipelineUi::StepStatus::Running, 100 * i / rangeCount,
                 QStringLiteral("正在裁入第 %1/%2 段 · %3")
                     .arg(i + 1)
                     .arg(rangeCount)
                     .arg(PipelineUi::formatRange(range.startMs, range.endMs)));
        if (!FfmpegUtils::cutClip(inputPath, range.startMs, range.endMs, clipPath,
                                  error, QString::fromLatin1(kLiveClipAudioFilter))) {
            emitFailure(0, QStringLiteral("视频裁剪失败"));
            return false;
        }
        clipPaths.append(clipPath);

        // 切片保持源分辨率，按源画幅在 1920×1080 / 1080×1920 中选择最接近的一档。
        if (!hasCanvasSize) {
            int width = 0;
            int height = 0;
            if (FfmpegUtils::videoSize(clipPath, &width, &height)) {
                const QSize canvas = nearestDraftCanvasSize(width, height);
                canvasWidth = canvas.width();
                canvasHeight = canvas.height();
                hasCanvasSize = true;
            }
        }

        // 切片按原速裁剪；倍速在 add_videos 的 scene_timelines 中应用到草稿，
        // 保证剪映里能看到片段速度，也避免重复转码损失画质。
        qint64 sourceMs = 0;
        const qint64 wantMs = qMax<qint64>(1, range.durationMs());
        if (!FfmpegUtils::mediaDurationMs(clipPath, &sourceMs) || sourceMs <= 0
            || qAbs(sourceMs - wantMs) > 2500) {
            sourceMs = wantMs;
        }
        sourceDurations.append(sourceMs);
        playbackDurations.append(
            qMax<qint64>(1, qRound64(sourceMs / boundedSpeed)));

        emitStep(0, PipelineUi::StepStatus::Running, 100 * (i + 1) / rangeCount,
                 QStringLiteral("已裁入第 %1/%2 段 · %3")
                     .arg(i + 1)
                     .arg(rangeCount)
                     .arg(PipelineUi::formatRange(range.startMs, range.endMs)));
    }
    emitStep(0, PipelineUi::StepStatus::Done, 100,
             QStringLiteral("裁入 %1 段 · 共 %2 · %3×")
                 .arg(rangeCount)
                 .arg(formatSeconds(totalDuration(project.ranges)))
                 .arg(boundedSpeed, 0, 'f', 2));

    // 2. 上传切片；剪映小助手所有素材都必须用 URL 表示。
    stepClock.restart();
    emitStep(1, PipelineUi::StepStatus::Running, 0,
             QStringLiteral("准备上传 %1 个切片").arg(clipPaths.size()));
    qint64 offsetMs = 0;
    for (int i = 0; i < clipPaths.size(); ++i) {
        if (failIfAborted()) {
            return false;
        }
        emitStep(1, PipelineUi::StepStatus::Running, 100 * i / clipPaths.size(),
                 QStringLiteral("上传第 %1/%2 个切片")
                     .arg(i + 1)
                     .arg(clipPaths.size()));
        QString clipUrl;
        if (!capcut->uploadFile(clipPaths.at(i), m_request.apiKey, &clipUrl, error,
                                [&] { return aborted(); })) {
            if (failIfAborted()) {
                return false;
            }
            emitFailure(1, QStringLiteral("切片上传失败"));
            return false;
        }

        CapCutVideoInfo video;
        video.url = clipUrl;
        // start/end 是草稿时间轴上的累计位置，scene 区间是变速后的播放范围；
        // add_videos 用两者之比得到片段速度（1.0× 时不提交 scene_timelines）。
        video.startUs = offsetMs * 1000;
        video.endUs = (offsetMs + sourceDurations.at(i)) * 1000;
        if (qAbs(boundedSpeed - 1.0) > 0.001) {
            video.sceneStartUs = offsetMs * 1000;
            video.sceneEndUs = (offsetMs + playbackDurations.at(i)) * 1000;
        }
        videos.append(video);
        offsetMs += playbackDurations.at(i);

        emitStep(1, PipelineUi::StepStatus::Running, 100 * (i + 1) / clipPaths.size(),
                 QStringLiteral("已上传第 %1/%2 个切片")
                     .arg(i + 1)
                     .arg(clipPaths.size()));
    }
    emitStep(1, PipelineUi::StepStatus::Done, 100,
             QStringLiteral("%1 个切片已上传").arg(clipPaths.size()));

    // 3. 每个选中句段只写入自己的裁剪片段；字幕按该片段的裁剪起点、播放轴
    //    累计偏移与倍速换算，保证与裁剪后的视频/音频时间线完全对齐。
    qint64 captionOffsetMs = 0;
    // 剪映小助手把字幕写进同一条轨道，时间一旦重叠会整批失败（2019）。
    // 切片播放时长可能短于 ASR 区间（尤其是 HLS 分片 seek），上一段末尾字幕
    // 会越过下一段起点，所以重叠保护必须跨区间累计，并截到当前切片播放结尾。
    qint64 previousCaptionEndUs = -1;
    for (int i = 0; i < rangeCount; ++i) {
        const ClipRange &range = project.ranges.at(i);
        const qint64 clipOffsetUs = captionOffsetMs * 1000;
        const qint64 rangeEndUs =
            (captionOffsetMs + playbackDurations.at(i)) * 1000;
        for (const TimedCaption &timed : rangeTimedCaptions.at(i)) {
            const qint64 captionStart = qMax(timed.startMs, range.startMs);
            const qint64 captionEnd = qMin(timed.endMs, range.endMs);
            // 词级时间线下单个字可能只有几十毫秒，只丢弃真正退化的超短片段。
            if (captionEnd - captionStart < 50) {
                continue;
            }
            // 字幕随视频同步变速：相对裁剪起点的原速时间除以倍速。
            qint64 startUs =
                clipOffsetUs
                + qRound64((captionStart - range.startMs) / boundedSpeed) * 1000;
            qint64 endUs = qMin(
                clipOffsetUs
                    + qRound64((captionEnd - range.startMs) / boundedSpeed) * 1000,
                rangeEndUs);
            if (previousCaptionEndUs >= 0 && startUs < previousCaptionEndUs) {
                startUs = previousCaptionEndUs;
            }
            if (endUs - startUs < 50 * 1000) {
                continue;
            }
            CapCutCaption caption;
            caption.startUs = startUs;
            caption.endUs = endUs;
            // 超长句段已在拆分阶段切成多条独立字幕，这里直接使用单条文本。
            caption.text = timed.text;
            captions.append(caption);
            captionTexts.append(timed.text);
            previousCaptionEndUs = endUs;
        }
        captionOffsetMs += playbackDurations.at(i);
    }

    // 4. 创建草稿，把所有裁剪片段依次添加到主视频轨。
    stepClock.restart();
    emitStep(2, PipelineUi::StepStatus::Running, 0,
             QStringLiteral("正在新建 %1×%2 工程").arg(canvasWidth).arg(canvasHeight));
    if (failIfAborted()) {
        return false;
    }
    CapCutDraftInfo draft;
    if (!capcut->createDraft(canvasWidth, canvasHeight, &draft, error,
                             [&] { return aborted(); })) {
        if (failIfAborted()) {
            return false;
        }
        emitFailure(2, QStringLiteral("创建剪映草稿失败"));
        return false;
    }
    emitStep(2, PipelineUi::StepStatus::Done, 100,
             QStringLiteral("新建 %1×%2 工程 · 按源画幅匹配")
                 .arg(canvasWidth)
                 .arg(canvasHeight));

    // 自动成片包装：转场与 v3 模板一致——每个草稿随机挑一对相邻切片，
    // 只写一种转场；转场挂在左段上，随 add_videos 一次性写入主轨。
    QStringList packagingDetails;
    QString transitionTitle;
    // 平台去重按段随机缩放，add_videos 的缩放是请求级参数；带转场的一对切片
    // 必须在同一请求内提交，因此记下左段索引，按批写入时整对一起发。
    int transitionPairIndex = -1;
    if (m_request.transitions) {
        transitionPairIndex =
            pickTransitionPairIndex(videos, kTransitionDurationUs);
        if (transitionPairIndex >= 0) {
            const QStringList &titles = transitionTitles();
            transitionTitle = titles.at(
                QRandomGenerator::global()->bounded(int(titles.size())));
            CapCutVideoInfo &left = videos[transitionPairIndex];
            left.transition = transitionTitle;
            left.transitionDurationUs = kTransitionDurationUs;
            qInfo() << "Video transition:" << transitionTitle << "between clip"
                    << transitionPairIndex + 1 << "and" << transitionPairIndex + 2;
        } else {
            qInfo() << "Video transition skipped: no adjacent clip pair longer than"
                    << kTransitionDurationUs << "us";
        }
    }

    if (failIfAborted()) {
        return false;
    }
    stepClock.restart();
    emitStep(3, PipelineUi::StepStatus::Running, 0,
             QStringLiteral("写入 %1 个视频片段").arg(videos.size()));
    if (m_request.dedup) {
        // 平台去重：每段切片独立随机放大 0%–10%，打散与源素材的画面指纹。
        // 缩放为请求级参数，因此默认一段一次 add_videos；带转场的一对共用
        // 同一随机系数，保证转场仍落在两段之间。
        int written = 0;
        for (int i = 0; i < videos.size();) {
            if (failIfAborted()) {
                return false;
            }
            QVector<CapCutVideoInfo> batch;
            if (i == transitionPairIndex && i + 1 < videos.size()) {
                batch.append(videos.at(i));
                batch.append(videos.at(i + 1));
                i += 2;
            } else {
                batch.append(videos.at(i));
                i += 1;
            }
            const double scale = randomDedupScale();
            emitStep(3, PipelineUi::StepStatus::Running,
                     80 * written / videos.size(),
                     QStringLiteral("写入第 %1/%2 个视频片段")
                         .arg(written + 1)
                         .arg(videos.size()));
            if (!capcut->addVideos(draft.draftUrl, batch, scale, scale, error,
                                   [&] { return aborted(); })) {
                if (failIfAborted()) {
                    return false;
                }
                emitFailure(3, QStringLiteral("添加切片资源失败"));
                return false;
            }
            written += batch.size();
        }
        packagingDetails.append(QStringLiteral("切片随机放大"));
    } else if (!capcut->addVideos(draft.draftUrl, videos, 1.0, 1.0, error,
                                  [&] { return aborted(); })) {
        if (failIfAborted()) {
            return false;
        }
        emitFailure(3, QStringLiteral("添加切片资源失败"));
        return false;
    }
    if (!transitionTitle.isEmpty()) {
        packagingDetails.append(
            QStringLiteral("转场「%1」").arg(transitionTitle));
    }

    // 自动成片包装：按「成片设置」开关写特效/贴纸/滤镜轨，手法与 v3 模板一致——
    // 特效与贴纸贴着解说节奏选一段字幕窗口，滤镜以很低的强度覆盖整条时间轴。
    // 写入失败不阻断草稿（用户仍可在剪映中调整），只在步骤详情里提示。
    if (m_request.effects || m_request.stickers || m_request.filters) {
        emitStep(3, PipelineUi::StepStatus::Running, 85,
                 QStringLiteral("正在叠加自动包装"));
    }
    if (m_request.effects) {
        if (failIfAborted()) {
            return false;
        }
        const QVector<EffectPreset> &presets = effectPresets();
        const EffectPreset preset =
            presets.at(QRandomGenerator::global()->bounded(int(presets.size())));
        qint64 effectStartUs = 0;
        qint64 effectEndUs = 0;
        if (pickRandomEffectWindow(captions, preset.minUs, preset.maxUs,
                                   &effectStartUs, &effectEndUs)) {
            const QString title = QString::fromUtf8(preset.title);
            QString effectError;
            const QVector<CapCutEffectInfo> effects = {
                {title, effectStartUs, effectEndUs},
            };
            if (capcut->addEffects(draft.draftUrl, effects, &effectError,
                                   [&] { return aborted(); })) {
                packagingDetails.append(QStringLiteral("特效「%1」").arg(title));
            } else if (failIfAborted()) {
                return false;
            } else {
                qWarning() << "Video effect skipped:" << effectError;
                Telemetry::reportDegraded(
                    QStringLiteral("liveclip"), QStringLiteral("自动包装特效写入失败"),
                    QStringLiteral("sourceId=%1; error=%2")
                        .arg(m_request.sourceId).arg(effectError),
                    QString::number(m_request.sourceId), QStringLiteral("packaging"));
                packagingDetails.append(QStringLiteral("特效未写入"));
            }
        } else {
            qInfo() << "Video effect skipped: no caption window between"
                    << preset.minUs << "and" << preset.maxUs << "us";
        }
    }
    if (m_request.stickers) {
        if (failIfAborted()) {
            return false;
        }
        const QVector<StickerPreset> &presets = stickerPresets();
        const StickerPreset preset =
            presets.at(QRandomGenerator::global()->bounded(int(presets.size())));
        qint64 stickerStartUs = 0;
        qint64 stickerEndUs = 0;
        if (pickRandomEffectWindow(captions, kStickerMinDurationUs,
                                   kStickerMaxDurationUs, &stickerStartUs,
                                   &stickerEndUs)) {
            const QString name = QString::fromUtf8(preset.name);
            QString stickerError;
            if (capcut->addSticker(draft.draftUrl,
                                   QString::fromLatin1(preset.stickerId),
                                   stickerStartUs, stickerEndUs, preset.scale,
                                   preset.transformX, preset.transformY,
                                   &stickerError, [&] { return aborted(); })) {
                qInfo() << "Video sticker added:" << name << preset.stickerId
                        << stickerStartUs << stickerEndUs;
                packagingDetails.append(QStringLiteral("贴纸「%1」").arg(name));
            } else if (failIfAborted()) {
                return false;
            } else {
                qWarning() << "Video sticker skipped:" << stickerError;
                Telemetry::reportDegraded(
                    QStringLiteral("liveclip"), QStringLiteral("自动包装贴纸写入失败"),
                    QStringLiteral("sourceId=%1; error=%2")
                        .arg(m_request.sourceId).arg(stickerError),
                    QString::number(m_request.sourceId), QStringLiteral("packaging"));
                packagingDetails.append(QStringLiteral("贴纸未写入"));
            }
        } else {
            qInfo() << "Video sticker skipped: no caption window between"
                    << kStickerMinDurationUs << "and" << kStickerMaxDurationUs
                    << "us";
        }
    }
    if (m_request.filters && offsetMs > 0) {
        if (failIfAborted()) {
            return false;
        }
        const QStringList &titles = filterTitles();
        const QString title =
            titles.at(QRandomGenerator::global()->bounded(int(titles.size())));
        // 强度沿用 v3 模板的 1–30，给成片一层很淡的统一色调。
        const double intensity = QRandomGenerator::global()->bounded(1, 31);
        QString filterError;
        const QVector<CapCutFilterInfo> filters = {
            {title, 0, offsetMs * 1000, intensity},
        };
        if (capcut->addFilters(draft.draftUrl, filters, &filterError,
                               [&] { return aborted(); })) {
            packagingDetails.append(QStringLiteral("滤镜「%1」").arg(title));
        } else if (failIfAborted()) {
            return false;
        } else {
            qWarning() << "Video filter skipped:" << filterError;
            Telemetry::reportDegraded(
                QStringLiteral("liveclip"), QStringLiteral("自动包装滤镜写入失败"),
                QStringLiteral("sourceId=%1; error=%2")
                    .arg(m_request.sourceId).arg(filterError),
                QString::number(m_request.sourceId), QStringLiteral("packaging"));
            packagingDetails.append(QStringLiteral("滤镜未写入"));
        }
    }

    // 平台去重：低透明度随机图片叠层，须在主视频之后、字幕之前落轨——
    // 放在主轨之前会被完全不透明的主轨盖住，放在字幕之后会盖住字幕。
    // 取图或落轨失败都只降级记录，不阻断成片。
    if (m_request.dedup) {
        if (failIfAborted()) {
            return false;
        }
        emitStep(3, PipelineUi::StepStatus::Running, 95,
                 QStringLiteral("正在叠加去重图片"));
        AssetsClient assets(http);
        QVector<ImageAsset> images;
        QString imageError;
        if (!runWithBackoff(
                [&](QString *attemptError) {
                    return assets.randomImages(kDedupImageCount, kDedupImageTag,
                                               &images, attemptError);
                },
                &imageError, abortFlag)) {
            if (failIfAborted()) {
                return false;
            }
            qWarning() << "Dedup images skipped:" << imageError;
            Telemetry::reportDegraded(
                QStringLiteral("liveclip"), QStringLiteral("去重图片获取失败"),
                QStringLiteral("sourceId=%1; error=%2")
                    .arg(m_request.sourceId).arg(imageError),
                QString::number(m_request.sourceId), QStringLiteral("packaging"));
            packagingDetails.append(QStringLiteral("去重图片未获取"));
        } else if (images.isEmpty()) {
            qWarning() << "Dedup images skipped: no image tagged" << kDedupImageTag;
            Telemetry::reportDegraded(
                QStringLiteral("liveclip"), QStringLiteral("去重图片为空"),
                QStringLiteral("sourceId=%1; tag=%2")
                    .arg(m_request.sourceId)
                    .arg(kDedupImageTag),
                QString::number(m_request.sourceId), QStringLiteral("packaging"));
            packagingDetails.append(QStringLiteral("去重图片未获取"));
        } else {
            const QVector<DedupImagePlacement> placements =
                buildDedupPlacements(images, offsetMs * 1000);
            int applied = 0;
            for (const DedupImagePlacement &placement : placements) {
                if (failIfAborted()) {
                    return false;
                }
                // 去重图片链接同样只有 24 小时有效期：如果素材服务返回了
                // resource_id，就在真正写轨前通过 AK/SK 再取一次最新签名地址。
                QString freshUrl = placement.url;
                if (!placement.resourceId.isEmpty()) {
                    QString resolveError;
                    QString resolved;
                    if (runWithBackoff(
                            [&](QString *attemptError) {
                                return assets.resourceUrl(placement.resourceId,
                                                          &resolved,
                                                          attemptError);
                            },
                            &resolveError, abortFlag)) {
                        freshUrl = resolved;
                    } else {
                        if (failIfAborted()) {
                            return false;
                        }
                        qWarning() << "Dedup image refresh failed:" << resolveError;
                        Telemetry::reportDegraded(
                            QStringLiteral("liveclip"),
                            QStringLiteral("去重图片地址刷新失败"),
                            QStringLiteral("sourceId=%1; resourceId=%2; error=%3")
                                .arg(m_request.sourceId)
                                .arg(placement.resourceId)
                                .arg(resolveError),
                            QString::number(m_request.sourceId),
                            QStringLiteral("packaging"));
                        continue;
                    }
                }
                // alpha / scale / transform 是请求级参数，每张坐标不同，
                // 只能一张一组逐次调用 add_images。
                const QVector<CapCutImageInfo> imageInfos = {
                    {freshUrl, placement.startUs, placement.endUs},
                };
                QString addError;
                if (capcut->addImages(draft.draftUrl, imageInfos,
                                      kDedupImageScale, kDedupImageScale,
                                      placement.transformX, placement.transformY,
                                      kDedupImageAlpha, &addError,
                                      [&] { return aborted(); })) {
                    ++applied;
                } else if (failIfAborted()) {
                    return false;
                } else {
                    qWarning() << "Dedup image skipped:" << addError;
                    Telemetry::reportDegraded(
                        QStringLiteral("liveclip"), QStringLiteral("去重图片写入失败"),
                        QStringLiteral("sourceId=%1; error=%2")
                            .arg(m_request.sourceId).arg(addError),
                        QString::number(m_request.sourceId),
                        QStringLiteral("packaging"));
                }
            }
            if (applied > 0) {
                qInfo() << "Dedup image overlay applied:" << applied
                        << "fetched:" << images.size()
                        << "alpha:" << kDedupImageAlpha;
                packagingDetails.append(
                    QStringLiteral("去重图片 %1 张").arg(applied));
            } else {
                packagingDetails.append(QStringLiteral("去重图片未写入"));
            }
        }
    }

    QString videoDetail = QStringLiteral("%1 个视频片段已写入主轨").arg(videos.size());
    if (!packagingDetails.isEmpty()) {
        videoDetail += QStringLiteral(" · ")
            + packagingDetails.join(QStringLiteral(" · "));
    }
    emitStep(3, PipelineUi::StepStatus::Done, 100, videoDetail);

    stepClock.restart();
    emitStep(4, PipelineUi::StepStatus::Running, 0,
             QStringLiteral("逐句写入 %1 条字幕").arg(captions.size()));
    // 字体、描边、入场动画与位置每条成片随机选择一套。
    const CapCutCaptionStyle captionStyle = randomCaptionStyle();
    if (failIfAborted()) {
        return false;
    }
    if (!capcut->addCaptions(draft.draftUrl, captions, captionStyle, error,
                             [&] { return aborted(); })) {
        if (failIfAborted()) {
            return false;
        }
        emitFailure(4, QStringLiteral("添加字幕失败"));
        return false;
    }

    // 自动音效：按 v3 模板用大模型稀疏挑选字幕，贴字幕起点写入 add_audios。
    // 选点或写轨失败都不阻断草稿，只在「添加字幕」步骤详情提示。
    int sfxCount = 0;
    QString sfxNote;
    if (m_request.sfx && captions.isEmpty()) {
        sfxNote = QStringLiteral("没有可配音效的字幕");
    } else if (m_request.sfx) {
        if (failIfAborted()) {
            return false;
        }
        // 音效目录与 URL 只在本次草稿写入前实时获取：素材服务签名链接
        // 只有 24 小时有效期，不能复用上一轮/上一条草稿的地址。
        AssetsClient assets(http);
        QVector<SfxAsset> sfxAssets;
        QString sfxCatalogError;
        QVector<SfxCategory> sfxCategories;
        if (runWithBackoff(
                [&](QString *attemptError) {
                    return assets.listSfx(&sfxAssets, attemptError);
                },
                &sfxCatalogError, abortFlag)) {
            sfxCategories = buildSfxCategories(sfxAssets);
            qInfo() << "SFX catalog ready:" << sfxCategories.size();
        } else {
            if (failIfAborted()) {
                return false;
            }
            qWarning() << "SFX catalog unavailable:" << sfxCatalogError;
            Telemetry::reportDegraded(
                QStringLiteral("liveclip"), QStringLiteral("音效素材目录获取失败"),
                QStringLiteral("sourceId=%1; error=%2")
                    .arg(m_request.sourceId).arg(sfxCatalogError),
                QString::number(m_request.sourceId), QStringLiteral("packaging"));
            sfxNote = QStringLiteral("音效素材不可用");
        }

        if (!sfxCategories.isEmpty() && !llm) {
            sfxNote = QStringLiteral("音效服务不可用");
        } else if (!sfxCategories.isEmpty()) {
            emitStep(4, PipelineUi::StepStatus::Running, 30,
                     QStringLiteral("正在挑选字幕音效"));
            LlmSfxRequest sfxRequest;
            sfxRequest.baseUrl = m_request.gatewayBaseUrl;
            sfxRequest.apiKey = m_request.apiKey;
            sfxRequest.model = m_request.llmModel;
            sfxRequest.segments.reserve(captions.size());
            for (int i = 0; i < captions.size(); ++i) {
                sfxRequest.segments.append(
                    {captions.at(i).startUs / 1000, captions.at(i).endUs / 1000,
                     captionTexts.value(i)});
            }
            sfxRequest.categories.reserve(sfxCategories.size());
            for (const SfxCategory &category : sfxCategories) {
                sfxRequest.categories.append({category.name, category.usageHint});
            }

            QVector<int> selections;
            QString sfxError;
            const auto onSfxStatus = [&emitStep](const QString &text) {
                emitStep(4, PipelineUi::StepStatus::Running, 35, text);
            };
            if (!llm->selectSfx(sfxRequest, &selections, &sfxError, onSfxStatus,
                                [&] { return aborted(); })) {
                if (failIfAborted()) {
                    return false;
                }
                qWarning() << "SFX selection failed:" << sfxError;
                Telemetry::reportDegraded(
                    QStringLiteral("liveclip"), QStringLiteral("音效选点失败"),
                    QStringLiteral("sourceId=%1; error=%2")
                        .arg(m_request.sourceId).arg(sfxError),
                    QString::number(m_request.sourceId), QStringLiteral("packaging"));
                sfxNote = QStringLiteral("音效未生成");
            } else {
                const qint64 timelineEndUs = offsetMs * 1000;
                const qint64 captionEndMs =
                    captions.isEmpty() ? 0 : captions.last().endUs / 1000;
                // 与 v3 一致：约每 60 秒 5 处音效，单条成片最多 8 处。
                const int budget = qBound(
                    0, qRound(double(captionEndMs) / 60000.0 * 5.0), 8);
                // 本地音效池与 v3 的分类语义不同，这里不再套用 v3 的类别优先级，
                // 只按字幕时间顺序截断到大模型被允许的建议数量。
                QVector<int> eligible;
                eligible.reserve(selections.size());
                for (int i = 0; i < selections.size() && i < captions.size(); ++i) {
                    const int category = selections.at(i);
                    if (category >= 0 && category < sfxCategories.size()) {
                        eligible.append(i);
                    }
                }
                const int take = qMin(budget, int(eligible.size()));
                QVector<CapCutAudioInfo> sfxInfos;
                sfxInfos.reserve(take);
                for (int i = 0; i < take; ++i) {
                    if (failIfAborted()) {
                        return false;
                    }
                    const int captionIndex = eligible.at(i);
                    const SfxCategory &category =
                        sfxCategories.at(selections.at(captionIndex));
                    const qint64 startUs = captions.at(captionIndex).startUs;
                    const qint64 durationUs = category.durationMs * 1000;
                    const qint64 endUs = startUs + durationUs;
                    // 与 v3 一致：结束时间超出成片时间轴的音效直接丢弃。
                    if (startUs < 0 || endUs > timelineEndUs) {
                        continue;
                    }
                    // 真正写入草稿前按 resource_id 重新换取最新签名地址。
                    QString freshUrl;
                    QString resolveError;
                    if (category.resourceId.isEmpty()
                        || !runWithBackoff(
                            [&](QString *attemptError) {
                                return assets.resourceUrl(category.resourceId,
                                                          &freshUrl,
                                                          attemptError);
                            },
                            &resolveError, abortFlag)) {
                        if (failIfAborted()) {
                            return false;
                        }
                        qWarning() << "SFX resource refresh failed:"
                                   << category.name << category.resourceId
                                   << resolveError;
                        Telemetry::reportDegraded(
                            QStringLiteral("liveclip"),
                            QStringLiteral("音效资源地址刷新失败"),
                            QStringLiteral("sourceId=%1; name=%2; resourceId=%3; error=%4")
                                .arg(m_request.sourceId)
                                .arg(category.name)
                                .arg(category.resourceId)
                                .arg(resolveError),
                            QString::number(m_request.sourceId),
                            QStringLiteral("packaging"));
                        continue;
                    }
                    CapCutAudioInfo info;
                    info.url = freshUrl;
                    info.startUs = startUs;
                    info.endUs = endUs;
                    info.volume = kSfxVolume;
                    info.durationUs = durationUs;
                    sfxInfos.append(info);
                }

                const QVector<QVector<CapCutAudioInfo>> batches =
                    groupSfxBatches(dedupeSfxInfos(sfxInfos));
                int written = 0;
                bool failed = false;
                for (int batch = 0; batch < batches.size(); ++batch) {
                    if (failIfAborted()) {
                        return false;
                    }
                    emitStep(4, PipelineUi::StepStatus::Running,
                             40 + 10 * batch / qMax(1, int(batches.size())),
                             QStringLiteral("正在写入 %1/%2 组音效")
                                 .arg(batch + 1)
                                 .arg(batches.size()));
                    QString audioError;
                    if (capcut->addAudios(draft.draftUrl, batches.at(batch),
                                          &audioError,
                                          [&] { return aborted(); })) {
                        written += int(batches.at(batch).size());
                    } else if (failIfAborted()) {
                        return false;
                    } else {
                        failed = true;
                        qWarning() << "SFX batch failed:" << audioError;
                        Telemetry::reportDegraded(
                            QStringLiteral("liveclip"), QStringLiteral("音效写入失败"),
                            QStringLiteral("sourceId=%1; batch=%2/%3; error=%4")
                                .arg(m_request.sourceId)
                                .arg(batch + 1)
                                .arg(batches.size())
                                .arg(audioError),
                            QString::number(m_request.sourceId),
                            QStringLiteral("packaging"));
                    }
                }
                sfxCount = written;
                if (written > 0) {
                    qInfo() << "SFX added:" << written
                            << "batches:" << batches.size();
                }
                if (failed) {
                    sfxNote = written > 0 ? QStringLiteral("部分音效未写入")
                                          : QStringLiteral("音效未写入");
                }
            }
        } else if (sfxNote.isEmpty()) {
            sfxNote = QStringLiteral("音效素材不可用");
        }
    }

    // 自动 BGM：按「先音效、后 BGM」的顺序写入，保证音效轨在 BGM 轨之前。
    // 从素材服务随机取一首，短于成片时循环铺满；音量沿用 v3 的 0.1。
    // 取曲或写轨失败都不阻断草稿，只在「添加字幕」步骤详情里提示。
    QString bgmNote;
    if (m_request.bgm && offsetMs > 0) {
        if (failIfAborted()) {
            return false;
        }
        emitStep(4, PipelineUi::StepStatus::Running, 50,
                 QStringLiteral("正在随机匹配背景音乐"));
        AssetsClient assets(http);
        BgmTrack track;
        QString bgmError;
        if (runWithBackoff(
                [&](QString *attemptError) {
                    return assets.randomBgm(&track, attemptError);
                },
                &bgmError, abortFlag)) {
            if (failIfAborted()) {
                return false;
            }
            // 随机接口返回的链接仅在本次使用；若带 resource_id 再刷新一次，
            // 确保写入草稿的是刚刚通过 AK/SK 获取的新签名地址。
            if (!track.resourceId.isEmpty()) {
                QString freshUrl;
                QString resolveError;
                if (runWithBackoff(
                        [&](QString *attemptError) {
                            return assets.resourceUrl(track.resourceId,
                                                      &freshUrl,
                                                      attemptError);
                        },
                        &resolveError, abortFlag)) {
                    track.url = freshUrl;
                } else {
                    if (failIfAborted()) {
                        return false;
                    }
                    qWarning() << "BGM resource refresh failed:" << resolveError;
                    Telemetry::reportDegraded(
                        QStringLiteral("liveclip"), QStringLiteral("背景音乐地址刷新失败"),
                        QStringLiteral("sourceId=%1; resourceId=%2; error=%3")
                            .arg(m_request.sourceId)
                            .arg(track.resourceId)
                            .arg(resolveError),
                        QString::number(m_request.sourceId),
                        QStringLiteral("packaging"));
                }
            }
            qint64 bgmMs = track.durationMs;
            // 素材服务通常带 duration_ms；缺失时用 ffprobe 兜底探测签名 URL。
            if (bgmMs <= 0 && !FfmpegUtils::mediaDurationMs(track.url, &bgmMs)) {
                bgmMs = 0;
            }
            if (bgmMs > 0) {
                const QVector<CapCutAudioInfo> audios =
                    buildBgmAudioInfos(offsetMs * 1000, bgmMs * 1000, track.url);
                QString audioError;
                if (capcut->addAudios(draft.draftUrl, audios, &audioError,
                                      [&] { return aborted(); })) {
                    qInfo() << "BGM added:" << track.name << bgmMs << "ms, segments:"
                            << audios.size();
                    bgmNote = QStringLiteral("背景音乐「%1」").arg(track.name);
                    if (audios.size() > 1) {
                        bgmNote += QStringLiteral(" · 循环 %1 次").arg(audios.size());
                    }
                } else if (failIfAborted()) {
                    return false;
                } else {
                    qWarning() << "BGM skipped:" << audioError;
                    Telemetry::reportDegraded(
                        QStringLiteral("liveclip"), QStringLiteral("背景音乐写入失败"),
                        QStringLiteral("sourceId=%1; name=%2; error=%3")
                            .arg(m_request.sourceId)
                            .arg(track.name)
                            .arg(audioError),
                        QString::number(m_request.sourceId),
                        QStringLiteral("packaging"));
                    bgmNote = QStringLiteral("背景音乐未写入");
                }
            } else {
                qWarning() << "BGM skipped: cannot determine duration for"
                           << track.name;
                Telemetry::reportDegraded(
                    QStringLiteral("liveclip"), QStringLiteral("背景音乐时长未知"),
                    QStringLiteral("sourceId=%1; name=%2")
                        .arg(m_request.sourceId)
                        .arg(track.name),
                    QString::number(m_request.sourceId),
                    QStringLiteral("packaging"));
                bgmNote = QStringLiteral("背景音乐时长未知");
            }
        } else {
            qWarning() << "Random BGM failed:" << bgmError;
            Telemetry::reportDegraded(
                QStringLiteral("liveclip"), QStringLiteral("背景音乐获取失败"),
                QStringLiteral("sourceId=%1; error=%2")
                    .arg(m_request.sourceId).arg(bgmError),
                QString::number(m_request.sourceId), QStringLiteral("packaging"));
            bgmNote = QStringLiteral("背景音乐未获取");
        }
    }

    // 中英文双字幕：逐条翻译后追加一条英文轨，放在中文字幕下方。
    // 翻译或英文轨写入失败都不阻断草稿生成，只回退为仅中文字幕。
    int englishCount = 0;
    QString englishNote;
    if (m_request.bilingualSubtitles && !captions.isEmpty()) {
        if (failIfAborted()) {
            return false;
        }
        if (!llm) {
            englishNote = QStringLiteral("翻译服务不可用");
        } else {
            QStringList pendingTexts;
            QVector<int> pendingIndices;
            for (int i = 0; i < captionTexts.size(); ++i) {
                if (containsCjkCharacter(captionTexts.at(i))) {
                    pendingIndices.append(i);
                    pendingTexts.append(captionTexts.at(i));
                }
            }
            if (pendingTexts.isEmpty()) {
                englishNote = QStringLiteral("没有需要翻译的中文字幕");
            } else {
                emitStep(4, PipelineUi::StepStatus::Running, 50,
                         QStringLiteral("正在生成 %1 条英文译文")
                             .arg(pendingTexts.size()));
                LlmTranslationRequest translationRequest;
                translationRequest.baseUrl = m_request.gatewayBaseUrl;
                translationRequest.apiKey = m_request.apiKey;
                translationRequest.model = m_request.llmModel;
                translationRequest.texts = pendingTexts;

                QStringList translations;
                QString translationError;
                const auto onTranslateStatus = [&emitStep](const QString &text) {
                    emitStep(4, PipelineUi::StepStatus::Running, 60, text);
                };
                if (!llm->translateCaptions(translationRequest, &translations,
                                            &translationError, onTranslateStatus,
                                            [&] { return aborted(); })) {
                    if (failIfAborted()) {
                        return false;
                    }
                    qWarning() << "Caption translation failed:" << translationError;
                    Telemetry::reportDegraded(
                        QStringLiteral("liveclip"), QStringLiteral("字幕翻译失败"),
                        QStringLiteral("sourceId=%1; error=%2")
                            .arg(m_request.sourceId).arg(translationError),
                        QString::number(m_request.sourceId),
                        QStringLiteral("packaging"));
                    englishNote = QStringLiteral("英文译文生成失败");
                } else {
                    // 不同中文行数需要不同的英文轨位置，而 capcut-mate 每批字幕
                    // 只能共用一套样式，因此按 transform_y 分组分别写入。
                    const CapCutCaptionStyle englishBaseStyle =
                        englishCaptionStyle(captionStyle);
                    QMap<int, QVector<CapCutCaption>> englishGroups;
                    for (int i = 0; i < translations.size(); ++i) {
                        const QString translated = translations.at(i).trimmed();
                        // 漏译、回显中文或原样返回的条目直接跳过，避免英文轨重复中文。
                        if (translated.isEmpty()
                            || containsCjkCharacter(translated)
                            || translated.compare(pendingTexts.at(i),
                                                  Qt::CaseInsensitive) == 0) {
                            continue;
                        }
                        const int chineseIndex = pendingIndices.at(i);
                        const CapCutCaption &chinese = captions.at(chineseIndex);
                        CapCutCaption english;
                        english.startUs = chinese.startUs;
                        english.endUs = chinese.endUs;
                        // 英文跟随中文字幕，不预折行；过长时由剪映自动换行。
                        english.text = translated;

                        const int chineseLines =
                            captions.at(chineseIndex).text.count(QLatin1Char('\n')) + 1;
                        const int transformY = qRound(englishCaptionTransformY(
                            captionStyle, englishBaseStyle.fontSize, chineseLines,
                            canvasHeight));
                        englishGroups[transformY].append(english);
                    }

                    if (englishGroups.isEmpty()) {
                        englishNote = QStringLiteral("未得到有效英文译文");
                    } else {
                        int writtenGroups = 0;
                        int failedGroups = 0;
                        for (auto it = englishGroups.constBegin();
                             it != englishGroups.constEnd(); ++it) {
                            if (failIfAborted()) {
                                return false;
                            }
                            emitStep(4, PipelineUi::StepStatus::Running,
                                     80 + 20 * writtenGroups
                                         / qMax(1, englishGroups.size()),
                                     QStringLiteral("正在写入 %1 条英文译文")
                                         .arg(it.value().size()));
                            CapCutCaptionStyle groupStyle = englishBaseStyle;
                            groupStyle.transformY = it.key();
                            QString englishError;
                            if (capcut->addCaptions(draft.draftUrl, it.value(),
                                                    groupStyle, &englishError,
                                                    [&] { return aborted(); })) {
                                englishCount += it.value().size();
                            } else if (failIfAborted()) {
                                return false;
                            } else {
                                ++failedGroups;
                                qWarning() << "Add English captions failed:"
                                           << englishError;
                                Telemetry::reportDegraded(
                                    QStringLiteral("liveclip"),
                                    QStringLiteral("英文轨写入失败"),
                                    QStringLiteral("sourceId=%1; error=%2")
                                        .arg(m_request.sourceId).arg(englishError),
                                    QString::number(m_request.sourceId),
                                    QStringLiteral("packaging"));
                            }
                            ++writtenGroups;
                        }
                        if (failedGroups > 0) {
                            englishNote =
                                englishCount > 0
                                    ? QStringLiteral("部分英文轨写入失败")
                                    : QStringLiteral("英文轨写入失败");
                        }
                    }
                }
            }
        }
    }

    if (failIfAborted()) {
        return false;
    }
    QString captionDetail;
    if (englishCount > 0) {
        captionDetail = QStringLiteral("%1 条中文字幕 · %2 条英文译文 · %3")
                            .arg(captions.size())
                            .arg(englishCount)
                            .arg(englishNote.isEmpty() ? captionStyle.font
                                                       : englishNote);
    } else if (m_request.bilingualSubtitles && !englishNote.isEmpty()) {
        captionDetail = QStringLiteral("%1 条中文字幕 · %2")
                            .arg(captions.size())
                            .arg(englishNote);
    } else {
        captionDetail = QStringLiteral("%1 条字幕 · %2")
                            .arg(captions.size())
                            .arg(captionStyle.font);
    }
    if (sfxCount > 0) {
        captionDetail += QStringLiteral(" · 音效 %1 处").arg(sfxCount);
    } else if (!sfxNote.isEmpty()) {
        captionDetail += QStringLiteral(" · %1").arg(sfxNote);
    }
    if (!bgmNote.isEmpty()) {
        captionDetail += QStringLiteral(" · ") + bgmNote;
    }
    emitStep(4, PipelineUi::StepStatus::Done, 100, captionDetail);

    // 5. 组装草稿记录；落库与 draftCreated 由服务线程统一完成，避免多个
    //    工作线程共用或并发打开同一数据库连接。临时切片在构建完成后清理。
    ClipDraft record;
    record.sourceId = m_request.sourceId;
    record.taskId = m_request.taskId;
    record.draftId = draft.draftId;
    record.draftUrl = draft.draftUrl;
    record.title = project.title.isEmpty() ? QStringLiteral("直播切片") : project.title;
    record.description = project.description;
    record.tags = project.topics;
    if (record.tags.isEmpty()) {
        record.tags.append(QStringLiteral("直播切片"));
    }
    record.sourceStartMs = project.ranges.first().startMs;
    record.sourceEndMs = project.ranges.last().endMs;
    record.durationMs = offsetMs;
    *draftRecord = record;

    for (const QString &clipPath : clipPaths) {
        QFile::remove(clipPath);
    }
    return true;
}

QString LiveClipService::sourceFingerprint(const QString &inputPath) const
{
    // 文件大小 + 修改时间足以识别“同一个源文件”，避免修改文件后误用旧缓存。
    // 版本号参与指纹：字幕改用词级时间线后，旧缓存里的 utterances 没有 words，
    // 必须让它失效并重新识别一次，否则成片仍会按字符占比分摊时间；
    // asr-v4 补齐说话人字段解析（含 additions.speaker），旧缓存同样失效重识别。
    const QFileInfo info(inputPath);
    const QString cacheVersion = QStringLiteral("asr-v4");
    return QStringLiteral("%1:%2:%3")
        .arg(cacheVersion)
        .arg(info.size())
        .arg(info.lastModified().toMSecsSinceEpoch());
}
