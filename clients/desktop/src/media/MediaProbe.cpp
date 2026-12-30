#include "MediaProbe.h"

#include "FfmpegLocator.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QProcess>
#include <QStringList>
#include <QTimer>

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

QString trimmedError(const QString &text)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        return QStringLiteral("ffprobe 执行失败。");
    }
    return trimmed.size() > 600 ? trimmed.left(600) + QStringLiteral("…") : trimmed;
}

qint64 packetCountValue(const QJsonObject &stream, bool *ok)
{
    const QJsonValue value = stream.value(QStringLiteral("nb_read_packets"));
    if (value.isString()) {
        return value.toString().toLongLong(ok);
    }
    if (value.isDouble()) {
        if (ok) {
            *ok = true;
        }
        return static_cast<qint64>(value.toDouble());
    }
    if (ok) {
        *ok = false;
    }
    return 0;
}

void configureNoWindow(QProcess &process)
{
#ifdef Q_OS_WIN
    process.setCreateProcessArgumentsModifier(
        [](QProcess::CreateProcessArguments *arguments) {
            arguments->flags |= CREATE_NO_WINDOW;
        });
#else
    Q_UNUSED(process);
#endif
}

QStringList probeArguments(const QString &filePath)
{
    return {QStringLiteral("-v"), QStringLiteral("error"),
            QStringLiteral("-print_format"), QStringLiteral("json"),
            QStringLiteral("-show_format"), QStringLiteral("-show_streams"),
            filePath};
}

ProbeInfo parseProbeOutput(const QString &filePath, const QByteArray &payload)
{
    ProbeInfo result;

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(payload, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        result.error = QStringLiteral("无法解析 ffprobe 输出：%1").arg(parseError.errorString());
        return result;
    }

    const QJsonObject root = document.object();
    const QJsonObject format = root.value(QStringLiteral("format")).toObject();
    if (format.isEmpty()) {
        result.error = QStringLiteral("无法识别媒体格式。");
        return result;
    }

    // Local imports are video-only. Accept a container when it has at least
    // one real video stream; cover art is reported as attached_pic and ignored.
    bool hasVideoStream = false;
    const QJsonArray streams = root.value(QStringLiteral("streams")).toArray();
    for (const QJsonValue &value : streams) {
        const QJsonObject stream = value.toObject();
        if (stream.value(QStringLiteral("codec_type")).toString()
            != QLatin1String("video")) {
            continue;
        }
        const QJsonObject disposition =
            stream.value(QStringLiteral("disposition")).toObject();
        if (disposition.value(QStringLiteral("attached_pic")).toInt() == 1) {
            continue;
        }
        hasVideoStream = true;
        break;
    }
    if (!hasVideoStream) {
        result.error = QStringLiteral("文件中没有视频流，仅支持视频文件。");
        return result;
    }

    bool durationOk = false;
    double durationSeconds = 0.0;
    const QJsonValue durationValue = format.value(QStringLiteral("duration"));
    if (durationValue.isString()) {
        durationSeconds = durationValue.toString().toDouble(&durationOk);
    } else if (durationValue.isDouble()) {
        durationSeconds = durationValue.toDouble();
        durationOk = true;
    }
    if (durationOk && durationSeconds > 0.0) {
        result.durationMs = static_cast<qint64>(durationSeconds * 1000.0 + 0.5);
    }
    result.sizeBytes = QFileInfo(filePath).size();
    result.json = QString::fromUtf8(payload);
    result.ok = true;
    return result;
}

} // namespace

ProbeInfo MediaProbe::probe(const QString &filePath, int timeoutMs)
{
    ProbeInfo result;

    const QFileInfo fileInfo(filePath);
    if (!fileInfo.exists() || !fileInfo.isFile()) {
        result.error = QStringLiteral("文件不存在：%1").arg(filePath);
        return result;
    }

    const QString ffprobe = FfmpegLocator::ffprobePath();
    if (ffprobe.isEmpty()) {
        result.error = QStringLiteral(
            "未找到 ffprobe。请重新安装应用，或设置 LIVEMIX_FFMPEG_DIR 指向包含 ffprobe 的目录。");
        return result;
    }

    QProcess process;
    process.setProgram(ffprobe);
    process.setArguments(probeArguments(filePath));
    configureNoWindow(process);
    process.start();
    if (!process.waitForStarted(3000)) {
        result.error = QStringLiteral("无法启动 ffprobe：%1").arg(process.errorString());
        return result;
    }
    if (!process.waitForFinished(timeoutMs)) {
        process.kill();
        process.waitForFinished(1000);
        result.error = QStringLiteral("读取媒体信息超时。");
        return result;
    }

    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        result.error = trimmedError(QString::fromLocal8Bit(process.readAllStandardError()));
        return result;
    }

    return parseProbeOutput(filePath, process.readAllStandardOutput());
}

MediaProbe::ProbeTask::ProbeTask(const QString &filePath, int timeoutMs,
                                 Callback onFinished, QObject *parent)
    : QObject(parent)
    , m_filePath(filePath)
    , m_timeoutMs(timeoutMs)
    , m_onFinished(std::move(onFinished))
{
}

MediaProbe::ProbeTask::~ProbeTask()
{
    cancel();
}

void MediaProbe::ProbeTask::start()
{
    if (m_started || m_done) {
        return;
    }
    m_started = true;

    const QFileInfo fileInfo(m_filePath);
    if (!fileInfo.exists() || !fileInfo.isFile()) {
        ProbeInfo result;
        result.error = QStringLiteral("文件不存在：%1").arg(m_filePath);
        QTimer::singleShot(0, this, [this, result] { finish(result); });
        return;
    }

    const QString ffprobe = FfmpegLocator::ffprobePath();
    if (ffprobe.isEmpty()) {
        ProbeInfo result;
        result.error = QStringLiteral(
            "未找到 ffprobe。请重新安装应用，或设置 LIVEMIX_FFMPEG_DIR 指向包含 ffprobe 的目录。");
        QTimer::singleShot(0, this, [this, result] { finish(result); });
        return;
    }

    auto *process = new QProcess(this);
    m_process = process;
    process->setProgram(ffprobe);
    process->setArguments(probeArguments(m_filePath));
    configureNoWindow(*process);

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    connect(m_timer, &QTimer::timeout, this, [this] {
        if (m_done) {
            return;
        }
        ProbeInfo result;
        result.error = QStringLiteral("读取媒体信息超时。");
        if (m_process) {
            QProcess *process = m_process;
            m_process = nullptr;
            process->disconnect(this);
            if (process->state() != QProcess::NotRunning) {
                process->kill();
                process->waitForFinished(1000);
            }
            process->deleteLater();
        }
        finish(result);
    });

    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process](int exitCode, QProcess::ExitStatus status) {
                if (m_done) {
                    return;
                }
                if (m_timer) {
                    m_timer->stop();
                }
                ProbeInfo result;
                if (status != QProcess::NormalExit || exitCode != 0) {
                    result.error = trimmedError(
                        QString::fromLocal8Bit(process->readAllStandardError()));
                } else {
                    result = parseProbeOutput(m_filePath,
                                              process->readAllStandardOutput());
                }
                if (m_process == process) {
                    m_process = nullptr;
                }
                process->deleteLater();
                finish(result);
            });

    connect(process, &QProcess::errorOccurred, this,
            [this, process](QProcess::ProcessError error) {
                if (error != QProcess::FailedToStart || m_done) {
                    return;
                }
                if (m_timer) {
                    m_timer->stop();
                }
                ProbeInfo result;
                result.error =
                    QStringLiteral("无法启动 ffprobe：%1").arg(process->errorString());
                if (m_process == process) {
                    m_process = nullptr;
                }
                process->deleteLater();
                finish(result);
            });

    m_timer->start(qMax(1, m_timeoutMs));
    process->start();
}

void MediaProbe::ProbeTask::cancel()
{
    m_done = true;
    if (m_timer) {
        m_timer->stop();
        m_timer->deleteLater();
        m_timer = nullptr;
    }
    if (m_process) {
        QProcess *process = m_process;
        m_process = nullptr;
        process->disconnect(this);
        if (process->state() != QProcess::NotRunning) {
            process->kill();
            process->waitForFinished(500);
        }
        process->deleteLater();
    }
}

void MediaProbe::ProbeTask::finish(const ProbeInfo &result)
{
    if (m_done) {
        return;
    }
    m_done = true;
    if (m_timer) {
        m_timer->stop();
        m_timer->deleteLater();
        m_timer = nullptr;
    }
    deleteLater();
    Callback callback = std::move(m_onFinished);
    m_onFinished = nullptr;
    if (callback) {
        callback(result);
    }
}

MediaProbe::PacketCounts MediaProbe::packetCounts(const QString &filePath, int timeoutMs)
{
    PacketCounts result;

    const QFileInfo fileInfo(filePath);
    if (!fileInfo.exists() || !fileInfo.isFile()) {
        return result;
    }

    const QString ffprobe = FfmpegLocator::ffprobePath();
    if (ffprobe.isEmpty()) {
        return result;
    }

    QProcess process;
    process.setProgram(ffprobe);
    process.setArguments({QStringLiteral("-v"), QStringLiteral("error"),
                          QStringLiteral("-count_packets"),
                          QStringLiteral("-show_entries"),
                          QStringLiteral("stream=codec_type,nb_read_packets"),
                          QStringLiteral("-of"), QStringLiteral("json"),
                          filePath});
#ifdef Q_OS_WIN
    process.setCreateProcessArgumentsModifier(
        [](QProcess::CreateProcessArguments *arguments) {
            arguments->flags |= CREATE_NO_WINDOW;
        });
#endif
    process.start();
    if (!process.waitForStarted(5000)) {
        return result;
    }
    if (!process.waitForFinished(timeoutMs)) {
        process.kill();
        process.waitForFinished(1000);
        return result;
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        return result;
    }

    const QByteArray payload = process.readAllStandardOutput();
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(payload, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return result;
    }

    const QJsonArray streams = document.object().value(QStringLiteral("streams")).toArray();
    bool foundVideo = false;
    bool foundAudio = false;
    for (const QJsonValue &value : streams) {
        const QJsonObject stream = value.toObject();
        const QString codecType = stream.value(QStringLiteral("codec_type")).toString();
        if (codecType == QLatin1String("video") && !foundVideo) {
            const QJsonObject disposition =
                stream.value(QStringLiteral("disposition")).toObject();
            if (disposition.value(QStringLiteral("attached_pic")).toInt() == 1) {
                continue;
            }
            bool ok = false;
            const qint64 count = packetCountValue(stream, &ok);
            if (!ok || count <= 0) {
                return result;
            }
            result.video = count;
            foundVideo = true;
        } else if (codecType == QLatin1String("audio") && !foundAudio) {
            bool ok = false;
            const qint64 count = packetCountValue(stream, &ok);
            if (!ok || count < 0) {
                return result;
            }
            result.audio = count;
            foundAudio = true;
        }
    }
    if (!foundVideo) {
        return result;
    }
    result.ok = true;
    return result;
}
