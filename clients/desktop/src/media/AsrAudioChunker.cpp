// 文件作用：流式对齐 PCM 解码与样本级分片实现。
#include "AsrAudioChunker.h"

#include "FfmpegLocator.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QProcess>
#include <QStringList>
#include <QTemporaryFile>
#include <QThread>
#include <QWaitCondition>

#include <algorithm>
#include <cmath>
#include <limits>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

// 16 kHz 下 1ms 恰好是 16 个样本，毫秒与样本可精确互转。
constexpr qint64 kSamplesPerMs = kAsrChunkSampleRate / 1000;
constexpr qint64 kSilenceFrameSamples = 320; // 20ms
constexpr int kMinSilenceFrames = 15;        // 连续 300ms 视为静音
constexpr double kQuietRmsThreshold = 300.0;

void appendLE16(QByteArray &out, quint16 value)
{
    out.append(char(value & 0xff));
    out.append(char((value >> 8) & 0xff));
}

void appendLE32(QByteArray &out, quint32 value)
{
    out.append(char(value & 0xff));
    out.append(char((value >> 8) & 0xff));
    out.append(char((value >> 16) & 0xff));
    out.append(char((value >> 24) & 0xff));
}

QString readTextFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QString();
    }
    const QString text = QString::fromLocal8Bit(file.readAll()).trimmed();
    return text.size() > 800 ? text.right(800) : text;
}

// 在目标切点 ±search 范围内选切点：优先最长连续静音的中点，
// 找不到静音时退化为能量最低的 20ms 帧中点（不要求静音，正确性靠重叠+归属保证）。
qint64 chooseCutSample(const QByteArray &buffer, qint64 bufferStartSample,
                       qint64 ownedStart, qint64 targetSamples, qint64 searchSamples)
{
    const qint64 defaultCut = ownedStart + targetSamples;
    if (searchSamples <= 0 || buffer.size() < 2) {
        return defaultCut;
    }
    const qint64 regionStart =
        qMax(ownedStart + 1, ownedStart + targetSamples - searchSamples);
    const qint64 availableEnd = bufferStartSample + buffer.size() / 2;
    const qint64 regionEnd =
        qMin(ownedStart + targetSamples + searchSamples, availableEnd);
    if (regionEnd <= regionStart) {
        return defaultCut;
    }
    const qint64 frameCount = (regionEnd - regionStart) / kSilenceFrameSamples;
    if (frameCount <= 0) {
        return defaultCut;
    }

    const uchar *base = reinterpret_cast<const uchar *>(buffer.constData());
    const auto frameRms = [&](qint64 frameStartSample) -> double {
        const qint64 byteOffset = (frameStartSample - bufferStartSample) * 2;
        double sum = 0.0;
        for (qint64 i = 0; i < kSilenceFrameSamples; ++i) {
            const qint64 off = byteOffset + i * 2;
            const quint16 lo = base[off];
            const quint16 hi = base[off + 1];
            const int value = static_cast<qint16>(lo | (hi << 8));
            sum += double(value) * double(value);
        }
        return std::sqrt(sum / double(kSilenceFrameSamples));
    };

    int currentRunStart = -1;
    int currentRunLen = 0;
    int bestRunStart = -1;
    int bestRunLen = 0;
    int lowestFrame = 0;
    double lowestRms = std::numeric_limits<double>::infinity();
    for (qint64 frame = 0; frame < frameCount; ++frame) {
        const double rms = frameRms(regionStart + frame * kSilenceFrameSamples);
        if (rms < lowestRms) {
            lowestRms = rms;
            lowestFrame = int(frame);
        }
        if (rms <= kQuietRmsThreshold) {
            if (currentRunStart < 0) {
                currentRunStart = int(frame);
                currentRunLen = 0;
            }
            ++currentRunLen;
            if (currentRunLen > bestRunLen) {
                bestRunLen = currentRunLen;
                bestRunStart = currentRunStart;
            }
        } else {
            currentRunStart = -1;
            currentRunLen = 0;
        }
    }

    qint64 cut = 0;
    if (bestRunStart >= 0 && bestRunLen >= kMinSilenceFrames) {
        const qint64 midFrame = bestRunStart + bestRunLen / 2;
        cut = regionStart + midFrame * kSilenceFrameSamples
            + kSilenceFrameSamples / 2;
    } else {
        cut = regionStart + qint64(lowestFrame) * kSilenceFrameSamples
            + kSilenceFrameSamples / 2;
    }
    return qBound<qint64>(ownedStart + 1, cut, availableEnd);
}

QString ffmpegExecutable()
{
    return FfmpegLocator::ffmpegPath();
}

#ifdef Q_OS_WIN
void hideChildWindow(QProcess *process)
{
    process->setCreateProcessArgumentsModifier(
        [](QProcess::CreateProcessArguments *args) {
            args->flags |= CREATE_NO_WINDOW;
        });
}
#endif

// 在独立线程里持有 ffmpeg 进程并读取 stdout，向主线程提供带背压的 PCM 输出。
//
// 不能把 QProcess 放在执行 ASR 网络请求的同一线程：HttpClient 会跑嵌套事件循环，
// QProcess 的 stdout 通知器会趁机把后续整段音频读入内存，长直播会直接爆内存。
// 独立线程只在主线程消费到空位时才继续读取，管道写满后 ffmpeg 自动阻塞，
// 内存上限只与当前分片大小有关，与总时长无关。
class AsrPcmReaderThread : public QThread
{
public:
    static constexpr qsizetype kMaxPendingBytes = 4 * 1024 * 1024;

    AsrPcmReaderThread(const QString &ffmpegPath, const QStringList &arguments,
                       const QString &logPath)
        : m_ffmpegPath(ffmpegPath)
        , m_arguments(arguments)
        , m_logPath(logPath)
    {
    }

    ~AsrPcmReaderThread() override
    {
        requestStop();
        wait();
    }

    void requestStop()
    {
        QMutexLocker locker(&m_mutex);
        m_stopRequested = true;
        m_spaceReady.wakeAll();
        m_dataReady.wakeAll();
    }

    // 取走当前可用的 PCM 字节；data 为空且 atEnd=true 表示流正常结束。
    // 失败时返回 false 并写入 error。
    bool consume(QByteArray *data, bool *atEnd, QString *error)
    {
        QMutexLocker locker(&m_mutex);
        for (;;) {
            if (m_failed) {
                if (error) {
                    *error = m_error;
                }
                return false;
            }
            if (!m_pending.isEmpty()) {
                *data = m_pending;
                m_pending.clear();
                m_spaceReady.wakeAll();
                *atEnd = false;
                return true;
            }
            if (m_atEnd) {
                data->clear();
                *atEnd = true;
                return true;
            }
            m_dataReady.wait(&m_mutex, 200);
        }
    }

protected:
    void run() override
    {
        QProcess process;
        process.setProgram(m_ffmpegPath);
        process.setArguments(m_arguments);
#ifdef Q_OS_WIN
        hideChildWindow(&process);
#endif
        process.setStandardErrorFile(m_logPath);
        process.start();
        if (!process.waitForStarted(5000)) {
            setFailure(QStringLiteral("无法启动 ffmpeg：%1").arg(process.errorString()));
            return;
        }
        process.closeWriteChannel();

        bool stopRequested = false;
        for (;;) {
            {
                QMutexLocker locker(&m_mutex);
                while (!m_stopRequested
                       && m_pending.size() >= kMaxPendingBytes) {
                    m_spaceReady.wait(&m_mutex);
                }
                stopRequested = m_stopRequested;
            }
            if (stopRequested) {
                break;
            }

            if (process.bytesAvailable() == 0) {
                if (process.state() == QProcess::NotRunning) {
                    break;
                }
                if (!process.waitForReadyRead(100)) {
                    if (process.state() == QProcess::NotRunning) {
                        break;
                    }
                    continue;
                }
            }
            const qint64 available = process.bytesAvailable();
            if (available <= 0) {
                continue;
            }
            qsizetype pendingSize = 0;
            {
                QMutexLocker locker(&m_mutex);
                pendingSize = m_pending.size();
            }
            const qsizetype room = kMaxPendingBytes - pendingSize;
            if (room <= 0) {
                continue;
            }
            const QByteArray data = process.read(qMin<qint64>(available, room));
            if (!data.isEmpty()) {
                QMutexLocker locker(&m_mutex);
                if (!m_stopRequested) {
                    m_pending.append(data);
                    m_dataReady.wakeAll();
                }
            }
        }

        if (process.state() != QProcess::NotRunning) {
            if (stopRequested) {
                process.kill();
                process.waitForFinished(1000);
            } else {
                process.waitForFinished(5000);
            }
        }

        if (stopRequested) {
            QMutexLocker locker(&m_mutex);
            m_atEnd = true;
            m_dataReady.wakeAll();
            return;
        }

        const bool exitOk =
            process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
        if (!exitOk) {
            const QString detail = readTextFile(m_logPath);
            setFailure(detail.isEmpty()
                           ? QStringLiteral("ffmpeg 解码音频失败。")
                           : QStringLiteral("ffmpeg 解码音频失败：%1")
                                 .arg(detail));
            return;
        }
        QMutexLocker locker(&m_mutex);
        m_atEnd = true;
        m_dataReady.wakeAll();
    }

private:
    void setFailure(const QString &message)
    {
        QMutexLocker locker(&m_mutex);
        m_failed = true;
        m_error = message;
        m_atEnd = true;
        m_dataReady.wakeAll();
    }

    QString m_ffmpegPath;
    QStringList m_arguments;
    QString m_logPath;

    QMutex m_mutex;
    QWaitCondition m_dataReady;
    QWaitCondition m_spaceReady;
    QByteArray m_pending;
    QString m_error;
    bool m_stopRequested = false;
    bool m_atEnd = false;
    bool m_failed = false;
};

} // namespace

bool streamAlignedPcmChunks(const QString &inputPath, qint64 durationMs,
                            const AsrAudioChunkOptions &options,
                            const AsrAudioChunkHandler &handler, QString *error)
{
    if (!handler) {
        if (error) {
            *error = QStringLiteral("ASR 分片回调未配置。");
        }
        return false;
    }
    if (durationMs <= 0) {
        if (error) {
            *error = QStringLiteral("无法读取源视频时长，无法对齐字幕时间轴。");
        }
        return false;
    }
    const QFileInfo inputInfo(inputPath);
    if (inputPath.isEmpty() || !inputInfo.exists() || !inputInfo.isFile()) {
        if (error) {
            *error = QStringLiteral("源视频文件不存在：%1").arg(inputPath);
        }
        return false;
    }
    const QString ffmpeg = ffmpegExecutable();
    if (ffmpeg.isEmpty()) {
        if (error) {
            *error = QStringLiteral(
                "未找到 ffmpeg，请重新安装应用或设置 LIVEMIX_FFMPEG_DIR。");
        }
        return false;
    }

    const qint64 totalSamples = durationMs * kSamplesPerMs;
    const qint64 targetSamples =
        qMax<qint64>(1, qMax<qint64>(1, options.targetDurationMs) * kSamplesPerMs);
    const qint64 searchSamples =
        qMax<qint64>(0, options.silenceSearchMs) * kSamplesPerMs;
    const qint64 contextSamples =
        qMax<qint64>(0, options.contextMs) * kSamplesPerMs;
    const qint64 minSplitSamples =
        qMax<qint64>(1, qMax<qint64>(1, options.minSplitDurationMs) * kSamplesPerMs);

    // ffmpeg 的 stderr 重定向到临时文件，避免同步处理分片/网络请求期间
    // stderr 管道写满导致 ffmpeg 阻塞。
    QTemporaryFile logFile(QDir::tempPath()
                           + QStringLiteral("/livemix-asr-XXXXXX.log"));
    if (!logFile.open()) {
        if (error) {
            *error = QStringLiteral("无法创建 ffmpeg 日志文件。");
        }
        return false;
    }
    const QString logPath = logFile.fileName();
    logFile.close();

    const QStringList ffmpegArgs = {
        QStringLiteral("-y"),
        QStringLiteral("-nostdin"),
        QStringLiteral("-hide_banner"),
        QStringLiteral("-loglevel"),
        QStringLiteral("error"),
        QStringLiteral("-i"),
        inputPath,
        QStringLiteral("-map"),
        QStringLiteral("0:a:0"),
        QStringLiteral("-vn"),
        QStringLiteral("-af"),
        QStringLiteral("aresample=async=1:first_pts=0,apad"),
        QStringLiteral("-t"),
        QString::number(double(durationMs) / 1000.0, 'f', 3),
        QStringLiteral("-ac"),
        QStringLiteral("1"),
        QStringLiteral("-ar"),
        QString::number(kAsrChunkSampleRate),
        QStringLiteral("-c:a"),
        QStringLiteral("pcm_s16le"),
        QStringLiteral("-f"),
        QStringLiteral("s16le"),
        QStringLiteral("pipe:1"),
    };

    AsrPcmReaderThread reader(ffmpeg, ffmpegArgs, logPath);
    reader.start();
    struct ReaderGuard
    {
        AsrPcmReaderThread *reader = nullptr;
        ~ReaderGuard()
        {
            if (reader) {
                reader->requestStop();
                reader->wait();
            }
        }
    } readerGuard{&reader};

    QByteArray buffer;
    qint64 bufferStartSample = 0;
    bool streamEnded = false;
    QString internalError;

    const auto bufferEndSample = [&]() -> qint64 {
        return bufferStartSample + buffer.size() / 2;
    };

    const auto appendOutput = [&](const QByteArray &data) {
        if (data.isEmpty() || bufferStartSample >= totalSamples) {
            return;
        }
        const qsizetype maxBytes =
            qsizetype((totalSamples - bufferStartSample) * 2);
        if (buffer.size() >= maxBytes) {
            return;
        }
        const qsizetype allowed = maxBytes - buffer.size();
        if (data.size() > allowed) {
            buffer.append(data.constData(), allowed);
        } else {
            buffer.append(data);
        }
    };

    const auto ensureSamples = [&](qint64 endSample) -> bool {
        const qint64 target = qMin(endSample, totalSamples);
        while (bufferEndSample() < target) {
            if (streamEnded) {
                break;
            }
            QByteArray data;
            bool atEnd = false;
            QString readError;
            if (!reader.consume(&data, &atEnd, &readError)) {
                internalError = readError;
                return false;
            }
            if (!data.isEmpty()) {
                appendOutput(data);
                continue;
            }
            if (atEnd) {
                streamEnded = true;
                break;
            }
        }
        if (bufferEndSample() < target) {
            // 流提前结束（apad 兜底未生效时）按既有语义补尾部静音。
            if (buffer.size() % 2 != 0) {
                buffer.chop(1);
            }
            const qint64 have = bufferEndSample();
            if (have < target) {
                buffer.append(QByteArray(qsizetype((target - have) * 2), '\0'));
            }
        }
        return true;
    };

    std::function<bool(qint64, qint64, int)> emitOwned;
    emitOwned = [&](qint64 ownedStart, qint64 ownedEnd, int depth) -> bool {
        if (ownedEnd <= ownedStart) {
            return true;
        }
        const qint64 audioStart = qMax<qint64>(0, ownedStart - contextSamples);
        const qint64 audioEnd = qMin(totalSamples, ownedEnd + contextSamples);
        if (!ensureSamples(audioEnd)) {
            return false;
        }
        const qint64 byteOffset = (audioStart - bufferStartSample) * 2;
        const qint64 byteLength = (audioEnd - audioStart) * 2;
        if (byteOffset < 0 || byteLength < 0
            || byteOffset + byteLength > buffer.size()) {
            internalError = QStringLiteral("内部错误：ASR 分片缓冲越界。");
            return false;
        }
        const QByteArray pcm = QByteArray::fromRawData(
            buffer.constData() + byteOffset, byteLength);

        AsrAudioSlice slice;
        slice.ownedStartSample = ownedStart;
        slice.ownedEndSample = ownedEnd;
        slice.audioStartSample = audioStart;
        slice.audioEndSample = audioEnd;
        slice.totalSamples = totalSamples;

        QString handlerError;
        const AsrAudioChunkAction action = handler(slice, pcm, &handlerError);
        if (action == AsrAudioChunkAction::Accept) {
            return true;
        }
        if (action == AsrAudioChunkAction::Split) {
            const qint64 ownedLength = ownedEnd - ownedStart;
            if (ownedLength <= minSplitSamples || depth >= 20) {
                internalError = handlerError.isEmpty()
                    ? QStringLiteral("ASR 分片仍被拒识，无法继续拆分。")
                    : handlerError;
                return false;
            }
            const qint64 mid = ownedStart + ownedLength / 2;
            if (!emitOwned(ownedStart, mid, depth + 1)) {
                return false;
            }
            return emitOwned(mid, ownedEnd, depth + 1);
        }
        internalError = handlerError.isEmpty() ? QStringLiteral("ASR 分片处理失败。")
                                               : handlerError;
        return false;
    };

    qint64 ownedStart = 0;
    while (ownedStart < totalSamples) {
        const qint64 remaining = totalSamples - ownedStart;
        qint64 ownedEnd = 0;
        if (remaining <= targetSamples + searchSamples) {
            ownedEnd = totalSamples;
        } else {
            const qint64 probeEnd =
                qMin(totalSamples, ownedStart + targetSamples + searchSamples
                                       + contextSamples);
            if (!ensureSamples(probeEnd)) {
                if (error) {
                    *error = internalError;
                }
                return false;
            }
            ownedEnd = chooseCutSample(buffer, bufferStartSample, ownedStart,
                                       targetSamples, searchSamples);
            if (ownedEnd <= ownedStart) {
                ownedEnd = ownedStart + targetSamples;
            }
            ownedEnd = qMin(ownedEnd, totalSamples);
        }
        if (!emitOwned(ownedStart, ownedEnd, 0)) {
            if (error) {
                *error = internalError;
            }
            return false;
        }
        // 保留下一片需要的左侧上下文，丢弃已经处理完的前缀。
        const qint64 keepStart = qMax<qint64>(0, ownedEnd - contextSamples);
        const qint64 dropSamples = keepStart - bufferStartSample;
        if (dropSamples > 0) {
            const qint64 available = buffer.size() / 2;
            if (dropSamples >= available) {
                bufferStartSample += available;
                buffer.clear();
            } else {
                buffer.remove(0, qsizetype(dropSamples * 2));
                bufferStartSample += dropSamples;
            }
        }
        ownedStart = ownedEnd;
    }
    return true;
}

bool writeAsrChunkWav(const QString &path, const QByteArray &pcm, QString *error)
{
    if (path.trimmed().isEmpty()) {
        if (error) {
            *error = QStringLiteral("WAV 输出路径为空。");
        }
        return false;
    }
    if (pcm.size() % 2 != 0) {
        if (error) {
            *error = QStringLiteral("PCM 样本字节数不是偶数，无法写 WAV。");
        }
        return false;
    }
    const QFileInfo info(path);
    if (!QDir().mkpath(info.absolutePath())) {
        if (error) {
            *error = QStringLiteral("无法创建 WAV 输出目录：%1")
                         .arg(info.absolutePath());
        }
        return false;
    }

    const quint32 dataSize = quint32(pcm.size());
    QByteArray header;
    header.reserve(44);
    header.append("RIFF", 4);
    appendLE32(header, 36u + dataSize);
    header.append("WAVE", 4);
    header.append("fmt ", 4);
    appendLE32(header, 16u);
    appendLE16(header, 1u); // PCM
    appendLE16(header, quint16(kAsrChunkChannels));
    appendLE32(header, quint32(kAsrChunkSampleRate));
    appendLE32(header, quint32(kAsrChunkSampleRate * kAsrChunkChannels * 2));
    appendLE16(header, quint16(kAsrChunkChannels * 2));
    appendLE16(header, 16u);
    header.append("data", 4);
    appendLE32(header, dataSize);
    Q_ASSERT(header.size() == 44);

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) {
            *error = QStringLiteral("无法写入 WAV 文件：%1").arg(file.errorString());
        }
        return false;
    }
    if (file.write(header) != header.size() || file.write(pcm) != pcm.size()
        || !file.flush()) {
        if (error) {
            *error = QStringLiteral("写入 WAV 文件失败：%1").arg(file.errorString());
        }
        file.close();
        QFile::remove(path);
        return false;
    }
    return true;
}
