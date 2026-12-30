// 文件作用：素材合并后台任务实现（ffmpeg 拼接 + 进度解析 + 数据库状态流转）。
#include "MergeService.h"

#include "../core/AppConfig.h"
#include "../core/MediaUtils.h"
#include "../data/MediaRepository.h"
#include "FfmpegLocator.h"
#include "MediaProbe.h"

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>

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

constexpr int kStderrTailLimit = 16 * 1024;
constexpr qint64 kProbeTimeoutMs = 20000;
constexpr int kStartTimeoutMs = 5000;
constexpr int kKillWaitMs = 3000;

QString lastErrorLine(const QString &text)
{
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (int i = lines.size() - 1; i >= 0; --i) {
        const QString line = lines[i].trimmed();
        if (line.isEmpty()) {
            continue;
        }
        return line.size() > 300 ? line.left(300) + QStringLiteral("…") : line;
    }
    return QString();
}

QString resolveFfmpeg(const AppConfig &config, QString *error)
{
    QString ffmpeg = config.recording.ffmpegPath.trimmed();
    if (!ffmpeg.isEmpty()) {
        const QFileInfo info(ffmpeg);
        if (!info.isFile() || !info.isExecutable()) {
            if (error) {
                *error = QStringLiteral("配置中的 ffmpeg 路径无效：%1").arg(ffmpeg);
            }
            return QString();
        }
        ffmpeg = info.absoluteFilePath();
    } else {
        ffmpeg = FfmpegLocator::ffmpegPath();
    }
    if (ffmpeg.isEmpty()) {
        if (error) {
            *error = QStringLiteral(
                "未找到 ffmpeg。请重新安装应用，或设置 LIVEMIX_FFMPEG_DIR 指向包含 ffmpeg 的目录。");
        }
        return QString();
    }
    return ffmpeg;
}

QString buildOutputPath(const AppConfig &config, const QString &title, QString *error)
{
    QString recordingDir = config.storage.recordingDir.trimmed();
    if (recordingDir.isEmpty()) {
        recordingDir = QDir(QStandardPaths::writableLocation(QStandardPaths::MoviesLocation))
                           .filePath(QStringLiteral("LiveMix/Recordings"));
    }
    const QString root = QDir(recordingDir).filePath(QStringLiteral("Merged"));
    if (!QDir().mkpath(root)) {
        if (error) {
            *error = QStringLiteral("无法创建合并输出目录：%1").arg(root);
        }
        return QString();
    }
    QString name = MediaUtils::sanitizeFileComponent(title.trimmed(), 60);
    if (name.isEmpty()) {
        name = QStringLiteral("合并视频");
    }
    const QString stamp =
        QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    const QString base = stamp + QLatin1Char('-') + name;
    QString path = QDir(root).filePath(base + QStringLiteral(".mp4"));
    for (int suffix = 2; QFileInfo::exists(path) && suffix < 1000; ++suffix) {
        path = QDir(root).filePath(base + QLatin1Char('-')
                                   + QString::number(suffix) + QStringLiteral(".mp4"));
    }
    return path;
}

QString escapeConcatPath(const QString &path)
{
    QString escaped = QFileInfo(path).absoluteFilePath();
    escaped.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
    return escaped;
}

bool parseFrameRate(const QString &avgRate, const QString &rawRate, QString *fpsArg,
                    double *fpsValue)
{
    static const QRegularExpression pattern(QStringLiteral("^\\d{1,5}/\\d{1,5}$"));
    const QStringList candidates = {avgRate, rawRate};
    for (const QString &candidate : candidates) {
        const QString text = candidate.trimmed();
        if (!pattern.match(text).hasMatch()) {
            continue;
        }
        const QStringList parts = text.split(QLatin1Char('/'));
        if (parts.size() != 2) {
            continue;
        }
        const double numerator = parts.at(0).toDouble();
        const double denominator = parts.at(1).toDouble();
        if (denominator <= 0.0) {
            continue;
        }
        const double value = numerator / denominator;
        if (value < 1.0 || value > 240.0) {
            continue;
        }
        if (fpsArg) {
            *fpsArg = text;
        }
        if (fpsValue) {
            *fpsValue = value;
        }
        return true;
    }
    if (fpsArg) {
        *fpsArg = QStringLiteral("30/1");
    }
    if (fpsValue) {
        *fpsValue = 30.0;
    }
    return false;
}

int streamInt(const QJsonObject &stream, const QString &key)
{
    const QJsonValue value = stream.value(key);
    if (value.isDouble()) {
        return value.toInt();
    }
    if (value.isString()) {
        return value.toString().toInt();
    }
    return 0;
}

} // namespace

struct MergeService::InputSpec
{
    qint64 sourceId = -1;
    QString title;
    QString path;
    qint64 durationMs = 0;
    int width = 0;
    int height = 0;
    QString fpsArg = QStringLiteral("30/1");
    double fpsValue = 30.0;
    bool hasVideo = false;
    bool hasAudio = false;
    QString videoCodec;
    QString audioCodec;
    int audioSampleRate = 0;
    int audioChannels = 0;
    QString pixelFormat;
};

struct MergeService::Job
{
    qint64 sourceId = -1;
    QString title;
    QString finalPath;
    QString tempPath;
    QString concatListPath;
    QVector<InputSpec> inputs;
    qint64 totalDurationMs = 0;
    bool copyMode = false;
    bool fallbackTried = false;
    bool finalized = false;
    QProcess *process = nullptr;
    QByteArray stdoutBuffer;
    QString stderrTail;
    int lastPercent = -1;
    QString startError;
    qint64 lastProgressEmitMs = 0;
};

MergeService::MergeService(ConfigStore *configStore, MediaRepository *repository,
                           QObject *parent)
    : QObject(parent)
    , m_configStore(configStore)
    , m_repository(repository)
{
}

MergeService::~MergeService()
{
    blockSignals(true);
    shutdown();
}

bool MergeService::hasActiveMerge() const
{
    return m_job != nullptr;
}

bool MergeService::isMerging(qint64 sourceId) const
{
    return m_job && m_job->sourceId == sourceId;
}

MergeService::StartResult MergeService::startMerge(const QVector<qint64> &sourceIds,
                                                   const QString &title)
{
    return launch(sourceIds, title.trimmed(), -1, QString(), false);
}

MergeService::StartResult MergeService::retryMerge(qint64 sourceId)
{
    StartResult result;
    if (!m_repository || !m_repository->isOpen()) {
        result.error = QStringLiteral("本地数据库不可用，无法重试合并。");
        return result;
    }
    if (m_job) {
        result.error = QStringLiteral("已有合并任务正在进行，请等待完成后再试。");
        return result;
    }
    QString error;
    const MediaSource source = m_repository->source(sourceId, &error);
    if (source.id < 0) {
        result.error = error.isEmpty() ? QStringLiteral("未找到合并素材。") : error;
        return result;
    }
    if (!source.isMergeFailed()) {
        result.error = QStringLiteral("只有失败的合并素材可以重试。");
        return result;
    }
    if (source.mergedFrom.size() < 2) {
        result.error = QStringLiteral("合并素材缺少原始素材记录，无法重试。");
        return result;
    }
    if (source.localPath.trimmed().isEmpty()) {
        result.error = QStringLiteral("合并输出路径无效，无法重试。");
        return result;
    }
    return launch(source.mergedFrom, source.title, source.id, source.localPath, true);
}

bool MergeService::cancelMerge(qint64 sourceId)
{
    if (!m_job || m_job->sourceId != sourceId) {
        return false;
    }
    Job *job = m_job;
    m_job = nullptr;
    job->finalized = true;
    cleanupProcess(job);
    removeJobFiles(job);
    QString error;
    if (m_repository) {
        m_repository->discardMergeSource(sourceId, &error);
    }
    const qint64 cancelledId = job->sourceId;
    delete job;
    emit mergeFinished(cancelledId, false, true, QString());
    return true;
}

void MergeService::shutdown()
{
    if (!m_job) {
        return;
    }
    Job *job = m_job;
    m_job = nullptr;
    job->finalized = true;
    cleanupProcess(job);
    removeJobFiles(job);
    delete job;
}

void MergeService::cleanupLeftovers()
{
    if (!m_repository || !m_repository->isOpen()) {
        return;
    }
    const QVector<MediaSource> sources = m_repository->sources();
    for (const MediaSource &source : sources) {
        if (!source.isMerged() || source.localPath.trimmed().isEmpty()) {
            continue;
        }
        if (source.isMergeFailed() || source.isMerging()) {
            QFile::remove(source.localPath + QStringLiteral(".part"));
            QFile::remove(source.localPath + QStringLiteral(".concat.txt"));
        }
    }
}

MergeService::StartResult MergeService::launch(const QVector<qint64> &sourceIds,
                                               const QString &title, qint64 existingSourceId,
                                               const QString &existingOutputPath,
                                               bool restartExisting)
{
    StartResult result;
    if (!m_repository || !m_repository->isOpen()) {
        result.error = QStringLiteral("本地数据库不可用，无法合并素材。");
        return result;
    }
    if (!m_configStore) {
        result.error = QStringLiteral("配置未加载，无法合并素材。");
        return result;
    }
    if (m_job) {
        result.error = QStringLiteral("已有合并任务正在进行，请等待完成后再试。");
        return result;
    }
    if (sourceIds.size() < 2) {
        result.error = QStringLiteral("至少选择 2 段素材进行合并。");
        return result;
    }
    QSet<qint64> uniqueIds;
    for (qint64 id : sourceIds) {
        if (uniqueIds.contains(id)) {
            result.error = QStringLiteral("不能重复选择同一段素材。");
            return result;
        }
        uniqueIds.insert(id);
    }
    const QString mergeTitle = title.trimmed();
    if (mergeTitle.isEmpty()) {
        result.error = QStringLiteral("合并后的视频名称不能为空。");
        return result;
    }

    const AppConfig config = m_configStore->config();
    QString error;
    const QString ffmpeg = resolveFfmpeg(config, &error);
    if (ffmpeg.isEmpty()) {
        result.error = error;
        return result;
    }
    const QString ffprobe = FfmpegLocator::ffprobePath();
    if (ffprobe.isEmpty()) {
        result.error = QStringLiteral(
            "未找到 ffprobe。请重新安装应用，或设置 LIVEMIX_FFMPEG_DIR 指向包含 ffprobe 的目录。");
        return result;
    }

    QVector<InputSpec> inputs;
    if (!collectInputs(sourceIds, &inputs, &error)) {
        result.error = error;
        return result;
    }

    qint64 totalDurationMs = 0;
    for (const InputSpec &input : inputs) {
        totalDurationMs += input.durationMs;
    }
    if (totalDurationMs <= 0) {
        result.error = QStringLiteral("素材总时长无效，无法合并。");
        return result;
    }

    QString outputPath = existingOutputPath.trimmed();
    if (outputPath.isEmpty()) {
        outputPath = buildOutputPath(config, mergeTitle, &error);
        if (outputPath.isEmpty()) {
            result.error = error;
            return result;
        }
    } else {
        if (!QDir().mkpath(QFileInfo(outputPath).absolutePath())) {
            result.error = QStringLiteral("无法创建合并输出目录：%1")
                               .arg(QFileInfo(outputPath).absolutePath());
            return result;
        }
    }

    qint64 sourceId = existingSourceId;
    if (restartExisting) {
        if (!m_repository->restartMergeSource(sourceId, &error)) {
            result.error = error;
            return result;
        }
    } else {
        sourceId = m_repository->createMergeSource(
            mergeTitle, sourceIds, outputPath, QDateTime::currentMSecsSinceEpoch(), &error);
        if (sourceId < 0) {
            result.error = error;
            return result;
        }
    }

    auto *job = new Job;
    job->sourceId = sourceId;
    job->title = mergeTitle;
    job->finalPath = outputPath;
    job->tempPath = outputPath + QStringLiteral(".part");
    job->concatListPath = outputPath + QStringLiteral(".concat.txt");
    job->inputs = inputs;
    job->totalDurationMs = totalDurationMs;
    QFile::remove(job->tempPath);
    QFile::remove(job->concatListPath);

    bool copyMode = true;
    for (const InputSpec &input : inputs) {
        if (input.path.endsWith(QLatin1String(".m3u8"), Qt::CaseInsensitive)) {
            copyMode = false;
            break;
        }
    }
    if (copyMode) {
        const InputSpec &first = inputs.first();
        for (const InputSpec &input : inputs) {
            if (input.videoCodec != first.videoCodec || input.width != first.width
                || input.height != first.height || input.pixelFormat != first.pixelFormat
                || qAbs(input.fpsValue - first.fpsValue) > 0.05
                || input.hasAudio != first.hasAudio
                || (first.hasAudio
                    && (input.audioCodec != first.audioCodec
                        || input.audioSampleRate != first.audioSampleRate
                        || input.audioChannels != first.audioChannels))) {
                copyMode = false;
                break;
            }
        }
    }
    job->copyMode = copyMode;

    m_job = job;
    if (!startProcess(job, copyMode)) {
        const QString startError = job->startError.isEmpty()
            ? QStringLiteral("无法启动合并任务。")
            : job->startError;
        m_job = nullptr;
        removeJobFiles(job);
        delete job;
        if (restartExisting) {
            m_repository->failMergeSource(sourceId, startError, nullptr);
        } else {
            m_repository->discardMergeSource(sourceId, nullptr);
        }
        result.error = startError;
        return result;
    }

    result.ok = true;
    result.sourceId = sourceId;
    return result;
}

bool MergeService::collectInputs(const QVector<qint64> &sourceIds,
                                 QVector<InputSpec> *inputs, QString *error)
{
    QVector<MediaSource> sources;
    sources.reserve(sourceIds.size());
    for (qint64 sourceId : sourceIds) {
        QString sourceError;
        const MediaSource source = m_repository->source(sourceId, &sourceError);
        if (source.id < 0) {
            if (error) {
                *error = QStringLiteral("部分素材已不存在，请刷新后重试。");
            }
            return false;
        }
        if (!source.isReady()) {
            if (error) {
                *error = QStringLiteral("仅已完成的素材可以合并。");
            }
            return false;
        }
        if (source.localPath.trimmed().isEmpty()
            || !QFileInfo::exists(source.localPath)) {
            if (error) {
                *error = QStringLiteral("素材「%1」的文件不存在，无法合并。")
                             .arg(source.title);
            }
            return false;
        }
        sources.append(source);
    }

    for (const MediaSource &source : sources) {
        const ProbeInfo probe = MediaProbe::probe(source.localPath, kProbeTimeoutMs);
        if (!probe.ok) {
            if (error) {
                *error = QStringLiteral("无法读取素材「%1」：%2")
                             .arg(source.title,
                                  probe.error.isEmpty() ? QStringLiteral("探测失败")
                                                        : probe.error);
            }
            return false;
        }
        const QJsonObject root =
            QJsonDocument::fromJson(probe.json.toUtf8()).object();
        const QJsonArray streams = root.value(QStringLiteral("streams")).toArray();
        InputSpec spec;
        spec.sourceId = source.id;
        spec.title = source.title;
        spec.path = source.localPath;
        spec.durationMs = probe.durationMs > 0 ? probe.durationMs : source.durationMs;
        QString avgRate;
        QString rawRate;
        for (const QJsonValue &value : streams) {
            const QJsonObject stream = value.toObject();
            const QString type = stream.value(QStringLiteral("codec_type")).toString();
            if (type == QLatin1String("video") && !spec.hasVideo) {
                const QJsonObject disposition =
                    stream.value(QStringLiteral("disposition")).toObject();
                if (disposition.value(QStringLiteral("attached_pic")).toInt() == 1) {
                    continue;
                }
                spec.width = streamInt(stream, QStringLiteral("width"));
                spec.height = streamInt(stream, QStringLiteral("height"));
                if (spec.width <= 0 || spec.height <= 0) {
                    continue;
                }
                spec.hasVideo = true;
                spec.videoCodec = stream.value(QStringLiteral("codec_name")).toString();
                spec.pixelFormat = stream.value(QStringLiteral("pix_fmt")).toString();
                avgRate = stream.value(QStringLiteral("avg_frame_rate")).toString();
                rawRate = stream.value(QStringLiteral("r_frame_rate")).toString();
            } else if (type == QLatin1String("audio") && !spec.hasAudio) {
                spec.hasAudio = true;
                spec.audioCodec = stream.value(QStringLiteral("codec_name")).toString();
                spec.audioSampleRate = streamInt(stream, QStringLiteral("sample_rate"));
                spec.audioChannels = streamInt(stream, QStringLiteral("channels"));
            }
        }
        if (!spec.hasVideo) {
            if (error) {
                *error = QStringLiteral("素材「%1」不包含视频画面，无法合并。")
                             .arg(source.title);
            }
            return false;
        }
        if (spec.durationMs <= 0) {
            if (error) {
                *error = QStringLiteral("无法读取素材「%1」的时长。").arg(source.title);
            }
            return false;
        }
        parseFrameRate(avgRate, rawRate, &spec.fpsArg, &spec.fpsValue);
        if (inputs) {
            inputs->append(spec);
        }
    }
    return true;
}

bool MergeService::startProcess(Job *job, bool copyMode)
{
    const AppConfig config = m_configStore ? m_configStore->config() : AppConfig();
    QString error;
    const QString ffmpeg = resolveFfmpeg(config, &error);
    if (ffmpeg.isEmpty()) {
        job->startError = error;
        return false;
    }

    QStringList args;
    args << QStringLiteral("-hide_banner") << QStringLiteral("-y")
         << QStringLiteral("-nostdin") << QStringLiteral("-loglevel")
         << QStringLiteral("warning") << QStringLiteral("-progress")
         << QStringLiteral("pipe:1") << QStringLiteral("-nostats");

    if (copyMode) {
        QFile listFile(job->concatListPath);
        if (!listFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            job->startError = QStringLiteral("无法写入合并清单：%1")
                                  .arg(job->concatListPath);
            return false;
        }
        for (const InputSpec &input : job->inputs) {
            listFile.write("file '");
            listFile.write(escapeConcatPath(input.path).toUtf8());
            listFile.write("'\n");
        }
        listFile.close();

        args << QStringLiteral("-f") << QStringLiteral("concat")
             << QStringLiteral("-safe") << QStringLiteral("0")
             << QStringLiteral("-i") << job->concatListPath
             << QStringLiteral("-map") << QStringLiteral("0:v:0")
             << QStringLiteral("-map") << QStringLiteral("0:a:0?")
             << QStringLiteral("-c") << QStringLiteral("copy")
             << QStringLiteral("-movflags") << QStringLiteral("+faststart")
             << QStringLiteral("-f") << QStringLiteral("mp4") << job->tempPath;
    } else {
        const int targetWidth = qMax(2, job->inputs.first().width & ~1);
        const int targetHeight = qMax(2, job->inputs.first().height & ~1);
        const QString fpsArg = job->inputs.first().fpsArg;
        bool anyAudio = false;
        for (const InputSpec &input : job->inputs) {
            if (input.hasAudio) {
                anyAudio = true;
                break;
            }
        }

        QStringList filters;
        for (int i = 0; i < job->inputs.size(); ++i) {
            const InputSpec &input = job->inputs.at(i);
            const QString durationSec =
                QString::number(input.durationMs / 1000.0, 'f', 3);
            filters << QStringLiteral(
                           "[%1:v:0]setpts=PTS-STARTPTS,trim=duration=%2,"
                           "scale=%3:%4:force_original_aspect_ratio=decrease,"
                           "pad=%3:%4:(ow-iw)/2:(oh-ih)/2:black,setsar=1,"
                           "fps=%5,format=yuv420p[v%1]")
                           .arg(i)
                           .arg(durationSec)
                           .arg(targetWidth)
                           .arg(targetHeight)
                           .arg(fpsArg);
            if (anyAudio) {
                if (input.hasAudio) {
                    filters << QStringLiteral(
                                   "[%1:a:0]asetpts=PTS-STARTPTS,aresample=48000,"
                                   "aformat=sample_fmts=fltp:sample_rates=48000:"
                                   "channel_layouts=stereo,apad,atrim=duration=%2[a%1]")
                                   .arg(i)
                                   .arg(durationSec);
                } else {
                    filters << QStringLiteral(
                                   "anullsrc=channel_layout=stereo:sample_rate=48000,"
                                   "atrim=duration=%1,asetpts=PTS-STARTPTS[a%2]")
                                   .arg(durationSec)
                                   .arg(i);
                }
            }
        }
        QString concatInputs;
        for (int i = 0; i < job->inputs.size(); ++i) {
            concatInputs += QStringLiteral("[v%1]").arg(i);
            if (anyAudio) {
                concatInputs += QStringLiteral("[a%1]").arg(i);
            }
        }
        if (anyAudio) {
            filters << QStringLiteral("%1concat=n=%2:v=1:a=1[v][a]")
                           .arg(concatInputs)
                           .arg(job->inputs.size());
        } else {
            filters << QStringLiteral("%1concat=n=%2:v=1:a=0[v]")
                           .arg(concatInputs)
                           .arg(job->inputs.size());
        }

        for (const InputSpec &input : job->inputs) {
            args << QStringLiteral("-i") << input.path;
        }
        args << QStringLiteral("-filter_complex") << filters.join(QLatin1Char(';'))
             << QStringLiteral("-map") << QStringLiteral("[v]");
        if (anyAudio) {
            args << QStringLiteral("-map") << QStringLiteral("[a]");
        }
        args << QStringLiteral("-c:v") << QStringLiteral("libx264")
             << QStringLiteral("-preset") << QStringLiteral("veryfast")
             << QStringLiteral("-crf") << QStringLiteral("20")
             << QStringLiteral("-pix_fmt") << QStringLiteral("yuv420p");
        if (anyAudio) {
            args << QStringLiteral("-c:a") << QStringLiteral("aac")
                 << QStringLiteral("-b:a") << QStringLiteral("192k")
                 << QStringLiteral("-ar") << QStringLiteral("48000")
                 << QStringLiteral("-ac") << QStringLiteral("2");
        }
        args << QStringLiteral("-movflags") << QStringLiteral("+faststart")
             << QStringLiteral("-f") << QStringLiteral("mp4") << job->tempPath;
    }

    auto *process = new QProcess(this);
    process->setProgram(ffmpeg);
    process->setArguments(args);
    process->setProcessChannelMode(QProcess::SeparateChannels);
#ifdef Q_OS_WIN
    process->setCreateProcessArgumentsModifier(
        [](QProcess::CreateProcessArguments *arguments) {
            arguments->flags |= CREATE_NO_WINDOW;
        });
#endif
    process->start();
    if (!process->waitForStarted(kStartTimeoutMs)) {
        job->startError = QStringLiteral("无法启动 ffmpeg：%1").arg(process->errorString());
        process->deleteLater();
        return false;
    }
    job->process = process;
    job->stdoutBuffer.clear();
    job->stderrTail.clear();
    job->lastPercent = -1;
    job->lastProgressEmitMs = 0;

    connect(process, &QProcess::readyReadStandardOutput, this,
            [this, job] { handleStdout(job); });
    connect(process, &QProcess::readyReadStandardError, this,
            [this, job] { handleStderr(job); });
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, job](int exitCode, QProcess::ExitStatus exitStatus) {
                handleFinished(job, exitCode, exitStatus);
            });
    connect(process, &QProcess::errorOccurred, this,
            [this, job](QProcess::ProcessError processError) {
                if (processError != QProcess::FailedToStart) {
                    return;
                }
                if (!job->finalized) {
                    failJob(job, QStringLiteral("无法启动 ffmpeg 进程。"));
                }
            });
    return true;
}

void MergeService::handleStdout(Job *job)
{
    if (!job || !job->process || job != m_job) {
        return;
    }
    job->stdoutBuffer.append(job->process->readAllStandardOutput());
    int newline = -1;
    while ((newline = job->stdoutBuffer.indexOf('\n')) >= 0) {
        QByteArray line = job->stdoutBuffer.left(newline).trimmed();
        job->stdoutBuffer.remove(0, newline + 1);
        if (line.isEmpty()) {
            continue;
        }
        const int equals = line.indexOf('=');
        if (equals <= 0) {
            continue;
        }
        const QByteArray key = line.left(equals);
        const QByteArray value = line.mid(equals + 1);
        if (key == "out_time_us" || key == "out_time_ms") {
            bool ok = false;
            const qint64 microseconds = value.toLongLong(&ok);
            if (!ok || microseconds < 0) {
                continue;
            }
            const qint64 outMs = microseconds / 1000;
            int percent = 0;
            if (job->totalDurationMs > 0) {
                const qint64 bounded = qMin<qint64>(
                    qint64(99), qMax<qint64>(qint64(0),
                                             outMs * 100 / job->totalDurationMs));
                percent = static_cast<int>(bounded);
            }
            if (percent != job->lastPercent) {
                job->lastPercent = percent;
                emit mergeProgress(job->sourceId, percent);
            }
        } else if (key == "progress") {
            if (job->lastPercent > 0) {
                emit mergeProgress(job->sourceId, job->lastPercent);
            }
        }
    }
}

void MergeService::handleStderr(Job *job)
{
    if (!job || !job->process || job != m_job) {
        return;
    }
    const QByteArray payload = job->process->readAllStandardError();
    if (payload.isEmpty()) {
        return;
    }
    job->stderrTail.append(QString::fromLocal8Bit(payload));
    if (job->stderrTail.size() > kStderrTailLimit) {
        job->stderrTail = job->stderrTail.right(kStderrTailLimit);
    }
}

void MergeService::handleFinished(Job *job, int exitCode, QProcess::ExitStatus exitStatus)
{
    if (!job || job != m_job || job->finalized) {
        return;
    }
    handleStdout(job);
    handleStderr(job);

    const QFileInfo tempInfo(job->tempPath);
    const bool tempValid = tempInfo.isFile() && tempInfo.size() > 0;
    const bool processOk =
        exitStatus == QProcess::NormalExit && exitCode == 0 && tempValid;

    if (processOk) {
        const ProbeInfo outProbe = MediaProbe::probe(job->tempPath, kProbeTimeoutMs);
        if (outProbe.ok && outProbe.durationMs > 0) {
            const QString finalPath = job->finalPath;
            if (!QDir().mkpath(QFileInfo(finalPath).absolutePath())) {
                failJob(job, QStringLiteral("无法创建合并输出目录。"));
                return;
            }
            QFile::remove(finalPath);
            if (QFile::rename(job->tempPath, finalPath)) {
                QString dbError;
                if (m_repository->finishMergeSource(
                        job->sourceId, outProbe.durationMs, QFileInfo(finalPath).size(),
                        outProbe.json, &dbError)) {
                    finishSuccess(job, finalPath, outProbe.durationMs,
                                  QFileInfo(finalPath).size(), outProbe.json);
                    return;
                }
                QFile::remove(finalPath);
                failJob(job, dbError.isEmpty()
                                   ? QStringLiteral("保存合并结果失败。")
                                   : dbError);
                return;
            }
            // 改名失败与 ffmpeg 输出损坏同样按失败处理（copy 模式会先回退重编码）。
            qWarning() << "[merge] failed to promote temp file:" << job->tempPath
                       << "->" << finalPath;
        }
        // 输出不可用时，copy 模式先回退重编码；重编码失败再标记失败。
    }

    if (job->copyMode && !job->fallbackTried) {
        cleanupProcess(job);
        QFile::remove(job->tempPath);
        QFile::remove(job->concatListPath);
        job->fallbackTried = true;
        job->copyMode = false;
        if (!startProcess(job, false)) {
            failJob(job, job->startError.isEmpty()
                             ? QStringLiteral("无法启动合并任务。")
                             : job->startError);
        }
        return;
    }

    QString message;
    if (exitStatus != QProcess::NormalExit) {
        message = QStringLiteral("ffmpeg 异常退出。");
    } else if (exitCode != 0) {
        message = lastErrorLine(job->stderrTail);
        if (message.isEmpty()) {
            message = QStringLiteral("ffmpeg 返回错误（退出码 %1）。").arg(exitCode);
        }
    } else if (!tempValid) {
        message = QStringLiteral("合并未生成有效视频文件。");
    } else {
        message = QStringLiteral("合并后的视频校验失败。");
    }
    failJob(job, message);
}

void MergeService::finishSuccess(Job *job, const QString &, qint64, qint64,
                                 const QString &)
{
    if (!job || job->finalized) {
        return;
    }
    job->finalized = true;
    const qint64 sourceId = job->sourceId;
    cleanupProcess(job);
    QFile::remove(job->concatListPath);
    if (m_job == job) {
        m_job = nullptr;
    }
    delete job;
    emit mergeProgress(sourceId, 100);
    emit mergeFinished(sourceId, true, false, QString());
}

void MergeService::failJob(Job *job, const QString &message)
{
    if (!job || job->finalized) {
        return;
    }
    job->finalized = true;
    const qint64 sourceId = job->sourceId;
    const QString trimmedMessage =
        message.size() > 300 ? message.left(300) + QStringLiteral("…") : message;
    cleanupProcess(job);
    removeJobFiles(job);
    if (m_job == job) {
        m_job = nullptr;
    }
    if (m_repository) {
        m_repository->failMergeSource(sourceId, trimmedMessage, nullptr);
    }
    delete job;
    emit mergeFinished(sourceId, false, false, trimmedMessage);
}

void MergeService::cleanupProcess(Job *job)
{
    if (!job || !job->process) {
        return;
    }
    QProcess *process = job->process;
    job->process = nullptr;
    process->disconnect(this);
    if (process->state() != QProcess::NotRunning) {
        process->kill();
        process->waitForFinished(kKillWaitMs);
    }
    process->deleteLater();
}

void MergeService::removeJobFiles(const Job *job)
{
    if (!job) {
        return;
    }
    if (!job->tempPath.isEmpty()) {
        QFile::remove(job->tempPath);
    }
    if (!job->concatListPath.isEmpty()) {
        QFile::remove(job->concatListPath);
    }
}
