// 文件作用：智能口播流水线实现。
// 先执行剪口气（删除语气词与超过 0.5 秒的静音，参考直播切片的区间裁剪
// 方式），再按「理解 → 生成 → 合成」串起 ASR、DeepSeek 语义/素材/镜头
// 分析、字幕与音频系统、capcut-mate 落轨与云渲染。
// 与直播切片服务没有任何调用关系。

#include "OralPipelineService.h"

#include "../api/HttpClient.h"
#include "../core/MediaUtils.h"
#include "../media/AudioDenoiser.h"
#include "../media/FfmpegLocator.h"
#include "../media/FfmpegUtils.h"
#include "../services/TelemetryService.h"
#include "OralAdmissionsTemplate.h"
#include "OralAsrClient.h"
#include "OralAudioAssetsClient.h"
#include "OralCapCutClient.h"
#include "OralCoverClient.h"
#include "OralCoverPrompts.h"
#include "OralEditPlanBuilder.h"
#include "OralLlmClient.h"
#include "OralMediaUtils.h"
#include "OralSfxCatalog.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QImage>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSaveFile>
#include <QThread>
#include <QUrl>
#include <QtMath>

#include <algorithm>
#include <string>

namespace {

constexpr int kStageCount = 4;
constexpr double kSfxVolume = 0.1;
constexpr double kBgmVolume = 0.12;
constexpr int kMaxSfxCount = 8;
constexpr qint64 kRenderPollMs = 4000;
constexpr qint64 kRenderTimeoutMs = 30 * 60 * 1000;
// 产品指定的封面时间线：[0, 10000] 微秒；领域结构统一用毫秒。
constexpr qint64 kCoverEndMs = 10;

QString sha1Hex(const QString &text)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha1)
            .toHex());
}

// 指纹绑定文件路径、大小与修改时间；源文件或任一素材变化都会让缓存失效。
QString fileFingerprint(const QString &path)
{
    const QFileInfo info(path);
    if (!info.exists()) {
        return path + QStringLiteral("|missing");
    }
    return QStringLiteral("%1|%2|%3")
        .arg(info.absoluteFilePath())
        .arg(info.size())
        .arg(info.lastModified().toMSecsSinceEpoch());
}

// 以视频时长为准裁剪 ASR 时间线，避免尾部静音/容器差异导致字幕越过片尾。
// 返回 false 表示裁剪后没有可用语句。
bool clampSpeechToDuration(Oral::SpeechAnalysis *speech, qint64 durationMs)
{
    if (!speech || durationMs <= 0) {
        return false;
    }
    speech->durationMs = durationMs;
    QVector<Oral::Utterance> clamped;
    for (Oral::Utterance utterance : speech->utterances) {
        if (utterance.startMs >= durationMs) {
            continue;
        }
        utterance.endMs = qMin(utterance.endMs, durationMs);
        if (utterance.endMs <= utterance.startMs) {
            continue;
        }
        for (Oral::Word &word : utterance.words) {
            word.startMs = qMin(word.startMs, utterance.endMs);
            word.endMs = qMin(word.endMs, utterance.endMs);
        }
        clamped.append(utterance);
    }
    if (clamped.isEmpty()) {
        return false;
    }
    speech->utterances = clamped;
    return true;
}

Oral::SubtitlePreset presetFromStudio(StudioData::OralSubtitleStyle style)
{
    switch (style) {
    case StudioData::OralSubtitleStyle::Keyword:
        return Oral::SubtitlePreset::Keyword;
    case StudioData::OralSubtitleStyle::Big:
        return Oral::SubtitlePreset::Big;
    case StudioData::OralSubtitleStyle::Minimal:
        break;
    }
    return Oral::SubtitlePreset::Minimal;
}

QString subtitlePresetName(Oral::SubtitlePreset preset)
{
    switch (preset) {
    case Oral::SubtitlePreset::Keyword:
        return QStringLiteral("智能关键词");
    case Oral::SubtitlePreset::Big:
        return QStringLiteral("大字强调");
    case Oral::SubtitlePreset::Minimal:
        return QStringLiteral("极简白字");
    }
    return QStringLiteral("智能关键词");
}

// 成片名取自语义标题前 12 字，与结果页「项目名 · 智能口播」保持一致。
QString projectNameFor(const Oral::EditPlan &plan)
{
    QString title = plan.semantics.title.trimmed();
    if (title.isEmpty() && !plan.sourceName.trimmed().isEmpty()) {
        title = QFileInfo(plan.sourceName).completeBaseName();
    }
    if (title.isEmpty()) {
        const QString fallbackPath = plan.originalSourcePath.isEmpty()
            ? plan.sourcePath
            : plan.originalSourcePath;
        title = QFileInfo(fallbackPath).completeBaseName();
    }
    title = title.left(12);
    if (title.isEmpty()) {
        title = QStringLiteral("口播成片");
    }
    return title + QStringLiteral(" · 智能口播");
}

// 与 OralPage 的 fileName 规则一致：把「 · 」替换成下划线，方便文件系统使用。
QString safeFileNameFor(const Oral::EditPlan &plan)
{
    QString fileName = projectNameFor(plan);
    fileName.replace(QStringLiteral(" · "), QStringLiteral("_"));
    fileName = MediaUtils::sanitizeFileComponent(fileName, 48);
    if (fileName.isEmpty()) {
        fileName = QStringLiteral("口播成片");
    }
    return fileName;
}

// 第一步的输入：把口播全文与画幅等补充信息交给提示词 1。
QString coverOralContentFor(const Oral::EditPlan &plan)
{
    QString text = plan.speech.text.trimmed();
    if (text.isEmpty()) {
        QStringList utterances;
        for (const Oral::Utterance &utterance : plan.speech.utterances) {
            const QString line = utterance.text.trimmed();
            if (!line.isEmpty()) {
                utterances.append(line);
            }
        }
        text = utterances.join(QLatin1Char('\n'));
    }
    if (text.size() > 4000) {
        text = text.left(4000) + QStringLiteral("…");
    }

    QStringList lines;
    lines.append(QStringLiteral("口播文案："));
    lines.append(text);
    lines.append(QString());
    lines.append(QStringLiteral("可选补充："));
    lines.append(QStringLiteral("画幅：%1").arg(plan.canvas.ratio));
    if (!plan.semantics.title.trimmed().isEmpty()) {
        lines.append(QStringLiteral("视频标题：")
                     + plan.semantics.title.trimmed());
    }
    lines.append(QStringLiteral(
        "首帧图将在第二步作为图生图参考图提供；请严格按“以参考图人物为主体”"
        "的约束撰写提示词2。"));
    return lines.join(QLatin1Char('\n'));
}

// 提示词 1 调用失败时的本地兜底：至少保证封面仍能生成。
QString fallbackCoverPromptFor(const Oral::EditPlan &plan)
{
    QString title = plan.semantics.title.trimmed();
    if (title.isEmpty()) {
        title = plan.subtitles.titleText.trimmed();
    }
    if (title.isEmpty() && !plan.sourceName.trimmed().isEmpty()) {
        title = QFileInfo(plan.sourceName).completeBaseName();
    }
    if (title.isEmpty()) {
        const QString fallbackPath = plan.originalSourcePath.isEmpty()
            ? plan.sourcePath
            : plan.originalSourcePath;
        title = QFileInfo(fallbackPath).completeBaseName();
    }
    title = title.simplified();
    if (title.size() > 14) {
        title = title.left(14);
    }

    QStringList points;
    for (const Oral::SemanticSegment &segment : plan.semantics.segments) {
        const QString point = segment.title.trimmed();
        if (!point.isEmpty() && !points.contains(point)) {
            points.append(point);
        }
        if (points.size() >= 3) {
            break;
        }
    }
    QString core = points.join(QStringLiteral("、"));
    if (core.isEmpty()) {
        core = plan.semantics.description.trimmed();
    }
    if (core.size() > 60) {
        core = core.left(60);
    }

    QStringList keywords;
    for (const QString &keyword : plan.semantics.keywords) {
        const QString clean = keyword.trimmed();
        if (!clean.isEmpty() && !keywords.contains(clean)) {
            keywords.append(clean);
        }
        if (keywords.size() >= 6) {
            break;
        }
    }

    const QString orientation = plan.canvas.width >= plan.canvas.height
        ? QStringLiteral("横版 16:9")
        : QStringLiteral("竖版 9:16");
    QStringList lines;
    lines.append(QStringLiteral("以参考图中的真人为海报主体，保留人物的外貌、发型、"
                                "服装与所处场景，生成一张")
                 + orientation + QStringLiteral("的短视频封面海报。"));
    if (!title.isEmpty()) {
        lines.append(QStringLiteral("视频主题：") + title
                     + QStringLiteral("。"));
    }
    if (!core.isEmpty()) {
        lines.append(QStringLiteral("内容要点：") + core
                     + QStringLiteral("。"));
    }
    if (!keywords.isEmpty()) {
        lines.append(QStringLiteral("关键词：")
                     + keywords.join(QStringLiteral("、"))
                     + QStringLiteral("。"));
    }
    lines.append(QStringLiteral("画面要求：真实摄影质感，主体清晰突出，半身或近景"
                                "构图，背景干净并适度虚化，光线通透有层次，色调"
                                "与参考图协调，具有吸引点击的视觉冲击力。"));
    if (title.isEmpty()) {
        lines.append(QStringLiteral("文字要求：画面中不要出现任何文字、水印、"
                                    "Logo、二维码、拼贴或多分格。"));
    } else {
        lines.append(QStringLiteral("文字要求：只排入一行清晰醒目的主标题「")
                     + title
                     + QStringLiteral("」，字体现代、排版简洁；不要出现其他文字、"
                                      "水印、Logo、二维码、拼贴或多分格。"));
    }
    return lines.join(QLatin1Char('\n'));
}

// BGM 短于成片时按整首长度循环铺满。
QVector<Oral::AudioCue> buildBgmSegments(const Oral::AudioCue &bgm,
                                         qint64 durationMs)
{
    QVector<Oral::AudioCue> segments;
    if (bgm.url.isEmpty() || bgm.durationMs <= 0 || durationMs <= 0) {
        return segments;
    }
    qint64 cursor = 0;
    while (cursor < durationMs) {
        Oral::AudioCue cue = bgm;
        cue.startMs = cursor;
        cue.endMs = qMin(durationMs, cursor + bgm.durationMs);
        segments.append(cue);
        cursor = cue.endMs;
    }
    return segments;
}

// 音效时间窗重叠检测：同一时间段只保留先出现的音效。
bool overlapsAny(const Oral::AudioCue &candidate,
                 const QVector<Oral::AudioCue> &existing)
{
    for (const Oral::AudioCue &cue : existing) {
        if (candidate.startMs < cue.endMs && cue.startMs < candidate.endMs) {
            return true;
        }
    }
    return false;
}

QString materialPreparedName(const QString &id, const QString &suffix)
{
    return MediaUtils::sanitizeFileComponent(id, 40) + suffix;
}

// 按参考草稿的源区间裁剪音效；speed > 1 时用 atempo 烘焙变速。
bool trimAdmissionsAudio(const QString &inputPath, qint64 sourceStartUs,
                         qint64 sourceDurationUs, double speed,
                         const QString &outputPath, QString *error)
{
    if (sourceDurationUs <= 0) {
        if (error) {
            *error = QStringLiteral("音效裁剪区间无效。");
        }
        return false;
    }
    if (!QDir().mkpath(QFileInfo(outputPath).absolutePath())) {
        if (error) {
            *error = QStringLiteral("无法创建音效工作目录。");
        }
        return false;
    }
    QStringList args = {
        QStringLiteral("-y"),
        QStringLiteral("-nostdin"),
        QStringLiteral("-hide_banner"),
        QStringLiteral("-loglevel"),
        QStringLiteral("error"),
        QStringLiteral("-ss"),
        QString::number(sourceStartUs / 1000000.0, 'f', 6),
        QStringLiteral("-i"),
        inputPath,
        QStringLiteral("-t"),
        QString::number(sourceDurationUs / 1000000.0, 'f', 6),
    };
    if (speed > 0.0 && qAbs(speed - 1.0) > 0.0001) {
        args << QStringLiteral("-af")
             << QStringLiteral("atempo=%1").arg(speed, 0, 'f', 4);
    }
    args << QStringLiteral("-c:a") << QStringLiteral("libmp3lame")
         << QStringLiteral("-q:a") << QStringLiteral("2") << outputPath;
    QProcess process;
    process.start(FfmpegLocator::ffmpegPath(), args);
    if (!process.waitForFinished(180000)) {
        process.kill();
        process.waitForFinished(3000);
        if (error) {
            *error = QStringLiteral("裁剪音效超时：%1").arg(inputPath);
        }
        return false;
    }
    if (process.exitStatus() != QProcess::NormalExit
        || process.exitCode() != 0) {
        if (error) {
            *error = QStringLiteral("裁剪音效失败：%1")
                         .arg(QString::fromLocal8Bit(process.readAllStandardError())
                                  .right(300));
        }
        return false;
    }
    return true;
}

// 升学规划装饰层：裁一段无音轨的视频（复合片段用透明占位，音量字段保持 1.0）。
bool cutSilentVideo(const QString &inputPath, qint64 startMs, qint64 endMs,
                    const QString &outputPath, QString *error)
{
    if (endMs <= startMs) {
        if (error) {
            *error = QStringLiteral("装饰视频区间无效。");
        }
        return false;
    }
    if (!QDir().mkpath(QFileInfo(outputPath).absolutePath())) {
        if (error) {
            *error = QStringLiteral("无法创建装饰视频目录。");
        }
        return false;
    }
    QStringList args = {
        QStringLiteral("-y"),
        QStringLiteral("-nostdin"),
        QStringLiteral("-hide_banner"),
        QStringLiteral("-loglevel"),
        QStringLiteral("error"),
        QStringLiteral("-ss"),
        QString::number(startMs / 1000.0, 'f', 6),
        QStringLiteral("-i"),
        inputPath,
        QStringLiteral("-t"),
        QString::number((endMs - startMs) / 1000.0, 'f', 6),
        QStringLiteral("-map"),
        QStringLiteral("0:v:0"),
        QStringLiteral("-an"),
        QStringLiteral("-c:v"),
        QStringLiteral("libx264"),
        QStringLiteral("-preset"),
        QStringLiteral("veryfast"),
        QStringLiteral("-crf"),
        QStringLiteral("20"),
        QStringLiteral("-pix_fmt"),
        QStringLiteral("yuv420p"),
        QStringLiteral("-movflags"),
        QStringLiteral("+faststart"),
        outputPath,
    };
    QProcess process;
    process.start(FfmpegLocator::ffmpegPath(), args);
    if (!process.waitForFinished(180000)) {
        process.kill();
        process.waitForFinished(3000);
        if (error) {
            *error = QStringLiteral("裁剪装饰视频超时。");
        }
        return false;
    }
    if (process.exitStatus() != QProcess::NormalExit
        || process.exitCode() != 0) {
        if (error) {
            *error = QStringLiteral("裁剪装饰视频失败：%1")
                         .arg(QString::fromLocal8Bit(process.readAllStandardError())
                                  .right(300));
        }
        return false;
    }
    return true;
}

} // namespace

namespace Oral {

PipelineService::PipelineService(const PipelineRequest &request, QObject *parent)
    : QObject(parent)
    , m_request(request)
{
    // 跨线程信号使用自定义结构，先注册元类型。
    qRegisterMetaType<StudioData::OralRun>("StudioData::OralRun");
    qRegisterMetaType<StudioData::OralResult>("StudioData::OralResult");
}

void PipelineService::cancel()
{
    m_cancelled.store(true);
}

void PipelineService::initRun()
{
    m_startedAtMs = QDateTime::currentMSecsSinceEpoch();
    m_run = StudioData::OralRun();
    m_run.runId = m_request.runId;
    m_run.done = false;
    m_run.stage = StudioData::OralStage::Analyze;
    const QStringList labels = {
        QStringLiteral("理解口播"),
        QStringLiteral("匹配素材"),
        QStringLiteral("智能包装"),
        QStringLiteral("渲染成片"),
    };
    const QVector<StudioData::OralStage> stages = {
        StudioData::OralStage::Analyze,
        StudioData::OralStage::Match,
        StudioData::OralStage::Compose,
        StudioData::OralStage::Render,
    };
    for (int index = 0; index < kStageCount; ++index) {
        StudioData::OralStageState stage;
        stage.key = stages.at(index);
        stage.label = labels.at(index);
        stage.status = StudioData::StageStatus::Waiting;
        stage.progress = 0.0;
        m_run.stages.append(stage);
    }
}

void PipelineService::setStage(StudioData::OralStage stage,
                               StudioData::StageStatus status, double progress,
                               const QString &detail)
{
    for (StudioData::OralStageState &state : m_run.stages) {
        if (state.key != stage) {
            continue;
        }
        state.status = status;
        state.progress = qBound(0.0, progress, 100.0);
        if (!detail.isEmpty()) {
            state.detail = detail;
        }
        if (status == StudioData::StageStatus::Running) {
            m_run.stage = stage;
        }
        break;
    }
    updateOverallProgress();
    emitRun();
}

namespace {

QString oralStageName(StudioData::OralStage stage)
{
    switch (stage) {
    case StudioData::OralStage::Analyze:
        return QStringLiteral("Analyze");
    case StudioData::OralStage::Match:
        return QStringLiteral("Match");
    case StudioData::OralStage::Compose:
        return QStringLiteral("Compose");
    case StudioData::OralStage::Render:
        return QStringLiteral("Render");
    }
    return QStringLiteral("Unknown");
}

} // namespace

void PipelineService::addLog(StudioData::OralStage stage, const QString &text,
                             StudioData::Tone tone, bool degradedReport)
{
    StudioData::OralLogEntry entry;
    entry.id = QStringLiteral("%1-%2").arg(m_run.runId).arg(m_run.logs.size());
    entry.stage = stage;
    entry.atMs = QDateTime::currentMSecsSinceEpoch() - m_startedAtMs;
    entry.text = text;
    entry.tone = tone;
    m_run.logs.append(entry);
    // 过程日志同时写入应用日志文件：成片页日志只在界面内存中，
    // 关闭窗口后无法排查封面、上传、渲染等后台失败。
    if (tone == StudioData::Tone::Muted) {
        qWarning().noquote() << "[oral]" << text;
        if (degradedReport) {
            const QString detail = QStringLiteral(
                "runId=%1; stage=%2; progress=%3; elapsedMs=%4; log=%5")
                .arg(m_request.runId)
                .arg(oralStageName(stage))
                .arg(m_run.progress, 0, 'f', 1)
                .arg(m_run.elapsedMs)
                .arg(text);
            Telemetry::reportDegraded(QStringLiteral("oral"), text, detail,
                                      QString::number(m_request.runId),
                                      oralStageName(stage));
        }
    } else {
        qInfo().noquote() << "[oral]" << text;
    }
    emitRun();
}

void PipelineService::updateOverallProgress()
{
    // 四个阶段在总进度中的权重；渲染通常最耗时，给 30%。
    static const double weights[kStageCount] = {0.25, 0.20, 0.25, 0.30};
    double overall = 0.0;
    for (int index = 0; index < m_run.stages.size() && index < kStageCount;
         ++index) {
        overall += weights[index] * m_run.stages.at(index).progress / 100.0;
    }
    m_run.progress = qBound(0.0, overall * 100.0, 100.0);
    m_run.elapsedMs = QDateTime::currentMSecsSinceEpoch() - m_startedAtMs;
    if (m_run.progress > 3.0) {
        const double remaining =
            m_run.elapsedMs * (100.0 - m_run.progress) / m_run.progress;
        m_run.etaSeconds = qBound(0, int(remaining / 1000.0), 3600);
    } else {
        m_run.etaSeconds = 0;
    }
}

void PipelineService::emitRun()
{
    m_run.elapsedMs = QDateTime::currentMSecsSinceEpoch() - m_startedAtMs;
    emit runUpdated(m_run);
}

/* ------------------------------------------------------------------ */
/* 主流程                                                               */
/* ------------------------------------------------------------------ */

void PipelineService::run()
{
    initRun();
    emitRun();

    HttpClient http;
    AsrClient asr(&http);
    LlmClient llm(&http);
    CapCutClient capcut(&http);
    AudioAssetsClient assets(&http);

    EditPlan plan;
    bool fromCache = false;
    QString error;

    const auto failRun = [this](StudioData::OralStage stage, const QString &message) {
        QString finalMessage = message;
        if (isCancelled()) {
            finalMessage = QStringLiteral("已取消生成");
        }
        addLog(stage, finalMessage, StudioData::Tone::Muted, false);
        emit finished(false, finalMessage, StudioData::OralResult());
    };

    if (isCancelled()) {
        emit finished(false, QStringLiteral("已取消生成"), StudioData::OralResult());
        return;
    }

    // 一键包装：按设置先剪口气（删除语气词 + 超过 0.5 秒的静音），再按需
    // 降噪，最后把处理好的连续视频交给原有的成片流程。
    // 升学规划模板自带逐句切分与节奏，必须保留原片的所有停顿，不做剪口气/降噪。
    const bool admissionsTemplate =
        Admissions::isTemplate(m_request.project.templateId);
    if (admissionsTemplate) {
        m_request.project.breathCut = false;
        m_request.project.denoise = false;
    }
    const QString originalSourcePath = m_request.project.source.filePath;
    const bool breathCut = m_request.project.breathCut;
    const bool denoise = m_request.project.denoise;
    setStage(StudioData::OralStage::Analyze, StudioData::StageStatus::Running, 1,
             breathCut ? QStringLiteral("剪口气：删除语气词与静音")
                       : (denoise ? QStringLiteral("降噪：处理人声音轨")
                                  : QStringLiteral("读取口播原片")));
    addLog(StudioData::OralStage::Analyze,
           QStringLiteral("一键包装：%1，再进入现有成片流程")
               .arg(breathCut && denoise
                        ? QStringLiteral("先剪口气、再降噪")
                        : (breathCut ? QStringLiteral("先剪口气")
                                     : (denoise ? QStringLiteral("先降噪")
                                                : QStringLiteral("直接使用原片")))),
           StudioData::Tone::Info);

    QString mediaSourcePath;
    TrimStats trimStats;
    SpeechAnalysis sourceSpeech;
    if (!trimFillerWords(originalSourcePath, &asr, &llm, &capcut,
                         &mediaSourcePath, &trimStats, &sourceSpeech,
                         &error)) {
        failRun(StudioData::OralStage::Analyze, error);
        return;
    }
    if (isCancelled()) {
        emit finished(false, QStringLiteral("已取消生成"), StudioData::OralResult());
        return;
    }
    m_trimStats = trimStats;
    if (breathCut) {
        if (trimStats.removedMs > 0) {
            addLog(StudioData::OralStage::Analyze,
                   QStringLiteral("剪口气完成：删除 %1 处语气词、%2 段静音，"
                                  "时长 %3 → %4（节省 %5）")
                       .arg(trimStats.fillerCount)
                       .arg(trimStats.silenceCount)
                       .arg(StudioData::formatElapsed(trimStats.sourceDurationMs),
                            StudioData::formatElapsed(trimStats.outputDurationMs),
                            StudioData::formatElapsed(trimStats.removedMs)),
                   StudioData::Tone::Ok);
        } else {
            addLog(StudioData::OralStage::Analyze,
                   QStringLiteral("剪口气未产生裁剪，继续使用原片"),
                   StudioData::Tone::Info);
        }
    }

    setStage(StudioData::OralStage::Analyze, StudioData::StageStatus::Running, 16,
             mediaSourcePath == originalSourcePath
                 ? QStringLiteral("读取口播原片")
                 : QStringLiteral("读取处理后的人声口播"));
    if (!ensureAnalysis(&plan, &fromCache, &asr, &llm, &capcut,
                        mediaSourcePath, sourceSpeech,
                        trimStats.removedMs <= 0, &error)) {
        failRun(StudioData::OralStage::Analyze, error);
        return;
    }
    if (isCancelled()) {
        emit finished(false, QStringLiteral("已取消生成"), StudioData::OralResult());
        return;
    }

    // 生成阶段：先固化字幕、音频与时间线，再开始落轨。
    setStage(StudioData::OralStage::Compose, StudioData::StageStatus::Running, 2,
             QStringLiteral("生成统一剪辑计划"));
    addLog(StudioData::OralStage::Compose,
           QStringLiteral("字幕系统：%1 条 · %2")
               .arg(plan.subtitles.cues.size())
               .arg(subtitlePresetName(plan.subtitles.preset)),
           StudioData::Tone::Ai);
    if (!admissionsTemplate
        && !buildAudioPlan(plan, &plan.audio, &assets, &llm, &error)) {
        failRun(StudioData::OralStage::Compose, error);
        return;
    }
    setStage(StudioData::OralStage::Compose, StudioData::StageStatus::Running, 15,
             QStringLiteral("剪辑计划已就绪"));
    addLog(StudioData::OralStage::Compose,
           QStringLiteral("已生成 Edit Plan / Timeline JSON"), StudioData::Tone::Ok);

    if (!QDir().mkpath(m_request.cacheDir)
        || !QDir().mkpath(QDir(m_request.cacheDir).filePath(QStringLiteral("plans")))) {
        failRun(StudioData::OralStage::Compose,
                QStringLiteral("无法创建智能口播缓存目录：%1").arg(m_request.cacheDir));
        return;
    }
    m_editPlanPath = QDir(m_request.cacheDir)
                         .filePath(QStringLiteral("plans/plan_%1_%2.json")
                                       .arg(m_request.runId)
                                       .arg(QDateTime::currentMSecsSinceEpoch()));
    const auto savePlan = [this, &plan](QString *saveError) {
        QSaveFile file(m_editPlanPath);
        if (!file.open(QIODevice::WriteOnly)) {
            if (saveError) {
                *saveError = QStringLiteral("无法写入剪辑计划：%1")
                                 .arg(file.errorString());
            }
            return false;
        }
        file.write(QJsonDocument(plan.toJson()).toJson(QJsonDocument::Indented));
        if (!file.commit()) {
            if (saveError) {
                *saveError = QStringLiteral("保存剪辑计划失败。");
            }
            return false;
        }
        return true;
    };
    QString planError;
    if (!savePlan(&planError)) {
        failRun(StudioData::OralStage::Compose, planError);
        return;
    }

    // 合成阶段：创建草稿、上传素材、写入轨道。
    CapCutDraft draft;
    if (!composeDraft(&plan, &capcut, &http, m_workDir, &draft, &error)) {
        failRun(StudioData::OralStage::Compose, error);
        return;
    }
    m_draftId = draft.id;
    setStage(StudioData::OralStage::Compose, StudioData::StageStatus::Done, 100,
             QStringLiteral("%1 条字幕 · %2 处 B-Roll")
                 .arg(plan.subtitles.cues.size())
                 .arg(plan.shots.shots.size()));
    addLog(StudioData::OralStage::Compose,
           QStringLiteral("字幕、画面与音频轨道对齐完成"), StudioData::Tone::Ok);
    // 上传完成后把真实 URL 写回计划，7 天内重新合成可复用素材。
    savePlan(nullptr);
    if (isCancelled()) {
        emit finished(false, QStringLiteral("已取消生成"), StudioData::OralResult());
        return;
    }

    // 验收辅助：只落轨并下载草稿，跳过云渲染。
    if (m_request.draftOnly) {
        QString draftPath;
        if (plan.outputBoth) {
            QString draftError;
            const QString title = projectNameFor(plan);
            if (!capcut.downloadDraft(m_draftId, title, m_request.draftRoot,
                                      &draftPath, &draftError,
                                      [this](int percent, const QString &detail) {
                                          setStage(
                                              StudioData::OralStage::Render,
                                              StudioData::StageStatus::Running,
                                              qBound(90.0, 90.0 + percent * 0.09, 99.0),
                                              detail);
                                      })) {
                addLog(StudioData::OralStage::Render,
                       QStringLiteral("剪映草稿下载失败：%1").arg(draftError),
                       StudioData::Tone::Muted);
            }
        }
        setStage(StudioData::OralStage::Render, StudioData::StageStatus::Done,
                 100, QStringLiteral("草稿已生成（跳过渲染）"));
        m_run.done = true;
        m_run.progress = 100.0;
        emitRun();
        const StudioData::OralResult result =
            makeResult(plan, QString(), draftPath, QString());
        emit finished(true, QStringLiteral("剪映草稿已生成（未渲染成片）"),
                      result);
        return;
    }

    // 渲染阶段：云渲染 + 下载成片（可选下载剪映草稿）。
    const QString fileName = safeFileNameFor(plan);
    const QString outputPath =
        QDir(m_request.outputDir).filePath(fileName + QStringLiteral(".mp4"));
    QString draftPath;
    if (!renderAndDownload(plan, &capcut, draft, outputPath, &draftPath, &error)) {
        failRun(StudioData::OralStage::Render, error);
        return;
    }

    // 结果页预览：抽取成片 0 秒帧（即刚写入的封面海报）缓存到本地。
    setStage(StudioData::OralStage::Render, StudioData::StageStatus::Running, 97,
             QStringLiteral("生成首帧预览"));
    QString previewPath;
    const QString posterPreviewPath =
        FfmpegUtils::posterFrameCachePath(outputPath);
    QString previewError;
    if (FfmpegUtils::extractThumbnail(outputPath, 0, posterPreviewPath,
                                      &previewError)) {
        previewPath = posterPreviewPath;
    } else {
        // 首帧截取失败时退而使用本地封面海报，结果页仍能显示封面预览。
        if (!plan.cover.localPath.isEmpty()
            && QFileInfo::exists(plan.cover.localPath)) {
            previewPath = plan.cover.localPath;
        }
        addLog(StudioData::OralStage::Render,
               QStringLiteral("成片首帧预览生成失败：%1").arg(previewError),
               StudioData::Tone::Muted);
    }

    setStage(StudioData::OralStage::Render, StudioData::StageStatus::Done, 100,
             QStringLiteral("%1×%2 · %3fps")
                 .arg(plan.canvas.width)
                 .arg(plan.canvas.height)
                 .arg(plan.canvas.fps));
    m_run.done = true;
    m_run.progress = 100.0;
    emitRun();

    const StudioData::OralResult result =
        makeResult(plan, outputPath, draftPath, previewPath);
    QString message = QStringLiteral("智能口播成片已生成并自动下载");
    if (!draftPath.isEmpty()) {
        message += QStringLiteral("，剪映草稿已写入本地目录");
    }
    emit finished(true, message, result);
}

/* ------------------------------------------------------------------ */
/* 1. 理解阶段                                                          */
/* ------------------------------------------------------------------ */

QString PipelineService::analysisCacheKey(const QString &sourcePath) const
{
    QStringList parts;
    // 以实际进入成片的视频为准：剪口气结果变化时必须重新识别。
    parts.append(fileFingerprint(sourcePath));
    for (const StudioData::OralMaterial &material : m_request.project.materials) {
        // 带上素材 ID：同一文件被重新导入时 ID 会变化，避免复用旧 ID 的分镜。
        parts.append(material.id + QLatin1Char('|')
                     + fileFingerprint(material.filePath));
    }
    parts.sort();
    return sha1Hex(parts.join(QLatin1Char('\n')));
}

bool PipelineService::loadAnalysisCache(const QString &cachePath, EditPlan *plan)
{
    QFile file(cachePath);
    if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QJsonObject root = HttpClient::parseJsonObject(file.readAll());
    if (root.isEmpty()) {
        return false;
    }
    const SpeechAnalysis speech = SpeechAnalysis::fromJson(
        root.value(QStringLiteral("speech")).toObject());
    const SemanticAnalysis semantics = SemanticAnalysis::fromJson(
        root.value(QStringLiteral("semantics")).toObject());
    QVector<MaterialProfile> materials;
    for (const QJsonValue &value :
         root.value(QStringLiteral("materials")).toArray()) {
        materials.append(MaterialProfile::fromJson(value.toObject()));
    }
    // 相关素材是可选项：缓存可以只有 ASR / 语义结果。
    if (speech.utterances.isEmpty()) {
        return false;
    }
    // 缓存清理可能删掉关键帧文件；此时视为缓存失效，重新做素材理解。
    for (const MaterialProfile &material : materials) {
        if (!material.keyframePath.isEmpty()
            && !QFileInfo::exists(material.keyframePath)) {
            return false;
        }
    }
    plan->speech = speech;
    plan->semantics = semantics;
    plan->materials = materials;
    return true;
}

bool PipelineService::saveAnalysisCache(const QString &cachePath,
                                        const EditPlan &plan, QString *error)
{
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("speech"), plan.speech.toJson());
    root.insert(QStringLiteral("semantics"), plan.semantics.toJson());
    QJsonArray materials;
    for (const MaterialProfile &material : plan.materials) {
        materials.append(material.toJson());
    }
    root.insert(QStringLiteral("materials"), materials);

    QSaveFile file(cachePath);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) {
            *error = QStringLiteral("无法写入分析缓存：%1").arg(file.errorString());
        }
        return false;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        if (error) {
            *error = QStringLiteral("保存分析缓存失败。");
        }
        return false;
    }
    return true;
}

bool PipelineService::analyzeMaterialsLocal(
    const QVector<StudioData::OralMaterial> &materials,
    QVector<MaterialProfile> *profiles, QString *error)
{
    if (!profiles) {
        return false;
    }
    profiles->clear();
    if (materials.isEmpty()) {
        // 相关素材是可选项：只有口播视频时跳过素材理解，直接进入镜头/字幕规划。
        return true;
    }
    if (!QDir().mkpath(m_analysisFrameDir)) {
        if (error) {
            *error = QStringLiteral("无法创建素材关键帧目录。");
        }
        return false;
    }
    for (const StudioData::OralMaterial &material : materials) {
        if (material.filePath.trimmed().isEmpty()
            || !QFileInfo::exists(material.filePath)) {
            addLog(StudioData::OralStage::Match,
                   QStringLiteral("素材「%1」文件不存在，已跳过").arg(material.name),
                   StudioData::Tone::Muted);
            continue;
        }
        MaterialProfile profile;
        profile.id = material.id;
        profile.name = material.name;
        profile.path = material.filePath;
        const QString suffix = QFileInfo(material.filePath).suffix().toLower();
        profile.kind = (material.kind == QStringLiteral("视频")
                        || suffix == QLatin1String("mp4")
                        || suffix == QLatin1String("mov")
                        || suffix == QLatin1String("m4v")
                        || suffix == QLatin1String("mkv")
                        || suffix == QLatin1String("webm"))
            ? MaterialKind::Video
            : MaterialKind::Image;

        QString probeError;
        int width = 0;
        int height = 0;
        qint64 durationMs = 0;
        if (profile.kind == MaterialKind::Video) {
            if (!probeVideo(material.filePath, &width, &height, &durationMs,
                            &probeError)) {
                addLog(StudioData::OralStage::Match,
                       QStringLiteral("素材「%1」无法读取：%2")
                           .arg(material.name, probeError),
                       StudioData::Tone::Muted);
                continue;
            }
        } else if (!probeImage(material.filePath, &width, &height, &probeError)) {
            addLog(StudioData::OralStage::Match,
                   QStringLiteral("素材「%1」无法读取：%2")
                       .arg(material.name, probeError),
                   StudioData::Tone::Muted);
            continue;
        }
        profile.width = width;
        profile.height = height;
        profile.durationMs = durationMs;

        QStringList frames;
        if (!extractKeyframes(material.filePath, profile.kind, durationMs,
                              m_analysisFrameDir, &frames, &probeError)) {
            addLog(StudioData::OralStage::Match,
                   QStringLiteral("素材「%1」关键帧抽取失败，将仅按文件信息分析")
                       .arg(material.name),
                   StudioData::Tone::Muted);
        }
        profile.keyframePath = frames.value(0);
        profile.visual =
            analyzeVisualFeatures(frames, profile.kind == MaterialKind::Video);
        profile.description = material.name;
        profile.role = QStringLiteral("other");
        profile.quality = 60;
        profiles->append(profile);
        addLog(StudioData::OralStage::Match,
               QStringLiteral("已理解素材「%1」：%2×%3%4")
                   .arg(material.name)
                   .arg(width)
                   .arg(height)
                   .arg(durationMs > 0
                            ? QStringLiteral(" · %1 秒")
                                  .arg(durationMs / 1000.0, 0, 'f', 1)
                            : QString()),
               StudioData::Tone::Info);
    }
    if (profiles->isEmpty()) {
        addLog(StudioData::OralStage::Match,
               QStringLiteral("没有可用的相关素材，继续只用口播画面成片"),
               StudioData::Tone::Muted, false);
    }
    return true;
}

void PipelineService::normalizeSemanticTimes(SemanticAnalysis *analysis,
                                             qint64 durationMs)
{
    if (!analysis) {
        return;
    }
    std::sort(analysis->segments.begin(), analysis->segments.end(),
              [](const SemanticSegment &left, const SemanticSegment &right) {
                  return left.startMs < right.startMs;
              });
    qint64 cursor = 0;
    for (SemanticSegment &segment : analysis->segments) {
        // 显式钳制，避免 qBound 的上下界在片尾附近反转。
        segment.startMs = qMax<qint64>(
            cursor, qMin(segment.startMs, qMax<qint64>(0, durationMs - 300)));
        segment.endMs = qMin(
            qMax<qint64>(segment.startMs + 300, segment.endMs), durationMs);
        cursor = segment.endMs;
    }
    for (Emphasis &emphasis : analysis->emphasis) {
        emphasis.startMs = qMax<qint64>(
            0, qMin(emphasis.startMs, qMax<qint64>(0, durationMs - 100)));
        emphasis.endMs = qMin(
            qMax<qint64>(emphasis.startMs + 100, emphasis.endMs), durationMs);
    }
    if (analysis->segments.isEmpty()) {
        SemanticSegment segment;
        segment.startMs = 0;
        segment.endMs = qMax<qint64>(1000, durationMs);
        segment.title = analysis->title.isEmpty() ? QStringLiteral("口播内容")
                                                   : analysis->title;
        segment.type = SegmentType::Point;
        analysis->segments.append(segment);
    }
}

bool PipelineService::transcribeSpeech(const QString &audioPath, AsrClient *asr,
                                       CapCutClient *capcut,
                                       SpeechAnalysis *speech, QString *error)
{
    if (!asr || !capcut || !speech) {
        return false;
    }
    // 与直播切片保持同一方案：整段 MP3 先上传取得公网地址，再用豆包标准版
    // volc.seedasr.auc 识别（标准版只接受公网 URL，支持长音频）。
    addLog(StudioData::OralStage::Analyze,
           QStringLiteral("正在调用 ASR（%1）…")
               .arg(AsrClient::fallbackUrlModelName()),
           StudioData::Tone::Info);
    QString audioUrl;
    QString asrError;
    if (capcut->uploadFile(audioPath, m_request.apiKey, &audioUrl, &asrError)
        && asr->transcribeUrl(audioUrl, AsrClient::fallbackUrlModelName(),
                              m_request.gatewayBaseUrl, m_request.apiKey,
                              speech, &asrError)) {
        return true;
    }
    // 标准版失败时用本地文件模型兜底，避免一次网络或上游抖动中断成片。
    addLog(StudioData::OralStage::Analyze,
           QStringLiteral("标准版识别失败，继续回退本地文件模型：%1")
               .arg(asrError),
           StudioData::Tone::Muted);
    QString fallbackError;
    if (asr->transcribeWithModel(
            audioPath, AsrClient::fallbackFileModelName(),
            m_request.gatewayBaseUrl, m_request.apiKey, speech,
            &fallbackError)) {
        addLog(StudioData::OralStage::Analyze,
               QStringLiteral("已回退到 %1 完成识别")
                   .arg(AsrClient::fallbackFileModelName()),
               StudioData::Tone::Info);
        return true;
    }
    if (error) {
        *error = asrError
            + QStringLiteral("；回退也失败：%1").arg(fallbackError);
    }
    return false;
}

namespace {

// 剪口气缓存旁的统计文件：缓存命中时过程日志也能显示真实删除量。
QString trimStatsPathFor(const QString &trimmedPath)
{
    return trimmedPath + QStringLiteral(".trim.json");
}

bool loadTrimStats(const QString &path, Oral::TrimStats *stats)
{
    if (!stats) {
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QJsonObject object =
        HttpClient::parseJsonObject(file.readAll());
    if (object.isEmpty()) {
        return false;
    }
    stats->fillerCount = object.value(QStringLiteral("fillerCount")).toInt();
    stats->silenceCount = object.value(QStringLiteral("silenceCount")).toInt();
    stats->removedMs = qint64(object.value(QStringLiteral("removedMs")).toDouble());
    const qint64 sourceDurationMs =
        qint64(object.value(QStringLiteral("sourceDurationMs")).toDouble());
    if (sourceDurationMs > 0) {
        stats->sourceDurationMs = sourceDurationMs;
    }
    const qint64 outputDurationMs =
        qint64(object.value(QStringLiteral("outputDurationMs")).toDouble());
    if (outputDurationMs > 0) {
        stats->outputDurationMs = outputDurationMs;
    }
    stats->keepRangeCount =
        object.value(QStringLiteral("keepRangeCount")).toInt();
    stats->fillerCutsRejected =
        object.value(QStringLiteral("fillerCutsRejected")).toBool();
    return true;
}

void saveTrimStats(const QString &path, const Oral::TrimStats &stats)
{
    QJsonObject object;
    object.insert(QStringLiteral("fillerCount"), stats.fillerCount);
    object.insert(QStringLiteral("silenceCount"), stats.silenceCount);
    object.insert(QStringLiteral("removedMs"), double(stats.removedMs));
    object.insert(QStringLiteral("sourceDurationMs"), double(stats.sourceDurationMs));
    object.insert(QStringLiteral("outputDurationMs"), double(stats.outputDurationMs));
    object.insert(QStringLiteral("keepRangeCount"), stats.keepRangeCount);
    object.insert(QStringLiteral("fillerCutsRejected"), stats.fillerCutsRejected);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return;
    }
    file.write(QJsonDocument(object).toJson(QJsonDocument::Indented));
    file.commit();
}

} // namespace

bool PipelineService::trimFillerWords(const QString &sourcePath, AsrClient *asr,
                                      LlmClient *llm, CapCutClient *capcut,
                                      QString *outputPath, TrimStats *stats,
                                      SpeechAnalysis *sourceSpeech,
                                      QString *error)
{
    if (!outputPath || !stats) {
        return false;
    }
    *outputPath = sourcePath;
    *stats = TrimStats();
    m_denoiseApplied = false;
    if (sourceSpeech) {
        *sourceSpeech = SpeechAnalysis();
    }

    const StudioData::OralProject &project = m_request.project;
    if (!project.breathCut && !project.denoise) {
        // 两项人声处理都关闭：直接使用原片。
        return true;
    }

    QString preparedPath = sourcePath;
    if (project.breathCut) {
        if (!trimBreathCuts(sourcePath, asr, llm, capcut, &preparedPath,
                            stats, sourceSpeech, error)) {
            return false;
        }
    } else {
        qint64 sourceDurationMs = 0;
        QString probeError;
        if (probeVideo(sourcePath, nullptr, nullptr, &sourceDurationMs,
                       &probeError)) {
            stats->sourceDurationMs = sourceDurationMs;
            stats->outputDurationMs = sourceDurationMs;
        }
    }

    if (project.denoise) {
        QString denoisedPath;
        QString denoiseError;
        if (denoiseVoice(preparedPath, project.denoiseLevel, &denoisedPath,
                         &denoiseError)) {
            preparedPath = denoisedPath;
            m_denoiseApplied = true;
        } else {
            // 降噪失败不阻断成片：继续使用未降噪的人声。
            addLog(StudioData::OralStage::Analyze,
                   QStringLiteral("降噪失败，改用未降噪人声继续成片：%1")
                       .arg(denoiseError),
                   StudioData::Tone::Muted);
        }
    }

    *outputPath = preparedPath;
    return true;
}

bool PipelineService::trimBreathCuts(const QString &sourcePath, AsrClient *asr,
                                     LlmClient *llm, CapCutClient *capcut,
                                     QString *outputPath, TrimStats *stats,
                                     SpeechAnalysis *sourceSpeech,
                                     QString *error)
{
    if (!outputPath || !stats || !asr || !llm || !capcut) {
        return false;
    }
    *outputPath = sourcePath;
    *stats = TrimStats();
    if (sourceSpeech) {
        *sourceSpeech = SpeechAnalysis();
    }

    qint64 sourceDurationMs = 0;
    QString probeError;
    if (!probeVideo(sourcePath, nullptr, nullptr, &sourceDurationMs,
                    &probeError)) {
        if (error) {
            *error = QStringLiteral("无法读取口播视频：%1").arg(probeError);
        }
        return false;
    }
    stats->sourceDurationMs = sourceDurationMs;

    // 剪口气结果按「源文件指纹 + 算法版本」缓存：重新包装直接复用，
    // 不再重复 ASR / 大模型 / 裁剪；分析缓存也绑定这条剪好的视频。
    const QString trimDir =
        QDir(m_request.cacheDir).filePath(QStringLiteral("trim"));
    if (!QDir().mkpath(trimDir)) {
        if (error) {
            *error = QStringLiteral("无法创建剪口气缓存目录。");
        }
        return false;
    }
    // 修改剪口气提示词或区间算法时，同步递增版本号让旧缓存失效；
    // 额外删除指令参与指纹，修改指令后重新识别。
    const QString extraInstruction =
        m_request.project.breathCutInstruction.trimmed();
    const QString trimKey = sha1Hex(
        fileFingerprint(sourcePath) + QStringLiteral("|oral-trim-v2|")
        + extraInstruction);
    const QString cachedPath =
        QDir(trimDir).filePath(QStringLiteral("trim_%1.mp4").arg(trimKey));
    const QString cachedStatsPath = trimStatsPathFor(cachedPath);
    if (QFileInfo(cachedPath).isFile() && QFileInfo(cachedPath).size() > 0) {
        qint64 cachedDurationMs = 0;
        if (FfmpegUtils::mediaDurationMs(cachedPath, &cachedDurationMs)
            && cachedDurationMs > 0) {
            *outputPath = cachedPath;
            stats->outputDurationMs = cachedDurationMs;
            stats->removedMs =
                qMax<qint64>(0, sourceDurationMs - cachedDurationMs);
            loadTrimStats(cachedStatsPath, stats);
            addLog(StudioData::OralStage::Analyze,
                   QStringLiteral("复用已剪好的口气视频，跳过重复识别与裁剪"),
                   StudioData::Tone::Ok);
            return true;
        }
        // 缓存损坏：删除后重新生成。
        QFile::remove(cachedPath);
        QFile::remove(cachedStatsPath);
    }

    const QString workDir =
        QDir(m_request.cacheDir)
            .filePath(QStringLiteral("trimwork_%1_%2")
                          .arg(m_request.runId)
                          .arg(QDateTime::currentMSecsSinceEpoch()));
    if (!QDir().mkpath(workDir)) {
        if (error) {
            *error = QStringLiteral("无法创建剪口气临时目录。");
        }
        return false;
    }
    const auto cleanup = [&workDir] { QDir(workDir).removeRecursively(); };

    setStage(StudioData::OralStage::Analyze, StudioData::StageStatus::Running, 2,
             QStringLiteral("剪口气：提取口播音轨"));
    const QString audioPath =
        QDir(workDir).filePath(QStringLiteral("speech.mp3"));
    if (!FfmpegUtils::extractMp3(sourcePath, audioPath, error)) {
        cleanup();
        return false;
    }
    setStage(StudioData::OralStage::Analyze, StudioData::StageStatus::Running, 5,
             QStringLiteral("剪口气：识别口播"));
    addLog(StudioData::OralStage::Analyze,
           QStringLiteral("剪口气：正在识别口播，用于定位语气词与静音…"),
           StudioData::Tone::Info);
    SpeechAnalysis speech;
    if (!transcribeSpeech(audioPath, asr, capcut, &speech, error)) {
        cleanup();
        return false;
    }
    if (!clampSpeechToDuration(&speech, sourceDurationMs)) {
        if (error) {
            *error = QStringLiteral("语音识别结果与视频时长不匹配。");
        }
        cleanup();
        return false;
    }
    if (isCancelled()) {
        cleanup();
        if (error) {
            *error = QStringLiteral("已取消生成");
        }
        return false;
    }

    setStage(StudioData::OralStage::Analyze, StudioData::StageStatus::Running, 9,
             extraInstruction.isEmpty()
                 ? QStringLiteral("剪口气：识别语气词")
                 : QStringLiteral("剪口气：识别语气词与额外删除要求"));
    if (!extraInstruction.isEmpty()) {
        addLog(StudioData::OralStage::Analyze,
               QStringLiteral("剪口气：额外删除指令「%1」将在本次生成时执行")
                   .arg(extraInstruction),
               StudioData::Tone::Ai);
    }
    QVector<FillerCut> fillerCuts;
    if (!flattenSpeechWords(speech).isEmpty()) {
        QString fillerError;
        if (!llm->analyzeFillers(
                m_request.gatewayBaseUrl, m_request.apiKey, speech,
                extraInstruction, &fillerCuts, &fillerError,
                [this](const QString &status) {
                    addLog(StudioData::OralStage::Analyze, status,
                           StudioData::Tone::Info);
                })) {
            addLog(StudioData::OralStage::Analyze,
                   QStringLiteral("语气词识别失败，仅删除长静音：%1")
                       .arg(fillerError),
                   StudioData::Tone::Muted);
        }
    } else {
        addLog(StudioData::OralStage::Analyze,
               QStringLiteral("ASR 未返回逐词时间线，仅删除超过 0.5 秒的静音"),
               StudioData::Tone::Info);
    }
    if (isCancelled()) {
        cleanup();
        if (error) {
            *error = QStringLiteral("已取消生成");
        }
        return false;
    }

    TrimStats localStats;
    const QVector<TrimRange> keepRanges =
        buildTrimKeepRanges(speech, fillerCuts, sourceDurationMs, &localStats);
    *stats = localStats;
    if (localStats.fillerCutsRejected) {
        addLog(StudioData::OralStage::Analyze,
               QStringLiteral("语气词删除量异常，已放弃语气词删除，仅保留静音裁剪"),
               StudioData::Tone::Muted);
    }
    const bool noChange = keepRanges.isEmpty()
        || (keepRanges.size() == 1 && keepRanges.first().startMs <= 0
            && keepRanges.first().endMs >= sourceDurationMs);
    if (noChange) {
        addLog(StudioData::OralStage::Analyze,
               QStringLiteral("剪口气：未发现需要删除的语气词或静音"),
               StudioData::Tone::Info);
        cleanup();
        *outputPath = sourcePath;
        if (sourceSpeech) {
            *sourceSpeech = speech;
        }
        stats->outputDurationMs = sourceDurationMs;
        stats->removedMs = 0;
        return true;
    }

    addLog(StudioData::OralStage::Analyze,
           QStringLiteral("剪口气：计划删除 %1 处语气词、%2 段静音，"
                          "保留 %3 段连续语音")
               .arg(localStats.fillerCount)
               .arg(localStats.silenceCount)
               .arg(keepRanges.size()),
           StudioData::Tone::Ai);
    setStage(StudioData::OralStage::Analyze, StudioData::StageStatus::Running, 13,
             QStringLiteral("剪口气：裁剪并拼接"));

    // 与直播切片相同：保留区间确定后交给 ffmpeg 裁剪；这里一次拼接成
    // 连续视频，后续成片流程完全按这条新视频的时间轴工作。
    QVector<QPair<qint64, qint64>> mediaRanges;
    mediaRanges.reserve(keepRanges.size());
    for (const TrimRange &range : keepRanges) {
        mediaRanges.append({range.startMs, range.endMs});
    }
    const QString tempOutput =
        QDir(workDir).filePath(QStringLiteral("trimmed.mp4"));
    QString cutError;
    if (!FfmpegUtils::cutKeepRanges(sourcePath, mediaRanges, tempOutput,
                                    &cutError)) {
        addLog(StudioData::OralStage::Analyze,
               QStringLiteral("剪口气裁剪失败，改用原片继续成片：%1")
                   .arg(cutError),
               StudioData::Tone::Muted);
        cleanup();
        *outputPath = sourcePath;
        if (sourceSpeech) {
            *sourceSpeech = speech;
        }
        *stats = TrimStats();
        stats->sourceDurationMs = sourceDurationMs;
        stats->outputDurationMs = sourceDurationMs;
        return true;
    }
    qint64 trimmedDurationMs = 0;
    if (!FfmpegUtils::mediaDurationMs(tempOutput, &trimmedDurationMs)
        || trimmedDurationMs <= 0) {
        addLog(StudioData::OralStage::Analyze,
               QStringLiteral("剪口气结果无法读取，改用原片继续成片"),
               StudioData::Tone::Muted);
        cleanup();
        *outputPath = sourcePath;
        if (sourceSpeech) {
            *sourceSpeech = speech;
        }
        *stats = TrimStats();
        stats->sourceDurationMs = sourceDurationMs;
        stats->outputDurationMs = sourceDurationMs;
        return true;
    }

    // 原子落到缓存目录；跨目录 rename 失败时退回复制。
    QFile::remove(cachedPath);
    if (!QFile::rename(tempOutput, cachedPath)) {
        if (!QFile::copy(tempOutput, cachedPath)) {
            addLog(StudioData::OralStage::Analyze,
                   QStringLiteral("剪口气结果写入缓存失败，改用原片继续成片"),
                   StudioData::Tone::Muted);
            cleanup();
            *outputPath = sourcePath;
            if (sourceSpeech) {
                *sourceSpeech = speech;
            }
            *stats = TrimStats();
            stats->sourceDurationMs = sourceDurationMs;
            stats->outputDurationMs = sourceDurationMs;
            return true;
        }
        QFile::remove(tempOutput);
    }
    stats->outputDurationMs = trimmedDurationMs;
    stats->removedMs = qMax<qint64>(0, sourceDurationMs - trimmedDurationMs);
    saveTrimStats(cachedStatsPath, *stats);
    cleanup();
    *outputPath = cachedPath;
    return true;
}

bool PipelineService::denoiseVoice(const QString &sourcePath,
                                   StudioData::OralDenoiseLevel level,
                                   QString *outputPath, QString *error)
{
    if (!outputPath) {
        return false;
    }
    *outputPath = sourcePath;
    if (sourcePath.trimmed().isEmpty()) {
        return true;
    }

    const QString denoiseDir =
        QDir(m_request.cacheDir).filePath(QStringLiteral("denoise"));
    if (!QDir().mkpath(denoiseDir)) {
        if (error) {
            *error = QStringLiteral("无法创建降噪缓存目录。");
        }
        return false;
    }
    // 修改降噪算法或强度档位时同步递增版本号让旧缓存失效。
    const QString levelKey = StudioData::oralDenoiseLevelKey(level);
    const QString denoiseKey = sha1Hex(
        fileFingerprint(sourcePath) + QStringLiteral("|oral-denoise-v2|")
        + levelKey);
    const QString cachedPath =
        QDir(denoiseDir).filePath(QStringLiteral("denoise_%1.mp4").arg(denoiseKey));
    if (QFileInfo(cachedPath).isFile() && QFileInfo(cachedPath).size() > 0) {
        qint64 cachedDurationMs = 0;
        if (FfmpegUtils::mediaDurationMs(cachedPath, &cachedDurationMs)
            && cachedDurationMs > 0) {
            *outputPath = cachedPath;
            addLog(StudioData::OralStage::Analyze,
                   QStringLiteral("复用已降噪的人声口播，跳过重复处理"),
                   StudioData::Tone::Ok);
            return true;
        }
        QFile::remove(cachedPath);
    }

    const QString workDir =
        QDir(m_request.cacheDir)
            .filePath(QStringLiteral("denoisework_%1_%2")
                          .arg(m_request.runId)
                          .arg(QDateTime::currentMSecsSinceEpoch()));
    if (!QDir().mkpath(workDir)) {
        if (error) {
            *error = QStringLiteral("无法创建降噪临时目录。");
        }
        return false;
    }
    const auto cleanup = [&workDir] { QDir(workDir).removeRecursively(); };

    // 三档强度映射到本地 STFT 降噪的 strength；画面保持不重新编码。
    double strength = 0.6;
    switch (level) {
    case StudioData::OralDenoiseLevel::Light:
        strength = 0.3;
        break;
    case StudioData::OralDenoiseLevel::Strong:
        strength = 0.85;
        break;
    case StudioData::OralDenoiseLevel::Standard:
    default:
        strength = 0.6;
        break;
    }

    setStage(StudioData::OralStage::Analyze, StudioData::StageStatus::Running, 14,
             QStringLiteral("降噪：处理人声音轨"));
    addLog(StudioData::OralStage::Analyze,
           QStringLiteral("降噪：%1强度，本地频域处理人声音轨…")
               .arg(StudioData::oralDenoiseLevelName(level)),
           StudioData::Tone::Info);

    int sampleRate = 0;
    int channels = 0;
    QString mediaError;
    if (!FfmpegUtils::audioStreamInfo(sourcePath, &sampleRate, &channels,
                                      &mediaError)) {
        cleanup();
        if (error) {
            *error = mediaError;
        }
        return false;
    }

    const QString rawInput =
        QDir(workDir).filePath(QStringLiteral("audio_in.f32"));
    const QString rawOutput =
        QDir(workDir).filePath(QStringLiteral("audio_out.f32"));
    if (!FfmpegUtils::decodeAudioF32(sourcePath, rawInput, sampleRate, channels,
                                     &mediaError)) {
        cleanup();
        if (error) {
            *error = mediaError;
        }
        return false;
    }

    const qint64 rawBytes = QFileInfo(rawInput).size();
    const qint64 bytesPerFrame = qint64(sizeof(float)) * channels;
    if (rawBytes <= 0 || rawBytes % bytesPerFrame != 0) {
        cleanup();
        if (error) {
            *error = QStringLiteral("降噪音频数据格式异常。");
        }
        return false;
    }
    const qint64 frameCount = rawBytes / bytesPerFrame;

    // 用内存映射承载整段 f32 PCM：DSP 不再复制输入/输出，长视频也不会
    // 因整段功率谱或样本副本占满内存。
    QFile inputFile(rawInput);
    QFile outputFile(rawOutput);
    uchar *inputMap = nullptr;
    uchar *outputMap = nullptr;
    const auto closeFiles = [&] {
        if (outputMap) {
            outputFile.unmap(outputMap);
            outputMap = nullptr;
        }
        if (inputMap) {
            inputFile.unmap(inputMap);
            inputMap = nullptr;
        }
        inputFile.close();
        outputFile.close();
    };
    const auto failIo = [&](const QString &message) {
        closeFiles();
        cleanup();
        if (error) {
            *error = message;
        }
        return false;
    };

    if (!inputFile.open(QIODevice::ReadOnly)) {
        return failIo(QStringLiteral("无法读取降噪临时音频。"));
    }
    if (!outputFile.open(QIODevice::ReadWrite)) {
        return failIo(QStringLiteral("无法创建降噪输出音频。"));
    }
    if (!outputFile.resize(rawBytes)) {
        return failIo(QStringLiteral("无法分配降噪输出音频。"));
    }
    inputMap = inputFile.map(0, rawBytes);
    if (!inputMap) {
        return failIo(QStringLiteral("无法映射降噪输入音频。"));
    }
    outputMap = outputFile.map(0, rawBytes);
    if (!outputMap) {
        return failIo(QStringLiteral("无法映射降噪输出音频。"));
    }

    AudioDenoiser::Params params;
    params.strength = strength;
    std::string dspError;
    const bool dspOk = AudioDenoiser::process(
        reinterpret_cast<const float *>(inputMap),
        reinterpret_cast<float *>(outputMap), frameCount, channels, params,
        &dspError);
    closeFiles();
    if (!dspOk) {
        cleanup();
        if (error) {
            *error = QString::fromStdString(dspError);
        }
        return false;
    }

    // 读不到容器时长时由封装阶段保留原音轨长度，不阻断降噪。
    qint64 sourceDurationMs = 0;
    FfmpegUtils::mediaDurationMs(sourcePath, &sourceDurationMs);

    const QString tempOutput =
        QDir(workDir).filePath(QStringLiteral("denoised.mp4"));
    if (!FfmpegUtils::muxAudioF32(sourcePath, rawOutput, sampleRate, channels,
                                  sourceDurationMs, tempOutput, &mediaError)) {
        cleanup();
        if (error) {
            *error = mediaError;
        }
        return false;
    }
    qint64 outputDurationMs = 0;
    if (!FfmpegUtils::mediaDurationMs(tempOutput, &outputDurationMs)
        || outputDurationMs <= 0) {
        cleanup();
        if (error) {
            *error = QStringLiteral("降噪结果无法读取。");
        }
        return false;
    }

    // 原子落到缓存目录；跨目录 rename 失败时退回复制。
    QFile::remove(cachedPath);
    if (!QFile::rename(tempOutput, cachedPath)) {
        if (!QFile::copy(tempOutput, cachedPath)) {
            cleanup();
            if (error) {
                *error = QStringLiteral("降噪结果写入缓存失败。");
            }
            return false;
        }
        QFile::remove(tempOutput);
    }
    cleanup();
    *outputPath = cachedPath;
    addLog(StudioData::OralStage::Analyze,
           QStringLiteral("降噪完成：%1强度 · 本地频域处理 · 仅人声轨")
               .arg(StudioData::oralDenoiseLevelName(level)),
           StudioData::Tone::Ok);
    return true;
}

bool PipelineService::ensureAnalysis(EditPlan *plan, bool *fromCache,
                                     AsrClient *asr, LlmClient *llm,
                                     CapCutClient *capcut,
                                     const QString &mediaSourcePath,
                                     const SpeechAnalysis &precomputedSpeech,
                                     bool allowPrecomputedSpeech,
                                     QString *error)
{
    if (!plan || !fromCache || !asr || !llm || !capcut
        || mediaSourcePath.trimmed().isEmpty()) {
        return false;
    }
    *fromCache = false;

    const StudioData::OralProject &project = m_request.project;
    const QString ratio = project.ratio == QLatin1String("16:9")
        ? QStringLiteral("16:9")
        : QStringLiteral("9:16");
    plan->canvas.ratio = ratio;
    plan->canvas.width = ratio == QLatin1String("9:16") ? 1080 : 1920;
    plan->canvas.height = ratio == QLatin1String("9:16") ? 1920 : 1080;
    plan->canvas.fps = 30;
    plan->templateId = project.templateId.trimmed().isEmpty()
                           ? QStringLiteral("clean")
                           : project.templateId.trimmed();
    plan->outputBoth = project.outputBoth;
    plan->createdAt = QDateTime::currentDateTime().toString(Qt::ISODate);
    // sourcePath 是实际进入成片的视频（可能已剪口气）；原片单独保存，
    // 结果页重新包装时回到原片重新执行「先剪口气，再成片」。
    plan->sourcePath = mediaSourcePath;
    plan->originalSourcePath = mediaSourcePath == project.source.filePath
        ? QString()
        : project.source.filePath;
    plan->sourceName = project.source.name;
    const bool trimmed = !plan->originalSourcePath.isEmpty();

    int sourceWidth = 0;
    int sourceHeight = 0;
    qint64 sourceDurationMs = 0;
    QString probeError;
    if (!probeVideo(plan->sourcePath, &sourceWidth, &sourceHeight,
                    &sourceDurationMs, &probeError)) {
        if (error) {
            *error = QStringLiteral("无法读取口播视频：%1").arg(probeError);
        }
        return false;
    }
    const QFileInfo sourceInfo(plan->sourcePath);
    plan->sourceWidth = sourceWidth;
    plan->sourceHeight = sourceHeight;
    // 大小保留用户上传的原片信息（结果页重新包装时展示）；实际上传体积
    // 在合成阶段按当前视频文件重新计算。
    const QFileInfo originalInfo(project.source.filePath);
    plan->sourceSizeBytes = trimmed && originalInfo.isFile()
        ? originalInfo.size()
        : sourceInfo.size();
    plan->durationMs = sourceDurationMs;
    m_run.totalFrames = int(qMax<qint64>(
        1, sourceDurationMs * plan->canvas.fps / 1000));
    addLog(StudioData::OralStage::Analyze,
           QStringLiteral("已读取%1：%2×%3 · %4 · %5")
               .arg(trimmed ? QStringLiteral("处理后的人声口播")
                            : QStringLiteral("口播原片"))
               .arg(sourceWidth)
               .arg(sourceHeight)
               .arg(StudioData::formatElapsed(sourceDurationMs),
                    formatFileSize(sourceInfo.size())),
           StudioData::Tone::Info);

    if (!QDir().mkpath(m_request.cacheDir)) {
        if (error) {
            *error = QStringLiteral("无法创建智能口播缓存目录。");
        }
        return false;
    }
    const QString cacheKey = analysisCacheKey(plan->sourcePath);
    const QString cachePath = QDir(m_request.cacheDir)
                                  .filePath(QStringLiteral("analysis_%1.json")
                                                .arg(cacheKey));
    m_analysisFrameDir = QDir(m_request.cacheDir)
                             .filePath(QStringLiteral("analysis_%1_frames")
                                           .arg(cacheKey));
    m_workDir = QDir(m_request.cacheDir)
                    .filePath(QStringLiteral("work_%1_%2")
                                  .arg(m_request.runId)
                                  .arg(QDateTime::currentMSecsSinceEpoch()));
    if (!QDir().mkpath(m_workDir)) {
        if (error) {
            *error = QStringLiteral("无法创建临时工作目录。");
        }
        return false;
    }

    const QString requestedTemplate = plan->templateId;
    bool cacheHit = loadAnalysisCache(cachePath, plan);
    // 缓存只复用 ASR/语义结果，模板必须始终以本次项目选择为准。
    plan->templateId = requestedTemplate;
    if (cacheHit) {
        if (project.materials.isEmpty()) {
            // 本次没有相关素材：不要复用旧的 B-Roll 语义结果。
            plan->materials.clear();
        } else if (plan->materials.isEmpty()) {
            // 本次新增了素材：旧缓存没有素材理解结果，重新分析。
            cacheHit = false;
        }
    }
    *fromCache = cacheHit;
    if (cacheHit) {
        normalizeSemanticTimes(&plan->semantics, plan->durationMs);
        setStage(StudioData::OralStage::Analyze, StudioData::StageStatus::Done, 100,
                 QStringLiteral("%1 字 · %2 个语义段")
                     .arg(plan->speech.charCount)
                     .arg(plan->semantics.segments.size()));
        addLog(StudioData::OralStage::Analyze,
               QStringLiteral("命中本地分析缓存，跳过重复 ASR 与语义分析"),
               StudioData::Tone::Ok);
        setStage(StudioData::OralStage::Match, StudioData::StageStatus::Running, 25,
                 QStringLiteral("复用素材理解结果"));
        addLog(StudioData::OralStage::Match,
               QStringLiteral("复用 %1 个素材的理解结果")
                   .arg(plan->materials.size()),
               StudioData::Tone::Ok);
    } else {
        SpeechAnalysis speech;
        // 剪口气没有实际剪除时，时间轴未变；即使之后做了不改变时长的
        // 降噪，也可直接复用剪口气阶段的 ASR。
        if (!precomputedSpeech.isEmpty() && allowPrecomputedSpeech) {
            // 剪口气阶段已对同一条视频做过 ASR，直接复用，避免识别两次。
            speech = precomputedSpeech;
            addLog(StudioData::OralStage::Analyze,
                   QStringLiteral("复用剪口气阶段的语音识别结果，跳过重复 ASR"),
                   StudioData::Tone::Ok);
        } else {
            // 语音分析：提取 MP3 → ASR（极速版优先，未开通时自动回退）。
            setStage(StudioData::OralStage::Analyze,
                     StudioData::StageStatus::Running, 18,
                     QStringLiteral("提取口播音轨"));
            const QString audioPath =
                QDir(m_workDir).filePath(QStringLiteral("speech.mp3"));
            if (!FfmpegUtils::extractMp3(plan->sourcePath, audioPath, error)) {
                return false;
            }
            addLog(StudioData::OralStage::Analyze,
                   QStringLiteral("已提取口播音轨，准备提交语音识别"),
                   StudioData::Tone::Info);
            setStage(StudioData::OralStage::Analyze,
                     StudioData::StageStatus::Running, 26,
                     QStringLiteral("提交语音识别"));
            if (!transcribeSpeech(audioPath, asr, capcut, &speech, error)) {
                return false;
            }
        }
        if (!clampSpeechToDuration(&speech, plan->durationMs)) {
            if (error) {
                *error = QStringLiteral("语音识别结果与视频时长不匹配。");
            }
            return false;
        }
        plan->speech = speech;
        addLog(StudioData::OralStage::Analyze,
               QStringLiteral("ASR 识别完成：%1 字 · %2 句 · %3 位说话人")
                   .arg(speech.charCount)
                   .arg(speech.utterances.size())
                   .arg(qMax(1, speech.speakers.size())),
               StudioData::Tone::Ok);
        setStage(StudioData::OralStage::Analyze, StudioData::StageStatus::Running,
                 62, QStringLiteral("语义分析：内容分段与主题提取"));
        addLog(StudioData::OralStage::Analyze,
               QStringLiteral("正在用 %1 做语义分析…").arg(LlmClient::modelName()),
               StudioData::Tone::Info);
        SemanticAnalysis semantics;
        if (!llm->analyzeSemantics(m_request.gatewayBaseUrl, m_request.apiKey,
                                   plan->speech, &semantics, error,
                                   [this](const QString &status) {
                                       addLog(StudioData::OralStage::Analyze,
                                              status, StudioData::Tone::Info);
                                   })) {
            return false;
        }
        normalizeSemanticTimes(&semantics, plan->durationMs);
        plan->semantics = semantics;
        addLog(StudioData::OralStage::Analyze,
               QStringLiteral("划分 %1 个语义段：%2")
                   .arg(semantics.segments.size())
                   .arg([&semantics] {
                       QStringList titles;
                       for (const SemanticSegment &segment : semantics.segments) {
                           titles.append(segment.title);
                       }
                       return titles.join(QStringLiteral(" / "));
                   }()),
               StudioData::Tone::Ai);
        if (!semantics.keywords.isEmpty()) {
            addLog(StudioData::OralStage::Analyze,
                   QStringLiteral("提取关键词：%1")
                       .arg(semantics.keywords.join(QStringLiteral("、"))),
                   StudioData::Tone::Ai);
        }
        setStage(StudioData::OralStage::Analyze, StudioData::StageStatus::Done, 100,
                 QStringLiteral("%1 字 · %2 个语义段")
                     .arg(plan->speech.charCount)
                     .arg(plan->semantics.segments.size()));

        // 素材分析：本地视觉特征 + DeepSeek 画面理解。
        // 升学规划模板不引用外部素材，直接跳过。
        if (!Admissions::isTemplate(plan->templateId)) {
        setStage(StudioData::OralStage::Match, StudioData::StageStatus::Running,
                 10, QStringLiteral("分析相关素材"));
        QVector<MaterialProfile> profiles;
        if (!analyzeMaterialsLocal(project.materials, &profiles, error)) {
            return false;
        }
        setStage(StudioData::OralStage::Match, StudioData::StageStatus::Running,
                 55, QStringLiteral("大模型理解素材画面"));
        QVector<MaterialProfile> analyzed;
        if (profiles.isEmpty()) {
            addLog(StudioData::OralStage::Match,
                   QStringLiteral("未添加相关素材，跳过素材画面理解，按纯口播成片"),
                   StudioData::Tone::Info);
        } else if (!llm->analyzeMaterials(m_request.gatewayBaseUrl,
                                          m_request.apiKey, profiles,
                                          &analyzed, error,
                                          [this](const QString &status) {
                                              addLog(StudioData::OralStage::Match,
                                                     status,
                                                     StudioData::Tone::Info);
                                          })) {
            // 素材理解失败不阻断成片：保留本地特征与默认标签继续。
            addLog(StudioData::OralStage::Match,
                   QStringLiteral("素材画面理解失败，已使用本地特征继续：%1")
                       .arg(error ? *error : QString()),
                   StudioData::Tone::Muted);
            analyzed = profiles;
        }
        plan->materials = analyzed;
        addLog(StudioData::OralStage::Match,
               QStringLiteral("素材理解完成：%1 个素材已建立语义标签")
                   .arg(analyzed.size()),
               StudioData::Tone::Ai);

        }
        QString cacheError;
        if (!saveAnalysisCache(cachePath, *plan, &cacheError)) {
            addLog(StudioData::OralStage::Match,
                   QStringLiteral("分析缓存写入失败：%1").arg(cacheError),
                   StudioData::Tone::Muted);
        }
    }

    // 升学规划模板：只需要逐词时间线，不分析外部素材、不规划 B-Roll。
    if (Admissions::isTemplate(plan->templateId)) {
        const Admissions::Plan admissions =
            Admissions::build(plan->speech);
        plan->templateData = admissions.toJson();
        m_run.subtitleCount = admissions.texts.size();
        m_run.totalSubtitles = admissions.texts.size();
        m_run.matchedMaterials = 0;
        m_run.previewCaption = admissions.texts.isEmpty()
                                   ? QString()
                                   : admissions.texts.first().text;
        m_run.previewKeywords.clear();
        addLog(StudioData::OralStage::Match,
               QStringLiteral("升学规划模板：%1 段画面 · %2 条文本 · %3 条音频")
                   .arg(admissions.v1.size())
                   .arg(admissions.texts.size())
                   .arg(admissions.audios.size()),
               StudioData::Tone::Ok);
        setStage(StudioData::OralStage::Match, StudioData::StageStatus::Done,
                 100, QStringLiteral("%1 段 · %2 条文本")
                          .arg(admissions.v1.size())
                          .arg(admissions.texts.size()));
        return true;
    }

    // 镜头规划：缓存命中时也按当前密度/转场设置重新规划。
    setStage(StudioData::OralStage::Match, StudioData::StageStatus::Running,
             cacheHit ? 45 : 70, QStringLiteral("规划 B-Roll 镜头"));
    const int targetCount =
        brollCountForDensity(densityFromStudio(project.density));
    QVector<Shot> llmShots;
    QString shotError;
    if (plan->materials.isEmpty()) {
        addLog(StudioData::OralStage::Match,
               QStringLiteral("没有相关素材，本次成片不插入 B-Roll"),
               StudioData::Tone::Info);
    } else if (!llm->planShots(m_request.gatewayBaseUrl, m_request.apiKey,
                               plan->speech, plan->semantics, plan->materials,
                               targetCount, &llmShots, &shotError,
                               [this](const QString &status) {
                                   addLog(StudioData::OralStage::Match, status,
                                          StudioData::Tone::Info);
                               })) {
        addLog(StudioData::OralStage::Match,
               QStringLiteral("大模型镜头规划失败，改用本地语义匹配：%1")
                   .arg(shotError),
               StudioData::Tone::Muted);
    }
    plan->shots = buildShotPlan(plan->speech, plan->semantics, plan->materials,
                                targetCount, densityFromStudio(project.density),
                                llmShots, project.transitions);
    addLog(StudioData::OralStage::Match,
           QStringLiteral("镜头规划完成：%1 处 B-Roll%2")
               .arg(plan->shots.shots.size())
               .arg(project.transitions ? QStringLiteral(" · 动态转场")
                                        : QString()),
           StudioData::Tone::Ok);

    // 字幕系统：关键词高亮、字号与安全区随画布自适应。
    plan->subtitles = buildSubtitles(plan->speech, plan->semantics,
                                     presetFromStudio(project.subtitleStyle),
                                     plan->canvas, project.titleFx);
    m_run.previewCaption = plan->semantics.title.isEmpty()
        ? (plan->subtitles.cues.isEmpty() ? QString()
                                          : plan->subtitles.cues.first().text)
        : plan->semantics.title;
    m_run.previewKeywords = plan->semantics.keywords.mid(0, 4);
    m_run.matchedMaterials = qMin(8, int(plan->materials.size()));
    m_run.subtitleCount = plan->subtitles.cues.size();
    m_run.totalSubtitles = plan->subtitles.cues.size();
    addLog(StudioData::OralStage::Match,
           QStringLiteral("字幕系统：%1 条 · %2")
               .arg(plan->subtitles.cues.size())
               .arg(subtitlePresetName(plan->subtitles.preset)),
           StudioData::Tone::Ai);

    setStage(StudioData::OralStage::Match, StudioData::StageStatus::Done, 100,
             QStringLiteral("%1 个素材 · %2 处插入")
                 .arg(plan->materials.size())
                 .arg(plan->shots.shots.size()));
    return true;
}

/* ------------------------------------------------------------------ */
/* 音频系统                                                             */
/* ------------------------------------------------------------------ */

bool PipelineService::buildAudioPlan(const EditPlan &plan, AudioPlan *audio,
                                     AudioAssetsClient *assets, LlmClient *llm,
                                     QString *error)
{
    if (!audio || !assets || !llm) {
        if (error) {
            *error = QStringLiteral("音频系统未初始化。");
        }
        return false;
    }
    audio->bgmEnabled = m_request.project.bgm;
    audio->sfxEnabled = m_request.project.sfx;

    // BGM：随机取一首，短于成片时循环；音量压到 0.12 给口播让位。
    if (audio->bgmEnabled) {
        BgmTrack track;
        QString bgmError;
        if (assets->randomBgm(&track, &bgmError)) {
            qint64 durationMs = track.durationMs;
            if (durationMs <= 0) {
                FfmpegUtils::mediaDurationMs(track.url, &durationMs);
            }
            if (durationMs > 0) {
                audio->bgm.kind = AudioKind::Bgm;
                audio->bgm.resourceId = track.resourceId;
                audio->bgm.name = track.name;
                audio->bgm.url = track.url;
                audio->bgm.durationMs = durationMs;
                audio->bgm.startMs = 0;
                audio->bgm.endMs = plan.durationMs;
                audio->bgm.volume = kBgmVolume;
                audio->bgm.loop = true;
                addLog(StudioData::OralStage::Compose,
                       QStringLiteral("匹配 BGM：%1 · 音量 %2 · 人声优先")
                           .arg(track.name)
                           .arg(kBgmVolume, 0, 'f', 2),
                       StudioData::Tone::Info);
            } else {
                addLog(StudioData::OralStage::Compose,
                       QStringLiteral("BGM「%1」时长未知，已跳过").arg(track.name),
                       StudioData::Tone::Muted);
            }
        } else {
            addLog(StudioData::OralStage::Compose,
                   QStringLiteral("背景音乐未获取，已跳过：%1").arg(bgmError),
                   StudioData::Tone::Muted);
        }
    }

    // 音效：先用大模型稀疏选点；失败时按重点句与片头做本地兜底。
    if (audio->sfxEnabled && !plan.subtitles.cues.isEmpty()) {
        QVector<SfxAsset> sfxAssets;
        QString assetError;
        if (!assets->listSfx(&sfxAssets, &assetError)) {
            addLog(StudioData::OralStage::Compose,
                   QStringLiteral("音效素材获取失败：%1").arg(assetError),
                   StudioData::Tone::Muted);
        } else {
            const QVector<ResolvedSfx> resolved = resolveSfx(sfxAssets);
            if (resolved.isEmpty()) {
                addLog(StudioData::OralStage::Compose,
                       QStringLiteral("音效素材目录为空"), StudioData::Tone::Muted);
            } else {
                QVector<SfxCategoryHint> hints;
                for (const ResolvedSfx &sfx : resolved) {
                    hints.append({sfx.name, sfx.usageHint});
                }
                QVector<int> categories;
                QString sfxError;
                const bool selected = llm->selectSfx(
                    m_request.gatewayBaseUrl, m_request.apiKey,
                    plan.subtitles.cues, hints, &categories, &sfxError,
                    [this](const QString &status) {
                        addLog(StudioData::OralStage::Compose, status,
                               StudioData::Tone::Info);
                    });
                if (selected) {
                    for (int index = 0;
                         index < categories.size()
                         && index < plan.subtitles.cues.size();
                         ++index) {
                        const int category = categories.at(index);
                        if (category < 0 || category >= resolved.size()) {
                            continue;
                        }
                        const ResolvedSfx &sfx = resolved.at(category);
                        AudioCue cue;
                        cue.kind = AudioKind::Sfx;
                        cue.resourceId = sfx.resourceId;
                        cue.name = sfx.name;
                        cue.url = sfx.url;
                        cue.startMs = plan.subtitles.cues.at(index).startMs;
                        cue.endMs = cue.startMs + sfx.durationMs;
                        cue.durationMs = sfx.durationMs;
                        cue.volume = kSfxVolume;
                        if (cue.endMs > plan.durationMs) {
                            continue;
                        }
                        if (!overlapsAny(cue, audio->sfx)) {
                            audio->sfx.append(cue);
                        }
                        if (audio->sfx.size() >= kMaxSfxCount) {
                            break;
                        }
                    }
                } else {
                    addLog(StudioData::OralStage::Compose,
                           QStringLiteral("音效选点失败，改用重点句兜底：%1")
                               .arg(sfxError),
                           StudioData::Tone::Muted);
                }

                // 兜底：模型未选或选得很少时，给重点句与片头补少量音效。
                const auto findByName = [&resolved](const QString &name) {
                    for (const ResolvedSfx &sfx : resolved) {
                        if (sfx.name == name) {
                            return sfx;
                        }
                    }
                    return ResolvedSfx();
                };
                if (audio->sfx.size() < 3) {
                    const ResolvedSfx accent =
                        findByName(QStringLiteral("字幕音效-嘭"));
                    for (const SubtitleCue &cue : plan.subtitles.cues) {
                        if (!cue.emphasis || accent.url.isEmpty()) {
                            continue;
                        }
                        AudioCue item;
                        item.kind = AudioKind::Sfx;
                        item.resourceId = accent.resourceId;
                        item.name = accent.name;
                        item.url = accent.url;
                        item.startMs = cue.startMs;
                        item.endMs = cue.startMs + accent.durationMs;
                        item.durationMs = accent.durationMs;
                        item.volume = kSfxVolume;
                        if (item.endMs <= plan.durationMs
                            && !overlapsAny(item, audio->sfx)) {
                            audio->sfx.append(item);
                        }
                        if (audio->sfx.size() >= 3) {
                            break;
                        }
                    }
                }
                if (audio->sfx.isEmpty()) {
                    const ResolvedSfx intro =
                        findByName(QStringLiteral("开篇提示水滴声"));
                    if (!intro.url.isEmpty() && plan.durationMs > 1500) {
                        AudioCue item;
                        item.kind = AudioKind::Sfx;
                        item.resourceId = intro.resourceId;
                        item.name = intro.name;
                        item.url = intro.url;
                        item.startMs = 300;
                        item.endMs = qMin(plan.durationMs,
                                          300 + intro.durationMs);
                        item.durationMs = intro.durationMs;
                        item.volume = kSfxVolume;
                        audio->sfx.append(item);
                    }
                }
            }
        }
        if (!audio->sfx.isEmpty()) {
            addLog(StudioData::OralStage::Compose,
                   QStringLiteral("音频系统：%1 处音效已排入时间线")
                       .arg(audio->sfx.size()),
                   StudioData::Tone::Info);
        }
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* 3. 合成阶段                                                          */
/* ------------------------------------------------------------------ */

bool PipelineService::composeDraft(EditPlan *plan, CapCutClient *capcut,
                                   HttpClient *http, const QString &workDir,
                                   CapCutDraft *draft, QString *error)
{
    if (!plan || !capcut || !draft) {
        if (error) {
            *error = QStringLiteral("合成阶段参数无效。");
        }
        return false;
    }
    if (Admissions::isTemplate(plan->templateId)) {
        return composeAdmissionsDraft(plan, capcut, http, workDir, draft, error);
    }
    setStage(StudioData::OralStage::Compose, StudioData::StageStatus::Running,
             20, QStringLiteral("创建剪映草稿"));
    if (!capcut->createDraft(plan->canvas.width, plan->canvas.height, draft,
                             error)) {
        return false;
    }
    addLog(StudioData::OralStage::Compose,
           QStringLiteral("已创建剪映草稿：%1×%2")
               .arg(plan->canvas.width)
               .arg(plan->canvas.height),
           StudioData::Tone::Info);

    // 口播视频：整段放在 V1，保留原声；B-Roll 覆盖在其上方。
    // 上传后的临时地址同样有时效，每次成片都重新上传，不跨任务复用旧 URL。
    setStage(StudioData::OralStage::Compose, StudioData::StageStatus::Running,
             28, QStringLiteral("上传口播视频"));
    addLog(StudioData::OralStage::Compose,
           QStringLiteral("正在上传口播视频（%1）…")
               .arg(formatFileSize(QFileInfo(plan->sourcePath).size())),
           StudioData::Tone::Info);
    QString sourceUrl;
    if (!capcut->uploadFile(plan->sourcePath, m_request.apiKey, &sourceUrl,
                            error)) {
        return false;
    }
    CapCutVideo sourceVideo;
    sourceVideo.url = sourceUrl;
    sourceVideo.width = plan->sourceWidth;
    sourceVideo.height = plan->sourceHeight;
    sourceVideo.startUs = 0;
    sourceVideo.endUs = plan->durationMs * 1000;
    sourceVideo.volume = 1.0;
    const double scale = qBound(
        0.1, coverScale(plan->sourceWidth, plan->sourceHeight,
                        plan->canvas.width, plan->canvas.height),
        5.0);
    QStringList sourceSegments;
    if (!capcut->addVideos(*draft, {sourceVideo}, scale, scale, 1.0, 0, 0,
                           &sourceSegments, error)) {
        return false;
    }
    addLog(StudioData::OralStage::Compose,
           QStringLiteral("口播视频已写入 V1 轨"), StudioData::Tone::Ok);

    // B-Roll：视频与图片各自一条轨，覆盖在口播上方。
    setStage(StudioData::OralStage::Compose, StudioData::StageStatus::Running,
             42, QStringLiteral("预处理并写入 B-Roll"));
    addBrollTracks(plan, capcut, *draft, workDir, error);

    // 封面：口播首帧图生图生成海报，压在最上层，覆盖片头 10 毫秒。
    setStage(StudioData::OralStage::Compose, StudioData::StageStatus::Running,
             58, QStringLiteral("生成封面海报"));
    addCoverTrack(plan, capcut, *draft, workDir, http);

    // 字幕：标题花字单独一条轨，正文关键词高亮。
    setStage(StudioData::OralStage::Compose, StudioData::StageStatus::Running,
             68, QStringLiteral("写入字幕轨道"));
    if (!addSubtitleTracks(*plan, capcut, *draft, error)) {
        return false;
    }

    // 音频：先音效后 BGM，保证口播、音效、BGM 三层清晰。
    setStage(StudioData::OralStage::Compose, StudioData::StageStatus::Running,
             84, QStringLiteral("写入音频轨道"));
    addAudioTracks(plan, capcut, http, *draft, error);
    return true;
}

bool PipelineService::composeAdmissionsDraft(EditPlan *plan,
                                            CapCutClient *capcut,
                                            HttpClient *http,
                                            const QString &workDir,
                                            CapCutDraft *draft, QString *error)
{
    if (!plan || !capcut || !draft || plan->templateData.isEmpty()) {
        if (error) {
            *error = QStringLiteral("升学规划剪辑计划无效。");
        }
        return false;
    }
    Admissions::Plan layout =
        Admissions::Plan::fromJson(plan->templateData);
    if (layout.v1.isEmpty()) {
        if (error) {
            *error = QStringLiteral("升学规划剪辑计划没有视频分段。");
        }
        return false;
    }

    setStage(StudioData::OralStage::Compose, StudioData::StageStatus::Running,
             20, QStringLiteral("创建剪映草稿"));
    if (!capcut->createDraft(layout.canvasWidth, layout.canvasHeight, draft,
                             error)) {
        return false;
    }
    addLog(StudioData::OralStage::Compose,
           QStringLiteral("已创建升学规划草稿：%1×%2")
               .arg(layout.canvasWidth)
               .arg(layout.canvasHeight),
           StudioData::Tone::Info);

    const QString workRoot = QDir(workDir).filePath(QStringLiteral("admissions"));
    if (!QDir().mkpath(workRoot)) {
        if (error) {
            *error = QStringLiteral("无法创建升学规划工作目录。");
        }
        return false;
    }

    // 1. 按 V1 分段裁片：capcut-mate 的 add_videos 只能从素材开头播放，
    //    因此每段都先裁成独立文件，再按目标时间落轨。
    setStage(StudioData::OralStage::Compose, StudioData::StageStatus::Running,
             26, QStringLiteral("裁剪口播分段"));
    QStringList v1Urls;
    v1Urls.reserve(layout.v1.size());
    for (int i = 0; i < layout.v1.size(); ++i) {
        const Admissions::VideoSegment &segment = layout.v1.at(i);
        const QString cutPath = QDir(workRoot).filePath(
            QStringLiteral("v1_%1.mp4").arg(i, 2, 10, QLatin1Char('0')));
        const qint64 startUs = segment.startUs >= 0
                                   ? segment.startUs
                                   : segment.startMs * 1000;
        const qint64 durationUs = segment.durationUs >= 0
                                      ? segment.durationUs
                                      : segment.durationMs * 1000;
        if (!FfmpegUtils::cutClip(plan->sourcePath, startUs / 1000,
                                  (startUs + durationUs) / 1000, cutPath,
                                  error)) {
            return false;
        }
        QString url;
        if (!capcut->uploadFile(cutPath, m_request.apiKey, &url, error)) {
            return false;
        }
        v1Urls.append(url);
    }
    addLog(StudioData::OralStage::Compose,
           QStringLiteral("已裁剪并上传 %1 段口播").arg(v1Urls.size()),
           StudioData::Tone::Ok);

    // 2. 按「缩放 + 位移」分组写入 V1；同一组共用接口级参数。
    struct VideoGroup
    {
        double sx = 1.0;
        double tx = 0.0;
        double ty = 0.0;
        QVector<int> indices;
    };
    QVector<VideoGroup> v1Groups;
    for (int i = 0; i < layout.v1.size(); ++i) {
        const Admissions::VideoSegment &segment = layout.v1.at(i);
        VideoGroup *group = nullptr;
        for (VideoGroup &candidate : v1Groups) {
            if (qAbs(candidate.sx - segment.scaleX) < 0.0001
                && qAbs(candidate.tx - segment.transformX) < 0.0001
                && qAbs(candidate.ty - segment.transformY) < 0.0001) {
                group = &candidate;
                break;
            }
        }
        if (!group) {
            v1Groups.append(VideoGroup{segment.scaleX, segment.transformX,
                                       segment.transformY, {}});
            group = &v1Groups.last();
        }
        group->indices.append(i);
    }

    QHash<int, QString> v1SegmentIds;
    for (const VideoGroup &group : v1Groups) {
        QVector<CapCutVideo> videos;
        for (int index : group.indices) {
            const Admissions::VideoSegment &segment = layout.v1.at(index);
            CapCutVideo video;
            video.url = v1Urls.at(index);
            video.width = plan->sourceWidth;
            video.height = plan->sourceHeight;
            video.startUs = segment.startUs >= 0
                                   ? segment.startUs
                                   : segment.startMs * 1000;
            video.endUs = video.startUs
                          + (segment.durationUs >= 0
                                 ? segment.durationUs
                                 : segment.durationMs * 1000);
            video.volume = 1.0;
            videos.append(video);
        }
        QStringList ids;
        if (!capcut->addVideos(*draft, videos, group.sx, group.sx, 1.0,
                               qRound(group.tx * layout.canvasWidth),
                               qRound(group.ty * layout.canvasHeight), &ids,
                               error)) {
            return false;
        }
        if (ids.size() != group.indices.size()) {
            if (error) {
                *error = QStringLiteral("口播分段落轨数量与计划不一致。");
            }
            return false;
        }
        for (int i = 0; i < group.indices.size(); ++i) {
            v1SegmentIds.insert(group.indices.at(i), ids.at(i));
        }
    }

    // 关键帧与圆形遮罩。
    QVector<CapCutKeyframe> keyframes;
    // capcut-mate 的 add_masks 把 X/Y/width/height 当作素材像素，再按素材
    // 尺寸归一化写入草稿（X/(素材宽/2)、Y/(素材高/2)、width/素材宽、
    // height/素材高）。升学规划模板里的圆形遮罩配置（centerX/centerY/
    // width/height）正是参考草稿的这套归一化值，所以换算必须用素材尺寸；
    // 用画布尺寸会让 1080×1920 素材上的遮罩中心翻倍偏移，人脸被挤出圆形。
    // 以切片文件的实际尺寸为准：ffmpeg 重编码会应用旋转元数据，与源文件
    // 探测值可能不同，capcut-mate 也按上传后的文件探测尺寸。
    int materialWidth = plan->sourceWidth;
    int materialHeight = plan->sourceHeight;
    const QString firstCutPath = QDir(workRoot).filePath(
        QStringLiteral("v1_%1.mp4").arg(0, 2, 10, QLatin1Char('0')));
    int cutWidth = 0;
    int cutHeight = 0;
    if (FfmpegUtils::videoSize(firstCutPath, &cutWidth, &cutHeight)
        && cutWidth > 0 && cutHeight > 0) {
        materialWidth = cutWidth;
        materialHeight = cutHeight;
    }
    if (materialWidth <= 0) {
        materialWidth = layout.canvasWidth;
    }
    if (materialHeight <= 0) {
        materialHeight = layout.canvasHeight;
    }
    for (int i = 0; i < layout.v1.size(); ++i) {
        const Admissions::VideoSegment &segment = layout.v1.at(i);
        const QString id = v1SegmentIds.value(i);
        for (const Admissions::KeyframeTrack &track : segment.keyframes) {
            for (const Admissions::KeyframePoint &point : track.points) {
                CapCutKeyframe keyframe;
                keyframe.segmentId = id;
                keyframe.property = track.property;
                keyframe.offsetUs =
                    point.offsetUs >= 0 ? point.offsetUs : point.offsetMs * 1000;
                keyframe.value = point.value;
                keyframes.append(keyframe);
            }
        }
        if (segment.mask.enabled) {
            if (!capcut->addMasks(
                    *draft, {id}, segment.mask.name,
                    qRound(segment.mask.centerX * materialWidth / 2.0),
                    qRound(segment.mask.centerY * materialHeight / 2.0),
                    qRound(segment.mask.width * materialWidth),
                    qRound(segment.mask.height * materialHeight), 0, false,
                    error)) {
                return false;
            }
            addLog(StudioData::OralStage::Compose,
                   QStringLiteral("已写入圆形画中画遮罩"),
                   StudioData::Tone::Info);
        }
    }
    if (!keyframes.isEmpty()
        && !capcut->addKeyframes(*draft, keyframes, error)) {
        return false;
    }
    addLog(StudioData::OralStage::Compose,
           QStringLiteral("已写入 V1 轨：%1 段 · %2 个关键帧")
               .arg(layout.v1.size())
               .arg(keyframes.size()),
           StudioData::Tone::Ok);

    // 3. V2：钩子/强调段复制一层（静音），与参考草稿一致。
    if (!layout.v2.isEmpty()) {
        QHash<QString, QString> urlByRange;
        for (int i = 0; i < layout.v1.size(); ++i) {
            urlByRange.insert(QStringLiteral("%1|%2")
                                  .arg(layout.v1.at(i).startMs)
                                  .arg(layout.v1.at(i).durationMs),
                              v1Urls.at(i));
        }
        QVector<VideoGroup> groups;
        QVector<QString> v2Urls;
        for (int i = 0; i < layout.v2.size(); ++i) {
            const Admissions::VideoSegment &segment = layout.v2.at(i);
            v2Urls.append(urlByRange.value(
                QStringLiteral("%1|%2").arg(segment.startMs)
                    .arg(segment.durationMs)));
            VideoGroup *group = nullptr;
            for (VideoGroup &candidate : groups) {
                if (qAbs(candidate.sx - segment.scaleX) < 0.0001
                    && qAbs(candidate.tx - segment.transformX) < 0.0001
                    && qAbs(candidate.ty - segment.transformY) < 0.0001) {
                    group = &candidate;
                    break;
                }
            }
            if (!group) {
                groups.append(VideoGroup{segment.scaleX, segment.transformX,
                                         segment.transformY, {}});
                group = &groups.last();
            }
            group->indices.append(i);
        }
        QHash<int, QString> v2SegmentIds;
        for (const VideoGroup &group : groups) {
            QVector<CapCutVideo> videos;
            for (int index : group.indices) {
                const Admissions::VideoSegment &segment = layout.v2.at(index);
                CapCutVideo video;
                video.url = v2Urls.at(index);
                video.width = plan->sourceWidth;
                video.height = plan->sourceHeight;
                video.startUs = segment.startUs >= 0
                                       ? segment.startUs
                                       : segment.startMs * 1000;
                video.endUs = video.startUs
                              + (segment.durationUs >= 0
                                     ? segment.durationUs
                                     : segment.durationMs * 1000);
                video.volume = 0.001;
                videos.append(video);
            }
            QStringList ids;
            if (!capcut->addVideos(*draft, videos, group.sx, group.sx, 1.0,
                                   qRound(group.tx * layout.canvasWidth),
                                   qRound(group.ty * layout.canvasHeight), &ids,
                                   error)) {
                return false;
            }
            for (int i = 0; i < group.indices.size(); ++i) {
                v2SegmentIds.insert(group.indices.at(i), ids.at(i));
            }
        }
        QVector<CapCutKeyframe> v2Keyframes;
        for (int i = 0; i < layout.v2.size(); ++i) {
            const Admissions::VideoSegment &segment = layout.v2.at(i);
            for (const Admissions::KeyframeTrack &track : segment.keyframes) {
                for (const Admissions::KeyframePoint &point : track.points) {
                    CapCutKeyframe keyframe;
                    keyframe.segmentId = v2SegmentIds.value(i);
                    keyframe.property = track.property;
                    keyframe.offsetUs =
                    point.offsetUs >= 0 ? point.offsetUs : point.offsetMs * 1000;
                    keyframe.value = point.value;
                    v2Keyframes.append(keyframe);
                }
            }
        }
        if (!v2Keyframes.isEmpty()
            && !capcut->addKeyframes(*draft, v2Keyframes, error)) {
            return false;
        }
        addLog(StudioData::OralStage::Compose,
               QStringLiteral("已写入 V2 轨：%1 段强调画面")
                   .arg(layout.v2.size()),
               StudioData::Tone::Info);
    }

    // 3.5 装饰层：V2/V3 的复合片段（内置气泡贴图）与白色卡片。
    if (!layout.decor.isEmpty()) {
        QString whiteImageUrl;
        const QString whiteImagePath =
            QDir(workRoot).filePath(QStringLiteral("decor_white.png"));
        bool hasImage = false;
        for (const Admissions::DecorSegment &segment : layout.decor) {
            if (segment.image) {
                hasImage = true;
                break;
            }
        }
        if (hasImage) {
            QImage white(739, 1007, QImage::Format_RGB32);
            white.fill(Qt::white);
            if (!white.save(whiteImagePath, "PNG")) {
                if (error) {
                    *error = QStringLiteral("无法生成装饰白色卡片。");
                }
                return false;
            }
            if (!capcut->uploadFile(whiteImagePath, m_request.apiKey,
                                    &whiteImageUrl, error)) {
                return false;
            }
        }
        for (int i = 0; i < layout.decor.size(); ++i) {
            const Admissions::DecorSegment &segment = layout.decor.at(i);
            const int tx = qRound(segment.transformX * layout.canvasWidth);
            const int ty = qRound(segment.transformY * layout.canvasHeight);
            if (!segment.overlay.isEmpty()) {
                // 复合片段用内置气泡贴图复现：贴图已按参考草稿的最终位置
                // 烘焙到整幅画布上，直接居中铺满即可。
                const QString assetPath = QDir(workRoot).filePath(
                    QFileInfo(segment.overlay).fileName());
                QFile::remove(assetPath);
                if (!QFile::copy(QStringLiteral(":/") + segment.overlay,
                                 assetPath)) {
                    if (error) {
                        *error = QStringLiteral("无法读取内置气泡贴图。");
                    }
                    return false;
                }
                QString url;
                if (!capcut->uploadFile(assetPath, m_request.apiKey, &url,
                                        error)) {
                    return false;
                }
                CapCutImage image;
                image.url = url;
                image.width = layout.canvasWidth;
                image.height = layout.canvasHeight;
                image.startUs = segment.startUs;
                image.endUs = segment.startUs + segment.durationUs;
                QStringList ids;
                if (!capcut->addImages(*draft, {image}, 1.0, 0, 0, &ids,
                                       error)) {
                    return false;
                }
                continue;
            }
            if (segment.image) {
                CapCutImage image;
                image.url = whiteImageUrl;
                image.width = 739;
                image.height = 1007;
                image.startUs = segment.startUs;
                image.endUs = segment.startUs + segment.durationUs;
                image.inAnimation = segment.animation;
                image.inAnimationDurationUs = segment.animationUs;
                QStringList ids;
                if (!capcut->addImages(*draft, {image}, segment.scale, tx, ty,
                                       &ids, error)) {
                    return false;
                }
            } else {
                const QString cutPath = QDir(workRoot).filePath(
                    QStringLiteral("decor_%1.mp4").arg(i));
                if (!cutSilentVideo(plan->sourcePath,
                                    segment.startUs / 1000,
                                    (segment.startUs + segment.durationUs)
                                        / 1000,
                                    cutPath, error)) {
                    return false;
                }
                QString url;
                if (!capcut->uploadFile(cutPath, m_request.apiKey, &url,
                                        error)) {
                    return false;
                }
                CapCutVideo video;
                video.url = url;
                video.width = plan->sourceWidth;
                video.height = plan->sourceHeight;
                video.startUs = segment.startUs;
                video.endUs = segment.startUs + segment.durationUs;
                video.volume = 1.0;
                QStringList ids;
                if (!capcut->addVideos(*draft, {video}, segment.scale,
                                       segment.scale, 0.0, tx, ty, &ids,
                                       error)) {
                    return false;
                }
            }
        }
        addLog(StudioData::OralStage::Compose,
               QStringLiteral("已写入 %1 段装饰层（气泡贴图 + 白色卡片）")
                   .arg(layout.decor.size()),
               StudioData::Tone::Info);
    }

    // 4. 文本：按字体/颜色/位置/旋转/缩放的组合分组，每组一条文本轨。
    setStage(StudioData::OralStage::Compose, StudioData::StageStatus::Running,
             62, QStringLiteral("写入标题、字幕与关键词"));
    struct TextGroup
    {
        QString font;
        QString color;
        double x = 0.0;
        double y = 0.0;
        double rotation = 0.0;
        double scale = 1.0;
        bool italic = false;
        bool bold = false;
        bool glow = false;
        bool hasShadow = true;
        double shadowAlpha = 0.35;
        double shadowDiffuse = 7.73;
        double shadowDistance = 5.0;
        double shadowAngle = -45.0;
        int alignment = 1;
        double lineSpacing = -1.0;
        double lineMaxWidth = 1.0;
        bool hasBackground = false;
        QString backgroundColor;
        double backgroundAlpha = 1.0;
        QVector<const Admissions::TextCue *> cues;
        qint64 firstStartMs = 0;
    };
    QVector<TextGroup> textGroups;
    for (const Admissions::TextCue &cue : layout.texts) {
        TextGroup *group = nullptr;
        for (TextGroup &candidate : textGroups) {
            if (candidate.font == cue.font && candidate.color == cue.color
                && qAbs(candidate.x - cue.x) < 0.0001
                && qAbs(candidate.y - cue.y) < 0.0001
                && qAbs(candidate.rotation - cue.rotation) < 0.0001
                && qAbs(candidate.scale - cue.scale) < 0.0001
                && candidate.italic == cue.italic
                && candidate.bold == cue.bold
                && candidate.glow == cue.glow
                && candidate.hasShadow == cue.shadow
                && qAbs(candidate.shadowAlpha - cue.shadowAlpha) < 0.0001
                && qAbs(candidate.shadowDiffuse - cue.shadowDiffuse) < 0.0001
                && qAbs(candidate.shadowDistance - cue.shadowDistance) < 0.0001
                && qAbs(candidate.shadowAngle - cue.shadowAngle) < 0.0001
                && candidate.alignment == cue.alignment
                && qAbs(candidate.lineSpacing - cue.lineSpacing) < 0.0001
                && qAbs(candidate.lineMaxWidth - cue.lineMaxWidth) < 0.0001
                && candidate.hasBackground == cue.hasBackground
                && candidate.backgroundColor == cue.backgroundColor
                && qAbs(candidate.backgroundAlpha - cue.backgroundAlpha)
                       < 0.0001) {
                group = &candidate;
                break;
            }
        }
        if (!group) {
            textGroups.append(TextGroup{cue.font, cue.color, cue.x, cue.y,
                                        cue.rotation, cue.scale, cue.italic,
                                        cue.bold, cue.glow, cue.shadow,
                                        cue.shadowAlpha, cue.shadowDiffuse,
                                        cue.shadowDistance, cue.shadowAngle,
                                        cue.alignment, cue.lineSpacing,
                                        cue.lineMaxWidth, cue.hasBackground,
                                        cue.backgroundColor,
                                        cue.backgroundAlpha, {}, cue.startMs});
            group = &textGroups.last();
        }
        group->cues.append(&cue);
        group->firstStartMs = qMin(group->firstStartMs, cue.startMs);
    }
    std::sort(textGroups.begin(), textGroups.end(),
              [](const TextGroup &left, const TextGroup &right) {
                  return left.firstStartMs < right.firstStartMs;
              });
    for (const TextGroup &group : textGroups) {
        CapCutCaptionStyle style;
        style.font = group.font;
        style.fontSize =
            qMax(1, qRound(group.cues.first()->fontSize));
        style.textColor = group.color;
        style.alignment = group.alignment;
        style.transformX = group.x * layout.canvasWidth;
        style.transformY = group.y * layout.canvasHeight;
        style.bold = group.bold;
        style.italic = group.italic;
        style.scale = group.scale;
        style.hasShadow = group.hasShadow;
        style.shadowAlpha = group.shadowAlpha;
        style.shadowDiffuse = group.shadowDiffuse;
        style.shadowDistance = group.shadowDistance;
        style.shadowAngle = group.shadowAngle;
        style.lineSpacing = group.lineSpacing;
        style.lineMaxWidth = 1.0;
        style.hasBackground = group.hasBackground;
        style.backgroundColor = group.backgroundColor;
        style.backgroundAlpha = group.backgroundAlpha;
        // 参考草稿的文字背景使用剪映默认几何（直角、宽高 0.14）。
        style.backgroundRoundRadius = 0.0;
        style.backgroundHeight = 0.14;
        style.backgroundWidth = 0.14;
        QVector<CapCutRichCaption> captions;
        for (const Admissions::TextCue *cue : group.cues) {
            CapCutRichCaption caption;
            caption.startUs = cue->startUs >= 0 ? cue->startUs
                                                : cue->startMs * 1000;
            caption.endUs = caption.startUs
                            + (cue->durationUs >= 0
                                   ? cue->durationUs
                                   : cue->durationMs * 1000);
            caption.text = cue->text;
            caption.fontSize = qMax(1, qRound(cue->fontSize));
            for (const Admissions::TextCue::Animation &animation :
                 cue->animations) {
                if (animation.type == QLatin1String("in")) {
                    caption.inAnimation = animation.name;
                    caption.inAnimationDurationUs = animation.durationUs;
                } else if (animation.type == QLatin1String("out")) {
                    caption.outAnimation = animation.name;
                    caption.outAnimationDurationUs = animation.durationUs;
                } else if (animation.type == QLatin1String("loop")) {
                    caption.loopAnimation = animation.name;
                    caption.loopAnimationDurationUs = animation.durationUs;
                }
            }
            if (cue->bubble) {
                caption.bubble = QStringLiteral("720192:6824371748159361549");
            }
            caption.fixedWidth = cue->fixedWidth;
            caption.autoWrapping = cue->autoWrapping ? 1 : 0;
            captions.append(caption);
        }
        QStringList ids;
        if (!capcut->addRichCaptions(*draft, captions, style,
                                     group.glow ? QStringLiteral("轮廓光")
                                                : QString(),
                                     &ids, error)) {
            return false;
        }
        // capcut-mate 的字幕接口没有 rotation 参数，只能用 0ms 旋转关键帧
        // 复现参考草稿的 -10°；scale 已通过接口级 scale_x/scale_y 写入。
        if (qAbs(group.rotation) > 0.0001) {
            QVector<CapCutKeyframe> keyframes;
            for (const QString &id : ids) {
                CapCutKeyframe rotation;
                rotation.segmentId = id;
                rotation.property = QStringLiteral("KFTypeRotation");
                rotation.offsetUs = 0;
                rotation.value = group.rotation;
                keyframes.append(rotation);
            }
            if (!capcut->addKeyframes(*draft, keyframes, error)) {
                return false;
            }
        }
    }
    addLog(StudioData::OralStage::Compose,
           QStringLiteral("已写入 %1 条文本片段（%2 条文本轨）")
               .arg(layout.texts.size())
               .arg(textGroups.size()),
           StudioData::Tone::Ok);

    // 5. 音频：通过素材服务 AK/SK 按资源 ID 取签名地址，裁剪后写入 4 条音轨。
    setStage(StudioData::OralStage::Compose, StudioData::StageStatus::Running,
             84, QStringLiteral("获取 BGM 与音效"));
    struct UploadedAudio
    {
        Admissions::AudioSegment segment;
        QString url;
    };
    QVector<QVector<UploadedAudio>> audioGroups(4);
    const QString audioWorkDir = QDir(workRoot).filePath(QStringLiteral("audio"));
    if (!QDir().mkpath(audioWorkDir)) {
        if (error) {
            *error = QStringLiteral("无法创建音频工作目录。");
        }
        return false;
    }
    AudioAssetsClient assets(http);
    for (int i = 0; i < layout.audios.size(); ++i) {
        const Admissions::AudioSegment &segment = layout.audios.at(i);
        if (segment.resourceId.isEmpty()) {
            addLog(StudioData::OralStage::Compose,
                   QStringLiteral("模板音频「%1」缺少资源 ID，已跳过")
                       .arg(segment.name),
                   StudioData::Tone::Muted);
            continue;
        }
        QString signedUrl;
        if (!assets.resourceUrl(segment.resourceId, &signedUrl, error)) {
            addLog(StudioData::OralStage::Compose,
                   QStringLiteral("获取模板音频「%1」失败：%2")
                       .arg(segment.name, error ? *error : QString()),
                   StudioData::Tone::Muted, false);
            return false;
        }
        QString suffix = QFileInfo(QUrl(signedUrl).path()).suffix().toLower();
        if (suffix.isEmpty()) {
            suffix = QStringLiteral("mp3");
        }
        const QString localPath =
            QDir(audioWorkDir)
                .filePath(QStringLiteral("%1_%2.%3")
                              .arg(segment.resourceId)
                              .arg(i, 2, 10, QLatin1Char('0'))
                              .arg(suffix));
        if (!http->downloadToFile(QUrl(signedUrl), localPath, error, 300000)) {
            return false;
        }
        QString uploadPath = localPath;
        if (segment.group != 0) {
            uploadPath = QDir(audioWorkDir)
                             .filePath(QStringLiteral("%1_%2_cut.mp3")
                                           .arg(segment.resourceId)
                                           .arg(i, 2, 10, QLatin1Char('0')));
            if (!trimAdmissionsAudio(localPath, segment.sourceStartUs,
                                     segment.sourceDurationUs, segment.speed,
                                     uploadPath, error)) {
                return false;
            }
        }
        QString url;
        if (!capcut->uploadFile(uploadPath, m_request.apiKey, &url, error)) {
            return false;
        }
        UploadedAudio uploaded;
        uploaded.segment = segment;
        uploaded.url = url;
        audioGroups[qBound(0, segment.group, 3)].append(uploaded);
    }
    for (int group = 0; group < audioGroups.size(); ++group) {
        if (audioGroups.at(group).isEmpty()) {
            continue;
        }
        QVector<CapCutAudio> audios;
        for (const UploadedAudio &uploaded : audioGroups.at(group)) {
            CapCutAudio audio;
            audio.url = uploaded.url;
            audio.startUs = uploaded.segment.startUs >= 0
                                ? uploaded.segment.startUs
                                : uploaded.segment.startMs * 1000;
            const qint64 requestedEnd =
                audio.startUs
                + (uploaded.segment.durationUs >= 0
                       ? uploaded.segment.durationUs
                       : uploaded.segment.durationMs * 1000);
            const qint64 exactDurationUs =
                layout.durationUs > 0 ? layout.durationUs
                                      : plan->durationMs * 1000;
            audio.endUs = qMin(requestedEnd, exactDurationUs);
            if (audio.endUs <= audio.startUs) {
                continue;
            }
            audio.durationUs = qMax<qint64>(1000, audio.endUs - audio.startUs);
            audio.volume = uploaded.segment.volume;
            audios.append(audio);
        }
        std::sort(audios.begin(), audios.end(),
                  [](const CapCutAudio &left, const CapCutAudio &right) {
                      return left.startUs < right.startUs;
                  });
        // capcut-mate 的 add_audios 按同一音轨写入，一批内时间重叠会整批
        // 拒绝（服务端只返回「音频添加失败」）。按区间重叠把同一组拆成
        // 多个批次提交，重叠的音效会落到不同音轨、仍然同时播放。
        QVector<QVector<CapCutAudio>> batches;
        QVector<qint64> batchEnds;
        for (const CapCutAudio &audio : audios) {
            int target = -1;
            for (int i = 0; i < batches.size(); ++i) {
                if (batchEnds.at(i) <= audio.startUs) {
                    target = i;
                    break;
                }
            }
            if (target < 0) {
                batches.append(QVector<CapCutAudio>());
                batchEnds.append(0);
                target = batches.size() - 1;
            }
            batches[target].append(audio);
            batchEnds[target] = qMax(batchEnds.at(target), audio.endUs);
        }
        for (const QVector<CapCutAudio> &batch : batches) {
            if (batch.isEmpty()) {
                continue;
            }
            if (!capcut->addAudios(*draft, batch, error)) {
                return false;
            }
        }
        if (batches.size() > 1) {
            addLog(StudioData::OralStage::Compose,
                   QStringLiteral("音频组 %1 存在时间重叠，已拆成 %2 批写入")
                       .arg(group)
                       .arg(batches.size()),
                   StudioData::Tone::Info);
        }
    }
    addLog(StudioData::OralStage::Compose,
           QStringLiteral("已写入 %1 条音频（BGM + 音效）")
               .arg(layout.audios.size()),
           StudioData::Tone::Ok);
    return true;
}

bool PipelineService::addBrollTracks(EditPlan *plan, CapCutClient *capcut,
                                     const CapCutDraft &draft,
                                     const QString &workDir, QString *error)
{
    if (!plan || plan->shots.shots.isEmpty()) {
        addLog(StudioData::OralStage::Compose,
               QStringLiteral("本次没有规划 B-Roll，成片以口播视频为主"),
               StudioData::Tone::Info);
        return true;
    }
    QHash<QString, MaterialProfile> materialById;
    for (const MaterialProfile &material : plan->materials) {
        materialById.insert(material.id, material);
    }
    QHash<QString, QString> uploadedByMaterial;
    QVector<CapCutVideo> videos;
    QVector<int> videoShotIndexes;
    QVector<CapCutImage> images;
    QVector<int> imageShotIndexes;
    QVector<CapCutKeyframe> keyframes;
    int preparedCount = 0;

    for (int index = 0; index < plan->shots.shots.size(); ++index) {
        Shot &shot = plan->shots.shots[index];
        const auto it = materialById.constFind(shot.materialId);
        if (it == materialById.constEnd()) {
            continue;
        }
        const MaterialProfile &material = it.value();
        shot.materialKind = material.kind;

        // 图片按素材缓存上传结果；视频每个镜头截取的片段不同，必须逐个上传。
        QString uploadedUrl = material.kind == MaterialKind::Image
            ? uploadedByMaterial.value(material.id)
            : QString();
        if (uploadedUrl.isEmpty()) {
            QString preparedPath;
            if (material.kind == MaterialKind::Image) {
                preparedPath = QDir(workDir).filePath(
                    materialPreparedName(material.id, QStringLiteral(".jpg")));
                if (!prepareCanvasImage(material.path, plan->canvas.width,
                                        plan->canvas.height, preparedPath,
                                        error)) {
                    addLog(StudioData::OralStage::Compose,
                           QStringLiteral("图片「%1」预处理失败，已跳过：%2")
                               .arg(material.name, error ? *error : QString()),
                           StudioData::Tone::Muted);
                    continue;
                }
            } else {
                // 视频 B-Roll 逐镜头截取；同一素材不同时间点可重复使用。
                preparedPath = QDir(workDir).filePath(QStringLiteral(
                    "broll_%1_%2.mp4").arg(index).arg(
                    MediaUtils::sanitizeFileComponent(material.id, 24)));
                if (!prepareCanvasVideo(material.path, shot.sourceInMs,
                                        shot.durationMs(), plan->canvas.width,
                                        plan->canvas.height, plan->canvas.fps,
                                        preparedPath, error)) {
                    addLog(StudioData::OralStage::Compose,
                           QStringLiteral("视频「%1」预处理失败，已跳过：%2")
                               .arg(material.name, error ? *error : QString()),
                           StudioData::Tone::Muted);
                    continue;
                }
            }
            if (!capcut->uploadFile(preparedPath, m_request.apiKey, &uploadedUrl,
                                    error)) {
                addLog(StudioData::OralStage::Compose,
                       QStringLiteral("B-Roll「%1」上传失败，已跳过：%2")
                           .arg(material.name, error ? *error : QString()),
                       StudioData::Tone::Muted);
                continue;
            }
            if (material.kind == MaterialKind::Image) {
                uploadedByMaterial.insert(material.id, uploadedUrl);
            }
            ++preparedCount;
        }
        shot.uploadedUrl = uploadedUrl;
        if (material.kind == MaterialKind::Image) {
            CapCutImage image;
            image.url = uploadedUrl;
            image.width = plan->canvas.width;
            image.height = plan->canvas.height;
            image.startUs = shot.startMs * 1000;
            image.endUs = shot.endMs * 1000;
            if (m_request.project.transitions) {
                image.inAnimation = QStringLiteral("渐显");
                image.outAnimation = QStringLiteral("渐隐");
                image.inAnimationDurationUs = 240000;
                image.outAnimationDurationUs = 240000;
            }
            images.append(image);
            imageShotIndexes.append(index);
        } else {
            CapCutVideo video;
            video.url = uploadedUrl;
            video.width = plan->canvas.width;
            video.height = plan->canvas.height;
            video.startUs = shot.startMs * 1000;
            video.endUs = shot.endMs * 1000;
            // B-Roll 只提供画面，声音仍来自 V1 的口播视频。
            video.volume = 0.0;
            videos.append(video);
            videoShotIndexes.append(index);
        }
    }

    if (!videos.isEmpty()) {
        QStringList segmentIds;
        if (capcut->addVideos(draft, videos, 1.0, 1.0, 1.0, 0, 0,
                              &segmentIds, error)) {
            addLog(StudioData::OralStage::Compose,
                   QStringLiteral("已写入 %1 段 B-Roll 视频").arg(videos.size()),
                   StudioData::Tone::Ok);
            if (m_request.project.transitions) {
                // 视频 B-Roll 用透明度关键帧做 240ms 淡入淡出。
                for (int i = 0; i < segmentIds.size() && i < videoShotIndexes.size();
                     ++i) {
                    const Shot &shot = plan->shots.shots.at(videoShotIndexes.at(i));
                    const qint64 durationUs = shot.durationMs() * 1000;
                    if (durationUs < 600000) {
                        continue;
                    }
                    keyframes.append({segmentIds.at(i), QStringLiteral("KFTypeAlpha"),
                                      0, 0.0});
                    keyframes.append({segmentIds.at(i), QStringLiteral("KFTypeAlpha"),
                                      240000, 1.0});
                    keyframes.append({segmentIds.at(i), QStringLiteral("KFTypeAlpha"),
                                      durationUs - 240000, 1.0});
                    keyframes.append({segmentIds.at(i), QStringLiteral("KFTypeAlpha"),
                                      durationUs, 0.0});
                }
            }
        } else {
            addLog(StudioData::OralStage::Compose,
                   QStringLiteral("B-Roll 视频轨道写入失败，已跳过：%1")
                       .arg(error ? *error : QString()),
                   StudioData::Tone::Muted);
        }
    }

    if (!images.isEmpty()) {
        QStringList segmentIds;
        if (capcut->addImages(draft, images, 1.0, 0, 0, &segmentIds,
                              error)) {
            addLog(StudioData::OralStage::Compose,
                   QStringLiteral("已写入 %1 张 B-Roll 图片").arg(images.size()),
                   StudioData::Tone::Ok);
            if (m_request.project.transitions) {
                // 图片轻微推近，避免静态画面显得死板。
                for (int i = 0; i < segmentIds.size() && i < imageShotIndexes.size();
                     ++i) {
                    const Shot &shot = plan->shots.shots.at(imageShotIndexes.at(i));
                    const qint64 durationUs = shot.durationMs() * 1000;
                    keyframes.append({segmentIds.at(i), QStringLiteral("KFTypeScaleX"),
                                      0, 1.0});
                    keyframes.append({segmentIds.at(i), QStringLiteral("KFTypeScaleY"),
                                      0, 1.0});
                    keyframes.append({segmentIds.at(i), QStringLiteral("KFTypeScaleX"),
                                      durationUs, 1.05});
                    keyframes.append({segmentIds.at(i), QStringLiteral("KFTypeScaleY"),
                                      durationUs, 1.05});
                }
            }
        } else {
            addLog(StudioData::OralStage::Compose,
                   QStringLiteral("B-Roll 图片轨道写入失败，已跳过：%1")
                       .arg(error ? *error : QString()),
                   StudioData::Tone::Muted);
        }
    }

    if (!keyframes.isEmpty()) {
        QString keyframeError;
        if (!capcut->addKeyframes(draft, keyframes, &keyframeError)) {
            addLog(StudioData::OralStage::Compose,
                   QStringLiteral("转场关键帧写入失败，画面保持硬切：%1")
                       .arg(keyframeError),
                   StudioData::Tone::Muted);
        }
    }
    addLog(StudioData::OralStage::Compose,
           QStringLiteral("B-Roll 就绪：%1 个素材已预处理").arg(preparedCount),
           StudioData::Tone::Info);
    return true;
}

bool PipelineService::ensureCoverPrompt(EditPlan *plan, HttpClient *http)
{
    if (!plan || !http) {
        return false;
    }

    // 封面属于创意内容，不按源文件复用：每次成片都重新生成提示词 2，
    // 让「重新包装」得到与上一版不同的封面。
    setStage(StudioData::OralStage::Compose, StudioData::StageStatus::Running,
             60, QStringLiteral("生成封面提示词 2"));
    addLog(StudioData::OralStage::Compose,
           QStringLiteral("正在用口播内容生成封面提示词 2（%1）…")
               .arg(CoverClient::promptModelName()),
           StudioData::Tone::Ai);
    CoverClient cover(http);
    QString prompt;
    QString promptError;
    if (cover.generatePrompt(m_request.gatewayBaseUrl, m_request.apiKey,
                             coverOralContentFor(*plan), &prompt, &promptError,
                             [this](const QString &status) {
                                 addLog(StudioData::OralStage::Compose, status,
                                        StudioData::Tone::Info);
                             })) {
        plan->cover.prompt = prompt;
        addLog(StudioData::OralStage::Compose,
               QStringLiteral("封面提示词 2 已生成（%1 字）").arg(prompt.size()),
               StudioData::Tone::Ok);
        return true;
    }

    plan->cover.prompt = fallbackCoverPromptFor(*plan);
    addLog(StudioData::OralStage::Compose,
           QStringLiteral("封面提示词生成失败，改用本地兜底提示词：%1")
               .arg(promptError),
           StudioData::Tone::Muted);
    return true;
}

bool PipelineService::addCoverTrack(EditPlan *plan, CapCutClient *capcut,
                                    const CapCutDraft &draft,
                                    const QString &workDir, HttpClient *http)
{
    if (!plan || !capcut || !http) {
        return true;
    }

    plan->cover.startMs = 0;
    plan->cover.endMs = kCoverEndMs;
    ensureCoverPrompt(plan, http);

    // 文件名按「源文件 + 模型 + 提示词 2 + 画布」生成，只用于区分不同成片；
    // 封面本身每次成片都会重新调用图生图，不复用上一次的文件。
    const QString coverKey = sha1Hex(QStringList{
        fileFingerprint(plan->sourcePath),
        CoverClient::modelName(),
        plan->cover.prompt,
        QStringLiteral("%1x%2").arg(plan->canvas.width).arg(plan->canvas.height),
    }.join(QLatin1Char('|')));
    const QString coverPath = QDir(m_request.cacheDir).filePath(
        QStringLiteral("covers/cover_%1.jpg").arg(coverKey));

    setStage(StudioData::OralStage::Compose, StudioData::StageStatus::Running,
             62, QStringLiteral("生成封面海报"));
    addLog(StudioData::OralStage::Compose,
           QStringLiteral("正在用口播首帧生成封面海报（%1）…")
               .arg(CoverClient::modelName()),
           StudioData::Tone::Ai);
    const QString framePath =
        QDir(workDir).filePath(QStringLiteral("cover_frame.jpg"));
    QString localError;
    if (!extractFirstFrame(plan->sourcePath, framePath, &localError)) {
        addLog(StudioData::OralStage::Compose,
               QStringLiteral("口播首帧提取失败，成片继续输出：%1")
                   .arg(localError),
               StudioData::Tone::Muted);
        return true;
    }
    addLog(StudioData::OralStage::Compose,
           QStringLiteral("已提取口播首帧，正在上传封面参考图…"),
           StudioData::Tone::Info);

    // 生图网关当前只接受公网 URL：data URI 会被拆成裸 base64 再当 URL
    // 解析，上游返回 invalid url specified。复用剪映小助手的文件上传。
    QString frameUrl;
    QString uploadError;
    if (!capcut->uploadFile(framePath, m_request.apiKey, &frameUrl,
                            &uploadError)) {
        addLog(StudioData::OralStage::Compose,
               QStringLiteral("口播首帧上传失败，封面跳过：%1")
                   .arg(uploadError),
               StudioData::Tone::Muted);
        return true;
    }
    addLog(StudioData::OralStage::Compose,
           QStringLiteral("封面参考图已就绪，正在调用图生图生成封面…"),
           StudioData::Tone::Info);

    const QString rawPath =
        QDir(workDir).filePath(QStringLiteral("cover_raw.jpg"));
    CoverClient cover(http);
    if (!cover.generate(
            m_request.gatewayBaseUrl, m_request.apiKey, frameUrl,
            plan->cover.prompt, plan->canvas.width, plan->canvas.height,
            rawPath, &localError,
            [this](const QString &status) {
                addLog(StudioData::OralStage::Compose, status,
                       StudioData::Tone::Info);
            })) {
        addLog(StudioData::OralStage::Compose,
               QStringLiteral("封面生成失败，成片继续输出：%1")
                   .arg(localError),
               StudioData::Tone::Muted);
        return true;
    }
    // 模型输出尺寸可能与请求略有差异，统一裁成画布尺寸。
    // 先写 .part 再改名，避免中断留下半截文件。
    const QString partPath = coverPath + QStringLiteral(".part.jpg");
    if (!prepareCanvasImage(rawPath, plan->canvas.width,
                            plan->canvas.height, partPath, &localError)) {
        addLog(StudioData::OralStage::Compose,
               QStringLiteral("封面预处理失败，成片继续输出：%1")
                   .arg(localError),
               StudioData::Tone::Muted);
        return true;
    }
    QString posterPath = coverPath;
    if (QFileInfo::exists(coverPath)) {
        QFile::remove(coverPath);
    }
    if (!QFile::rename(partPath, coverPath)) {
        posterPath = partPath;
        addLog(StudioData::OralStage::Compose,
               QStringLiteral("封面文件写入失败，本次使用临时文件"),
               StudioData::Tone::Muted);
    }
    addLog(StudioData::OralStage::Compose,
           QStringLiteral("封面海报已生成：%1×%2")
               .arg(plan->canvas.width)
               .arg(plan->canvas.height),
           StudioData::Tone::Ok);
    plan->cover.localPath = posterPath;

    setStage(StudioData::OralStage::Compose, StudioData::StageStatus::Running,
             64, QStringLiteral("写入封面轨道"));
    QString uploadedUrl;
    if (!capcut->uploadFile(posterPath, m_request.apiKey, &uploadedUrl,
                            &uploadError)) {
        addLog(StudioData::OralStage::Compose,
               QStringLiteral("封面海报上传失败，已跳过：%1").arg(uploadError),
               StudioData::Tone::Muted);
        return true;
    }
    CapCutImage image;
    image.url = uploadedUrl;
    image.width = plan->canvas.width;
    image.height = plan->canvas.height;
    image.startUs = plan->cover.startMs * 1000;
    image.endUs = plan->cover.endMs * 1000;
    QStringList segmentIds;
    if (!capcut->addImages(draft, {image}, 1.0, 0, 0, &segmentIds,
                           &uploadError)) {
        addLog(StudioData::OralStage::Compose,
               QStringLiteral("封面轨道写入失败，已跳过：%1").arg(uploadError),
               StudioData::Tone::Muted);
        return true;
    }
    plan->cover.uploadedUrl = uploadedUrl;

    // 封面占据首帧：标题与正文从封面结束之后开始，避免遮住封面。
    if (plan->subtitles.titleStartMs < plan->cover.endMs) {
        plan->subtitles.titleStartMs = plan->cover.endMs;
    }
    for (SubtitleCue &cue : plan->subtitles.cues) {
        if (cue.startMs < plan->cover.endMs) {
            cue.startMs = plan->cover.endMs;
        }
        if (cue.endMs <= cue.startMs) {
            cue.endMs = qMin(plan->durationMs, cue.startMs + 300);
        }
    }

    addLog(StudioData::OralStage::Compose,
           QStringLiteral("封面海报已写入成片开头（0–%1 毫秒）")
               .arg(plan->cover.endMs),
           StudioData::Tone::Ok);
    return true;
}

bool PipelineService::addSubtitleTracks(const EditPlan &plan,
                                        CapCutClient *capcut,
                                        const CapCutDraft &draft, QString *error)
{
    // 标题花字：单独一条文本轨，出现在片头 2 秒。
    if (plan.subtitles.titleFx && !plan.subtitles.titleText.isEmpty()) {
        CapCutCaptionStyle style;
        style.fontSize = 14;
        style.textColor = QStringLiteral("#FFFFFF");
        style.borderColor = QStringLiteral("#000000");
        style.borderAlpha = 0.35;
        style.borderWidth = 20.0;
        style.alignment = 1;
        // capcut 草稿坐标里 transform.y 正方向是向上；标题放画面上方，
        // 正文（负值）留在下方，避免两条字幕轨在画面中间重叠。
        style.transformY = plan.canvas.height * 0.30;
        style.bold = true;
        style.hasBackground = true;
        style.backgroundColor = QStringLiteral("#000000");
        style.backgroundAlpha = 0.35;
        CapCutCaption title;
        title.startUs = plan.subtitles.titleStartMs * 1000;
        title.endUs = plan.subtitles.titleEndMs * 1000;
        title.text = plan.subtitles.titleText;
        title.inAnimation = QStringLiteral("渐显");
        title.inAnimationDurationUs = 200000;
        QString titleError;
        if (!capcut->addCaptions(draft, {title}, style, &titleError)) {
            addLog(StudioData::OralStage::Compose,
                   QStringLiteral("标题花字写入失败，已跳过：%1").arg(titleError),
                   StudioData::Tone::Muted);
        } else {
            addLog(StudioData::OralStage::Compose,
                   QStringLiteral("生成片头标题「%1」").arg(title.text),
                   StudioData::Tone::Ai);
        }
    }

    if (plan.subtitles.cues.isEmpty()) {
        return true;
    }

    CapCutCaptionStyle style;
    style.alignment = 1;
    QVector<CapCutCaption> captions;
    captions.reserve(plan.subtitles.cues.size());
    switch (plan.subtitles.preset) {
    case SubtitlePreset::Keyword:
        style.fontSize = 11;
        style.textColor = QStringLiteral("#FFFFFF");
        style.borderColor = QStringLiteral("#000000");
        style.borderAlpha = 0.35;
        style.borderWidth = 18.0;
        style.transformY = -plan.canvas.height * 0.40;
        break;
    case SubtitlePreset::Big:
        style.fontSize = 16;
        style.textColor = QStringLiteral("#FFFFFF");
        style.borderColor = QStringLiteral("#000000");
        style.borderAlpha = 0.45;
        style.borderWidth = 26.0;
        style.transformY = -plan.canvas.height * 0.36;
        style.bold = true;
        break;
    case SubtitlePreset::Minimal:
        style.fontSize = 9;
        style.textColor = QStringLiteral("#FFFFFF");
        style.hasShadow = true;
        style.transformY = -plan.canvas.height * 0.41;
        break;
    }

    for (const SubtitleCue &cue : plan.subtitles.cues) {
        CapCutCaption caption;
        caption.startUs = cue.startMs * 1000;
        caption.endUs = cue.endMs * 1000;
        caption.text = cue.text;
        if (!cue.keywords.isEmpty() && plan.subtitles.preset == SubtitlePreset::Keyword) {
            caption.keyword = cue.keywords.join(QLatin1Char('|'));
            caption.keywordColor = QStringLiteral("#6E8BFF");
            caption.keywordFontSize = style.fontSize + 2;
        }
        caption.inAnimation = cue.animation;
        caption.inAnimationDurationUs = 160000;
        captions.append(caption);
    }
    if (!capcut->addCaptions(draft, captions, style, error)) {
        return false;
    }
    addLog(StudioData::OralStage::Compose,
           QStringLiteral("已写入 %1 条关键词字幕").arg(captions.size()),
           StudioData::Tone::Ok);
    return true;
}

bool PipelineService::addAudioTracks(EditPlan *plan, CapCutClient *capcut,
                                     HttpClient *http, const CapCutDraft &draft,
                                     QString *error)
{
    if (!plan || !capcut) {
        if (error) {
            *error = QStringLiteral("音频轨道参数无效。");
        }
        return false;
    }
    // 素材服务返回的签名链接只有 24 小时有效期：真正的写轨前必须重新用
    // AK/SK 按资源 ID 获取最新地址，绝不使用计划文件或上一轮留下的旧 URL。
    AudioAssetsClient assets(http);

    // 先音效：贴字幕起点，音量 0.1。
    if (plan->audio.sfxEnabled && !plan->audio.sfx.isEmpty()) {
        QVector<CapCutAudio> sfx;
        QVector<SfxAsset> freshCatalog;
        bool catalogLoaded = false;
        for (AudioCue &cue : plan->audio.sfx) {
            QString freshUrl;
            QString resolveError;
            bool resolved = false;
            if (!cue.resourceId.isEmpty()) {
                resolved = assets.resourceUrl(cue.resourceId, &freshUrl,
                                              &resolveError);
            } else {
                // 兼容旧计划没有 resourceId 的情况：实时重新拉取目录按名称匹配。
                if (!catalogLoaded) {
                    catalogLoaded = assets.listSfx(&freshCatalog, &resolveError);
                }
                if (catalogLoaded) {
                    for (const SfxAsset &asset : freshCatalog) {
                        if (asset.name == cue.name) {
                            freshUrl = asset.url;
                            cue.resourceId = asset.resourceId;
                            resolved = true;
                            break;
                        }
                    }
                    if (!resolved) {
                        resolveError = QStringLiteral("音效目录中找不到同名资源");
                    }
                }
            }
            if (!resolved) {
                addLog(StudioData::OralStage::Compose,
                       QStringLiteral("音效「%1」地址重新获取失败，已跳过：%2")
                           .arg(cue.name, resolveError),
                       StudioData::Tone::Muted);
                continue;
            }
            cue.url = freshUrl;
            CapCutAudio audio;
            audio.url = freshUrl;
            audio.startUs = cue.startMs * 1000;
            audio.endUs = cue.endMs * 1000;
            audio.durationUs = qMax<qint64>(0, cue.durationMs) * 1000;
            audio.volume = cue.volume;
            sfx.append(audio);
        }
        if (!sfx.isEmpty()) {
            QString sfxError;
            if (capcut->addAudios(draft, sfx, &sfxError)) {
                addLog(StudioData::OralStage::Compose,
                       QStringLiteral("已写入 %1 处音效").arg(sfx.size()),
                       StudioData::Tone::Info);
            } else {
                addLog(StudioData::OralStage::Compose,
                       QStringLiteral("音效写入失败，已跳过：%1").arg(sfxError),
                       StudioData::Tone::Muted);
            }
        }
    }

    // 再 BGM：短于成片时循环铺满，音量 0.12。
    if (plan->audio.bgmEnabled) {
        AudioCue &bgm = plan->audio.bgm;
        const bool hadBgm = !bgm.resourceId.isEmpty() || !bgm.url.isEmpty()
            || !bgm.name.isEmpty();
        if (hadBgm) {
            QString freshUrl;
            QString resolveError;
            bool resolved = false;
            if (!bgm.resourceId.isEmpty()) {
                resolved = assets.resourceUrl(bgm.resourceId, &freshUrl,
                                              &resolveError);
            } else {
                // 随机接口不返回 resource_id 时，重新随机取一首以获得最新签名地址。
                BgmTrack freshTrack;
                if (assets.randomBgm(&freshTrack, &resolveError)) {
                    freshUrl = freshTrack.url;
                    if (!freshTrack.name.isEmpty()) {
                        bgm.name = freshTrack.name;
                    }
                    if (freshTrack.durationMs > 0) {
                        bgm.durationMs = freshTrack.durationMs;
                    }
                    bgm.resourceId = freshTrack.resourceId;
                    resolved = true;
                }
            }
            if (!resolved) {
                addLog(StudioData::OralStage::Compose,
                       QStringLiteral("背景音乐地址重新获取失败，已跳过：%1")
                           .arg(resolveError),
                       StudioData::Tone::Muted);
            } else {
                bgm.url = freshUrl;
                const QVector<AudioCue> segments =
                    buildBgmSegments(bgm, plan->durationMs);
                QVector<CapCutAudio> audios;
                for (const AudioCue &cue : segments) {
                    CapCutAudio audio;
                    audio.url = cue.url;
                    audio.startUs = cue.startMs * 1000;
                    audio.endUs = cue.endMs * 1000;
                    audio.durationUs = cue.durationMs * 1000;
                    audio.volume = cue.volume;
                    audios.append(audio);
                }
                QString bgmError;
                if (capcut->addAudios(draft, audios, &bgmError)) {
                    addLog(StudioData::OralStage::Compose,
                           QStringLiteral("已写入 BGM「%1」%2")
                               .arg(bgm.name)
                               .arg(segments.size() > 1
                                        ? QStringLiteral(" · 循环 %1 段")
                                              .arg(segments.size())
                                        : QString()),
                           StudioData::Tone::Info);
                } else {
                    addLog(StudioData::OralStage::Compose,
                           QStringLiteral("BGM 写入失败，已跳过：%1").arg(bgmError),
                           StudioData::Tone::Muted);
                }
            }
        }
    }
    Q_UNUSED(error);
    return true;
}

/* ------------------------------------------------------------------ */
/* 渲染                                                                 */
/* ------------------------------------------------------------------ */

bool PipelineService::renderAndDownload(const EditPlan &plan,
                                        CapCutClient *capcut,
                                        const CapCutDraft &draft,
                                        const QString &outputPath,
                                        QString *draftPath, QString *error)
{
    if (!capcut || !draftPath) {
        if (error) {
            *error = QStringLiteral("渲染参数无效。");
        }
        return false;
    }
    setStage(StudioData::OralStage::Render, StudioData::StageStatus::Running, 2,
             QStringLiteral("提交云渲染"));
    if (!capcut->genVideo(draft, m_request.apiKey, error)) {
        return false;
    }
    addLog(StudioData::OralStage::Render,
           QStringLiteral("已提交云渲染：%1×%2 · %3fps · %4")
               .arg(plan.canvas.width)
               .arg(plan.canvas.height)
               .arg(plan.canvas.fps)
               .arg(StudioData::formatElapsed(plan.durationMs)),
           StudioData::Tone::Info);

    QElapsedTimer renderClock;
    renderClock.start();
    int lastReported = -1;
    bool completed = false;
    QString lastStatusError;
    while (renderClock.elapsed() < kRenderTimeoutMs) {
        if (isCancelled()) {
            if (error) {
                *error = QStringLiteral("已取消生成");
            }
            return false;
        }
        CapCutVideoStatus status;
        QString statusError;
        if (!capcut->genVideoStatus(draft, &status, &statusError)) {
            lastStatusError = statusError;
            addLog(StudioData::OralStage::Render,
                   QStringLiteral("查询渲染状态失败：%1").arg(statusError),
                   StudioData::Tone::Muted);
        } else if (status.status == QLatin1String("failed")) {
            if (error) {
                *error = QStringLiteral("云渲染失败：%1")
                             .arg(status.errorMessage.isEmpty()
                                      ? QStringLiteral("未知原因")
                                      : status.errorMessage);
            }
            return false;
        } else if (status.status == QLatin1String("completed")) {
            completed = true;
            break;
        } else {
            const int progress = qBound(0, status.progress, 100);
            setStage(StudioData::OralStage::Render,
                     StudioData::StageStatus::Running,
                     qBound(3.0, 3.0 + progress * 0.72, 75.0),
                     QStringLiteral("云渲染 %1%").arg(progress));
            m_run.renderedFrames =
                qMin(m_run.totalFrames,
                     int(qint64(m_run.totalFrames) * progress / 100));
            if (progress >= lastReported + 20) {
                lastReported = progress;
                addLog(StudioData::OralStage::Render,
                       QStringLiteral("云渲染 %1% · 已渲染 %2/%3 帧")
                           .arg(progress)
                           .arg(m_run.renderedFrames)
                           .arg(m_run.totalFrames),
                       StudioData::Tone::Info);
            }
        }
        QThread::msleep(kRenderPollMs);
    }
    if (!completed) {
        if (error) {
            *error = QStringLiteral("云渲染超时（超过 30 分钟），请稍后在剪映草稿中查看。");
            if (!lastStatusError.isEmpty()) {
                *error += QStringLiteral("（最近状态查询错误：%1）")
                              .arg(lastStatusError);
            }
        }
        return false;
    }
    if (isCancelled()) {
        if (error) {
            *error = QStringLiteral("已取消生成");
        }
        return false;
    }

    // 取回最终的 video_url；状态接口在 completed 时才返回地址。
    CapCutVideoStatus finalStatus;
    if (!capcut->genVideoStatus(draft, &finalStatus, error)) {
        return false;
    }
    if (finalStatus.videoUrl.isEmpty()) {
        if (error) {
            *error = QStringLiteral("云渲染完成但未返回成片地址。");
        }
        return false;
    }

    setStage(StudioData::OralStage::Render, StudioData::StageStatus::Running, 82,
             QStringLiteral("下载成片"));
    addLog(StudioData::OralStage::Render,
           QStringLiteral("渲染完成，正在下载成片…"), StudioData::Tone::Ok);
    QString downloadError;
    HttpClient http;
    const bool downloaded = http.downloadToFile(
        QUrl(finalStatus.videoUrl), outputPath, &downloadError, 30 * 60 * 1000,
        [this](qint64 received, qint64 total) {
            const int percent = total > 0
                ? int(received * 100 / total)
                : 0;
            setStage(StudioData::OralStage::Render,
                     StudioData::StageStatus::Running,
                     qBound(83.0, 83.0 + percent * 0.10, 93.0),
                     QStringLiteral("下载成片 %1%").arg(percent));
        },
        [this] { return isCancelled(); });
    if (!downloaded) {
        if (error) {
            *error = QStringLiteral("成片下载失败：%1").arg(downloadError);
        }
        return false;
    }
    const QFileInfo outputInfo(outputPath);
    addLog(StudioData::OralStage::Render,
           QStringLiteral("成片已保存：%1 · %2")
               .arg(outputPath, formatFileSize(outputInfo.size())),
           StudioData::Tone::Ok);
    m_run.renderedFrames = m_run.totalFrames;

    // 输出「成片 + 剪映草稿」时自动下载草稿；失败不阻断成片，结果页仍可重试。
    if (plan.outputBoth) {
        setStage(StudioData::OralStage::Render, StudioData::StageStatus::Running,
                 95, QStringLiteral("下载剪映草稿"));
        QString localDraftPath;
        QString draftError;
        const QString title = projectNameFor(plan);
        if (capcut->downloadDraft(m_draftId, title, m_request.draftRoot,
                                  &localDraftPath, &draftError,
                                  [this](int percent, const QString &detail) {
                                      setStage(
                                          StudioData::OralStage::Render,
                                          StudioData::StageStatus::Running,
                                          qBound(95.0, 95.0 + percent * 0.04, 99.0),
                                          detail);
                                  })) {
            *draftPath = localDraftPath;
            addLog(StudioData::OralStage::Render,
                   QStringLiteral("剪映草稿已写入：%1").arg(localDraftPath),
                   StudioData::Tone::Ok);
        } else {
            addLog(StudioData::OralStage::Render,
                   QStringLiteral("剪映草稿下载失败，可在结果页重试：%1")
                       .arg(draftError),
                   StudioData::Tone::Muted);
        }
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* 结果                                                                 */
/* ------------------------------------------------------------------ */

StudioData::OralResult PipelineService::makeResult(const EditPlan &plan,
                                                   const QString &videoPath,
                                                   const QString &draftPath,
                                                   const QString &previewPath) const
{
    StudioData::OralResult result;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    result.id = QStringLiteral("oral-%1").arg(now);
    result.projectName = projectNameFor(plan);
    result.title = plan.semantics.title;
    result.description = plan.semantics.description;
    result.tags = plan.semantics.tags;
    result.templateId = plan.templateId;
    result.ratio = plan.canvas.ratio;
    result.durationLabel = StudioData::formatElapsed(plan.durationMs);
    result.fileSize = formatFileSize(QFileInfo(videoPath).size());
    result.outputBoth = plan.outputBoth;
    result.generatedAt = now;
    result.sourceLabel = QStringLiteral("真人口播 · %1").arg(result.durationLabel);
    result.script = plan.speech.text;
    result.subtitleCount = plan.subtitles.cues.size();
    result.brollCount = plan.shots.shots.size();
    const bool admissions = Admissions::isTemplate(plan.templateId);
    int admissionsSubtitleCount = 0;
    int admissionsSfxCount = 0;
    QString admissionsBgm;
    if (admissions) {
        const QJsonArray texts =
            plan.templateData.value(QStringLiteral("texts")).toArray();
        for (const QJsonValue &value : texts) {
            if (value.toObject().value(QStringLiteral("role")).toString()
                == QLatin1String("subtitle")) {
                ++admissionsSubtitleCount;
            }
        }
        const QJsonArray audios =
            plan.templateData.value(QStringLiteral("audios")).toArray();
        for (const QJsonValue &value : audios) {
            const QJsonObject audio = value.toObject();
            if (audio.value(QStringLiteral("group")).toInt() == 0) {
                admissionsBgm =
                    audio.value(QStringLiteral("name")).toString();
            } else {
                ++admissionsSfxCount;
            }
        }
        result.subtitleCount = admissionsSubtitleCount;
        result.brollCount = 0;
    }
    result.draftGenerated = !draftPath.isEmpty();
    result.filePath = videoPath;
    result.previewPath = previewPath;
    result.draftPath = draftPath;
    result.draftId = m_draftId;
    result.editPlanPath = m_editPlanPath;
    result.videoCodec = videoCodecName(videoPath);
    // 历史记录保存用户最初上传的原片：重新包装时重新执行「先剪口气，再成片」。
    result.sourcePath = plan.originalSourcePath.isEmpty()
        ? plan.sourcePath
        : plan.originalSourcePath;
    result.materials = m_request.project.materials;
    // 人声处理设置随结果保存，重新包装时恢复为本次成片的配置。
    result.breathCut = m_request.project.breathCut;
    result.breathCutInstruction = result.breathCut
        ? m_request.project.breathCutInstruction.trimmed()
        : QString();
    result.denoise = m_request.project.denoise;
    result.denoiseLevel = m_request.project.denoiseLevel;

    int transitionCount = 0;
    for (const Shot &shot : plan.shots.shots) {
        if (!shot.transition.isEmpty()) {
            ++transitionCount;
        }
    }
    result.highlights = {
        {QStringLiteral("字幕"),
         QStringLiteral("%1 条 · %2")
             .arg(result.subtitleCount)
             .arg(admissions ? QStringLiteral("逐句强调")
                             : subtitlePresetName(plan.subtitles.preset))},
        {QStringLiteral("素材"),
         QStringLiteral("%1 处 B-Roll").arg(result.brollCount)},
    };
    const int breathCutCount =
        m_trimStats.fillerCount + m_trimStats.silenceCount;
    if (result.breathCut && breathCutCount > 0) {
        result.highlights.append(
            {QStringLiteral("剪气口"),
             QStringLiteral("%1 处 · 省 %2 秒")
                 .arg(breathCutCount)
                 .arg(m_trimStats.removedMs / 1000.0, 0, 'f', 1)});
    }
    if (result.denoise && m_denoiseApplied) {
        result.highlights.append(
            {QStringLiteral("降噪"),
             QStringLiteral("%1 · 人声轨")
                 .arg(StudioData::oralDenoiseLevelName(result.denoiseLevel))});
    }
    result.highlights.append(
        {{QStringLiteral("节奏"),
          QStringLiteral("%1 个转场").arg(transitionCount)},
         {QStringLiteral("模板"), StudioData::oralTemplateName(plan.templateId)},
         {QStringLiteral("音效"),
          QStringLiteral("%1 处")
              .arg(admissions ? admissionsSfxCount
                              : int(plan.audio.sfx.size()))},
         {QStringLiteral("BGM"),
          admissions
              ? (admissionsBgm.isEmpty() ? QStringLiteral("未获取")
                                         : admissionsBgm)
              : (!plan.audio.bgm.name.isEmpty()
                     ? plan.audio.bgm.name
                     : (plan.audio.bgmEnabled ? QStringLiteral("未获取")
                                              : QStringLiteral("未启用")))},
         {QStringLiteral("语义"),
          QStringLiteral("%1 个段落").arg(plan.semantics.segments.size())},
         {QStringLiteral("说话人"),
          QStringLiteral("%1 位").arg(qMax(1, plan.speech.speakers.size()))}});
    return result;
}

} // namespace Oral
