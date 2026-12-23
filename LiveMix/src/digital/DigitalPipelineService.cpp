// 数字人口播流水线实现。
// 所有网络调用都在工作线程内顺序执行，界面通过 runUpdated 获取过程快照。

#include "DigitalPipelineService.h"

#include "DigitalApiClient.h"
#include "DigitalAssetsClient.h"
#include "DigitalAvatarCache.h"
#include "DigitalCapCutClient.h"
#include "DigitalMediaUtils.h"
#include "../api/HttpClient.h"
#include "../core/MediaUtils.h"
#include "../media/FfmpegUtils.h"
#include "../services/TelemetryService.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QThread>
#include <QUrl>

#include <cmath>

using namespace DigitalData;

namespace {

constexpr int kAvatarMaxSeconds = 60;
constexpr qint64 kAvatarPollMs = 3000;
constexpr qint64 kAvatarTimeoutMs = 30 * 60 * 1000;
constexpr qint64 kRenderPollMs = 4000;
constexpr qint64 kRenderTimeoutMs = 30 * 60 * 1000;

QPair<int, int> canvasSize(const QString &ratio)
{
    return ratio == QLatin1String("16:9") ? qMakePair(1920, 1080)
                                          : qMakePair(1080, 1920);
}

QString formatFileSize(qint64 bytes)
{
    if (bytes <= 0) {
        return QStringLiteral("0 MB");
    }
    return QStringLiteral("%1 MB")
        .arg(bytes / (1024.0 * 1024.0), 0, 'f', 1);
}

QStringList splitTtsText(const QString &text, int maxChars = 600)
{
    const QString cleaned = text.trimmed();
    if (cleaned.isEmpty()) {
        return {};
    }
    QStringList sentences;
    QString sentence;
    const auto flush = [&] {
        const QString trimmed = sentence.trimmed();
        if (!trimmed.isEmpty()) {
            sentences.append(trimmed);
        }
        sentence.clear();
    };
    for (const QChar &ch : cleaned) {
        sentence.append(ch);
        if (ch == QChar(0x3002) || ch == QChar(0xFF01) || ch == QChar(0xFF1F)
            || ch == QChar(0xFF1B) || ch == QLatin1Char('\n')) {
            flush();
        }
    }
    flush();
    if (sentences.isEmpty()) {
        sentences.append(cleaned);
    }

    QStringList chunks;
    QString current;
    for (const QString &part : sentences) {
        if (part.size() > maxChars) {
            if (!current.isEmpty()) {
                chunks.append(current);
                current.clear();
            }
            for (int start = 0; start < part.size(); start += maxChars) {
                const QString piece = part.mid(start, maxChars).trimmed();
                if (!piece.isEmpty()) {
                    chunks.append(piece);
                }
            }
            continue;
        }
        if (current.isEmpty()) {
            current = part;
        } else if (current.size() + part.size() <= maxChars) {
            current += part;
        } else {
            chunks.append(current);
            current = part;
        }
    }
    if (!current.isEmpty()) {
        chunks.append(current);
    }
    return chunks;
}

QStringList splitCaptionLines(const QString &script, int maxChars)
{
    const int limit = qBound(6, maxChars, 30);
    QString normalized = script;
    normalized.replace(QRegularExpression(QStringLiteral("\\r")), QString());
    QStringList sentences;
    QString sentence;
    const auto flush = [&] {
        QString trimmed = sentence.trimmed();
        // 字幕不展示句末标点，与 autosubrt 对齐接口的输出保持一致。
        trimmed.remove(QRegularExpression(
            QStringLiteral("^[，,。．.！？!?；;：:\\s]+|[，,。．.！？!?；;：:\\s]+$")));
        if (!trimmed.isEmpty()) {
            sentences.append(trimmed);
        }
        sentence.clear();
    };
    for (const QChar &ch : normalized) {
        if (ch == QLatin1Char('\n') || ch == QChar(0x3002)
            || ch == QChar(0xFF01) || ch == QChar(0xFF1F)
            || ch == QChar(0xFF1B) || ch == QChar(0xFF0C)
            || ch == QLatin1Char('!') || ch == QLatin1Char('?')
            || ch == QLatin1Char(';') || ch == QLatin1Char(',')) {
            flush();
        } else {
            sentence.append(ch);
        }
    }
    flush();

    QStringList lines;
    for (const QString &part : sentences) {
        if (part.size() <= limit) {
            lines.append(part);
            continue;
        }
        const int count = (part.size() + limit - 1) / limit;
        const int each = (part.size() + count - 1) / count;
        for (int start = 0; start < part.size(); start += each) {
            const QString piece = part.mid(start, each).trimmed();
            if (!piece.isEmpty()) {
                lines.append(piece);
            }
        }
    }
    return lines;
}

struct TemplatePack
{
    QString font;
    QString textColor;
    QString borderColor;
    int fontSize = 12;
    int maxChars = 13;
};

TemplatePack packFor(const DigitalData::DigitalTemplate &tmpl)
{
    TemplatePack pack;
    switch (tmpl.layout) {
    case DigitalData::TemplateLayout::Business:
        pack.font = QStringLiteral("思源粗宋");
        pack.textColor = QStringLiteral("#F8E9C9");
        pack.borderColor = QStringLiteral("#2A1D0C");
        pack.fontSize = 12;
        pack.maxChars = 14;
        break;
    case DigitalData::TemplateLayout::Finance:
        pack.font = QStringLiteral("HarmonyOS_Sans_SC_Medium");
        pack.textColor = QStringLiteral("#E9FFF6");
        pack.borderColor = QStringLiteral("#063B2A");
        pack.fontSize = 12;
        pack.maxChars = 13;
        break;
    case DigitalData::TemplateLayout::Knowledge:
    default:
        pack.font = QStringLiteral("抖音美好体");
        pack.textColor = QStringLiteral("#FFFFFF");
        pack.borderColor = QStringLiteral("#24325C");
        pack.fontSize = 12;
        pack.maxChars = 13;
        break;
    }
    return pack;
}

QString titleForProject(const DigitalData::DigitalProject &project)
{
    QString title = project.scriptTitle.trimmed();
    if (title.isEmpty()) {
        const QStringList lines = DigitalData::scriptLines(project.script);
        title = lines.value(0).trimmed();
    }
    title.remove(QRegularExpression(
        QStringLiteral("[，,。．.！？!?；;：:\\s]+$")));
    return title.left(20);
}

} // namespace

namespace Digital {

PipelineService::PipelineService(const PipelineRequest &request, QObject *parent)
    : QObject(parent)
    , m_request(request)
{
}

void PipelineService::cancel()
{
    m_cancelled.store(true);
}

void PipelineService::run()
{
    qRegisterMetaType<DigitalData::DigitalRun>("DigitalData::DigitalRun");
    qRegisterMetaType<DigitalData::DigitalResult>("DigitalData::DigitalResult");

    m_clock.start();
    initRun();
    const auto failRun = [this](Stage stage, const QString &message) {
        QString finalMessage = message;
        if (isCancelled()) {
            finalMessage = QStringLiteral("已取消生成");
        }
        addLog(stage, finalMessage, StudioData::Tone::Muted, false);
        emit finished(false, finalMessage, DigitalResult());
    };

    const QString cacheDir = m_request.cacheDir.trimmed();
    m_workDir = QDir(cacheDir).filePath(
        QStringLiteral("runs/run_%1_%2")
            .arg(m_request.runId)
            .arg(QDateTime::currentMSecsSinceEpoch()));
    if (!QDir().mkpath(m_workDir)) {
        failRun(Stage::Parse,
                QStringLiteral("无法创建数字人临时目录：%1").arg(m_workDir));
        return;
    }

    HttpClient http;
    ApiClient api(&http);
    CapCutClient capcut(&http);
    AssetsClient assets(&http);

    QString error;
    if (!prepareAvatar(&capcut, &http, &error)) {
        failRun(Stage::Parse, error);
        return;
    }
    if (isCancelled()) {
        emit finished(false, QStringLiteral("已取消生成"), DigitalResult());
        return;
    }
    if (!prepareVoice(&api, &capcut, &error)) {
        failRun(Stage::Voice, error);
        return;
    }
    if (isCancelled()) {
        emit finished(false, QStringLiteral("已取消生成"), DigitalResult());
        return;
    }
    if (!driveAvatar(&api, &error)) {
        failRun(Stage::Drive, error);
        return;
    }
    if (isCancelled()) {
        emit finished(false, QStringLiteral("已取消生成"), DigitalResult());
        return;
    }
    if (!composeDraft(&capcut, &assets, &api, &http, &error)) {
        failRun(Stage::Render, error);
        return;
    }

    m_run.done = true;
    m_run.progress = 100.0;
    m_run.etaSeconds = 0;
    m_run.stage = Stage::Render;
    for (StageState &stage : m_run.stages) {
        stage.status = StudioData::StageStatus::Done;
        stage.progress = 100.0;
    }
    emitRun();

    emit finished(true, QString(), buildResult());
}

void PipelineService::initRun()
{
    m_run = DigitalData::initialRun(m_request.project, m_request.runId);
    m_run.stages[0].status = StudioData::StageStatus::Running;
    m_run.stages[0].detail = QStringLiteral("准备开始…");
    m_run.totalMs = 90000;
    m_run.elapsedMs = 0;
    m_run.progress = 0.0;
    m_run.etaSeconds = 90;
    m_run.previewKeywords =
        DigitalData::keywords(m_request.project.script,
                              DigitalData::getTemplate(
                                  m_request.project.templateId));
    emit runUpdated(m_run);
}

void PipelineService::setStage(Stage stage, StudioData::StageStatus status,
                               double progress, const QString &detail)
{
    for (StageState &item : m_run.stages) {
        if (item.key == stage) {
            item.status = status;
            item.progress = qBound(0.0, progress, 100.0);
            item.detail = detail;
            break;
        }
    }
    m_run.stage = stage;
    emitRun();
}

void PipelineService::finishStage(Stage stage, const QString &detail)
{
    setStage(stage, StudioData::StageStatus::Done, 100.0, detail);
}

namespace {

QString digitalStageName(Stage stage)
{
    switch (stage) {
    case Stage::Parse:
        return QStringLiteral("Parse");
    case Stage::Voice:
        return QStringLiteral("Voice");
    case Stage::Drive:
        return QStringLiteral("Drive");
    case Stage::Render:
        return QStringLiteral("Render");
    }
    return QStringLiteral("Unknown");
}

} // namespace

void PipelineService::addLog(Stage stage, const QString &text,
                             StudioData::Tone tone, bool degradedReport)
{
    LogEntry entry;
    entry.id = QStringLiteral("log-%1").arg(++m_logSeq);
    entry.stage = stage;
    entry.atMs = m_clock.isValid() ? m_clock.elapsed() : 0;
    entry.text = text;
    entry.tone = tone;
    m_run.logs.append(entry);
    if (m_run.logs.size() > 300) {
        m_run.logs.remove(0, m_run.logs.size() - 300);
    }
    // 过程日志同时写入应用日志文件：上报只附带 Qt 日志，失败前必须留下根因。
    if (tone == StudioData::Tone::Muted) {
        qWarning().noquote() << "[digital]" << text;
        if (degradedReport) {
            const QString detail = QStringLiteral(
                "runId=%1; stage=%2; progress=%3; elapsedMs=%4; log=%5")
                .arg(m_request.runId)
                .arg(digitalStageName(stage))
                .arg(m_run.progress, 0, 'f', 1)
                .arg(m_run.elapsedMs)
                .arg(text);
            Telemetry::reportDegraded(QStringLiteral("digital"), text, detail,
                                      QString::number(m_request.runId),
                                      digitalStageName(stage));
        }
    } else {
        qInfo().noquote() << "[digital]" << text;
    }
    emitRun();
}

void PipelineService::updateOverall()
{
    static const QHash<Stage, double> weights = {
        {Stage::Parse, 8.0},
        {Stage::Voice, 22.0},
        {Stage::Drive, 40.0},
        {Stage::Render, 30.0},
    };
    double total = 0.0;
    for (const StageState &stage : m_run.stages) {
        const double weight = weights.value(stage.key, 25.0);
        if (stage.status == StudioData::StageStatus::Done) {
            total += weight;
        } else if (stage.status == StudioData::StageStatus::Running) {
            total += weight * stage.progress / 100.0;
        }
    }
    m_run.progress = m_run.done ? 100.0 : qBound(0.0, total, 99.0);

    const QStringList lines = DigitalData::scriptLines(m_request.project.script);
    double voiceProgress = 0.0;
    double driveProgress = 0.0;
    double renderProgress = 0.0;
    for (const StageState &stage : m_run.stages) {
        if (stage.key == Stage::Voice) {
            voiceProgress = stage.progress;
        } else if (stage.key == Stage::Drive) {
            driveProgress = stage.progress;
        } else if (stage.key == Stage::Render) {
            renderProgress = stage.progress;
        }
    }
    m_run.voiceProgress = voiceProgress;
    m_run.mouthSyncProgress = driveProgress;
    m_run.subtitleCount = m_subtitleCount;
    if (!lines.isEmpty()) {
        const double base = m_run.stage == Stage::Parse
            ? 0.0
            : (m_run.stage == Stage::Voice ? voiceProgress : 100.0);
        const int index = qBound(
            0, int(base / 100.0 * lines.size()), lines.size() - 1);
        m_run.previewCaption = lines.value(index);
    }
    if (m_audioDurationMs > 0) {
        m_run.durationLabel = DigitalData::formatElapsed(m_audioDurationMs);
        m_run.totalFrames = int(m_audioDurationMs / 1000 * 30);
        m_run.renderedFrames =
            qRound(renderProgress / 100.0 * m_run.totalFrames);
    }
}

void PipelineService::emitRun()
{
    if (m_clock.isValid()) {
        m_run.elapsedMs = m_clock.elapsed();
    }
    updateOverall();
    const qint64 expected =
        qMax<qint64>(90000, 60000 + m_audioDurationMs * 2);
    const double progress = qMax(1.0, m_run.progress);
    const qint64 measured =
        qint64(double(m_run.elapsedMs) * 100.0 / progress);
    const qint64 estimatedTotal = qMax(expected, measured);
    m_run.totalMs = qMax(estimatedTotal, m_run.elapsedMs);
    m_run.etaSeconds = m_run.done
        ? 0
        : qMax(5, int((m_run.totalMs - m_run.elapsedMs) / 1000));
    emit runUpdated(m_run);
}

bool PipelineService::prepareAvatar(CapCutClient *capcut, HttpClient *http,
                                    QString *error)
{
    setStage(Stage::Parse, StudioData::StageStatus::Running, 2.0,
             QStringLiteral("正在校验数字人形象与口播文案"));
    const DigitalProject &project = m_request.project;
    if (!project.hasAvatar) {
        if (error) {
            *error = QStringLiteral("请先选择或上传数字人形象。");
        }
        return false;
    }
    if (project.avatar.sample) {
        if (error) {
            *error = QStringLiteral(
                "示例形象仅用于界面预览，请选择预置数字人或上传本地正脸视频"
                "后再生成。");
        }
        return false;
    }

    // 预置数字人首次使用时解析素材地址并下载到本地，后续直接复用缓存。
    QString sourcePath = project.avatar.filePath.trimmed();
    if (project.avatar.preset) {
        DigitalData::DigitalAvatar cached = project.avatar;
        AvatarCache::applyLocalState(&cached);
        if (!cached.filePath.isEmpty()) {
            sourcePath = cached.filePath;
            m_request.project.avatar = cached;
        } else {
            setStage(Stage::Parse, StudioData::StageStatus::Running, 3.0,
                     QStringLiteral("正在下载预置数字人视频"));
            int lastPercent = -1;
            const auto onProgress = [this,
                                     &lastPercent](qint64 received,
                                                   qint64 total) {
                if (total <= 0) {
                    return;
                }
                const int percent = int(qBound<qint64>(
                    qint64(0), received * 100 / total, qint64(100)));
                if (percent == lastPercent) {
                    return;
                }
                lastPercent = percent;
                setStage(Stage::Parse, StudioData::StageStatus::Running,
                         3.0 + 22.0 * percent / 100.0,
                         QStringLiteral("正在下载预置数字人视频 %1%")
                             .arg(percent));
            };
            QString downloadPath;
            QString downloadError;
            if (!AvatarCache::ensureVideo(
                    http, project.avatar, &downloadPath, &downloadError,
                    onProgress, [this] { return isCancelled(); })) {
                if (error) {
                    *error = downloadError;
                }
                return false;
            }
            sourcePath = downloadPath;
            DigitalData::DigitalAvatar downloaded = project.avatar;
            AvatarCache::applyLocalState(&downloaded);
            m_request.project.avatar = downloaded;
            addLog(Stage::Parse,
                   QStringLiteral("预置数字人视频已缓存到本地，后续无需重复下载"),
                   StudioData::Tone::Ok);
        }
    }
    if (sourcePath.isEmpty() || !QFileInfo::exists(sourcePath)) {
        if (error) {
            *error = project.avatar.preset
                ? QStringLiteral("预置数字人视频尚未下载完成，请稍后重试。")
                : QStringLiteral("人像视频文件不存在，请重新上传。");
        }
        return false;
    }
    const StudioData::MixcutScriptStats stats =
        StudioData::mixcutScriptStats(project.script);
    if (stats.chars <= 0) {
        if (error) {
            *error = QStringLiteral("口播文案为空，请先生成 AI 口播稿。");
        }
        return false;
    }

    qint64 sourceDurationMs = 0;
    if (!FfmpegUtils::mediaDurationMs(sourcePath, &sourceDurationMs)
        || sourceDurationMs <= 0) {
        if (error) {
            *error = QStringLiteral("无法读取人像视频时长，请换一个 MP4 / MOV 文件。");
        }
        return false;
    }
    if (sourceDurationMs < 2000) {
        if (error) {
            *error = QStringLiteral("人像视频至少需要 2 秒。");
        }
        return false;
    }
    addLog(Stage::Parse,
           QStringLiteral("读取人像视频：%1 秒 · %2 字文案")
               .arg(sourceDurationMs / 1000.0, 0, 'f', 1)
               .arg(stats.chars),
           StudioData::Tone::Info);

    const QPair<int, int> canvas = canvasSize(project.ratio);
    m_canvasWidth = canvas.first;
    m_canvasHeight = canvas.second;
    const QString normalized =
        QDir(m_workDir).filePath(QStringLiteral("avatar_source.mp4"));
    setStage(Stage::Parse, StudioData::StageStatus::Running, 15.0,
             QStringLiteral("正在统一画幅与帧率"));
    QString mediaError;
    if (!MediaUtils::normalizeAvatarVideo(
            sourcePath, normalized, canvas.first, canvas.second,
            kAvatarMaxSeconds, &mediaError)) {
        if (error) {
            *error = QStringLiteral("人像视频预处理失败：%1").arg(mediaError);
        }
        return false;
    }
    qint64 normalizedDurationMs = 0;
    FfmpegUtils::mediaDurationMs(normalized, &normalizedDurationMs);
    m_avatarDurationMs = normalizedDurationMs;
    const qint64 normalizedSize = QFileInfo(normalized).size();
    if (normalizedSize > 300LL * 1024 * 1024) {
        if (error) {
            *error = QStringLiteral("人像视频超过 300MB，请上传更短的视频。");
        }
        return false;
    }
    addLog(Stage::Parse,
           QStringLiteral("视频已统一为 %1×%2 / 30fps · %3")
               .arg(canvas.first)
               .arg(canvas.second)
               .arg(formatFileSize(normalizedSize)),
           StudioData::Tone::Ai);

    setStage(Stage::Parse, StudioData::StageStatus::Running, 55.0,
             QStringLiteral("正在上传人像视频"));
    QString uploadError;
    if (!capcut->uploadFile(normalized, m_request.apiKey, &m_avatarUrl,
                            &uploadError)) {
        if (error) {
            *error = QStringLiteral("上传人像视频失败：%1").arg(uploadError);
        }
        return false;
    }
    addLog(Stage::Parse, QStringLiteral("人像视频已上传，准备驱动口型"),
           StudioData::Tone::Ok);
    finishStage(
        Stage::Parse,
        QStringLiteral("%1 字 · %2")
            .arg(stats.chars)
            .arg(canvas.first == 1080 ? QStringLiteral("9:16")
                                      : QStringLiteral("16:9")));
    return true;
}

bool PipelineService::prepareVoice(ApiClient *api, CapCutClient *capcut,
                                   QString *error)
{
    if (!api || !capcut) {
        if (error) {
            *error = QStringLiteral("语音合成客户端未初始化。");
        }
        return false;
    }
    const DigitalProject &project = m_request.project;
    const DigitalVoice voice =
        DigitalData::getVoice(project.voiceId, project.clonedVoices);
    const QString model = ApiClient::ttsModelForVoice(voice);
    setStage(Stage::Voice, StudioData::StageStatus::Running, 2.0,
             QStringLiteral("准备配音"));
    if (voice.cloned && model.isEmpty()) {
        if (error) {
            *error = QStringLiteral(
                "克隆音色「%1」缺少合成模型，请重新克隆。").arg(voice.name);
        }
        return false;
    }
    const double speed = DigitalData::clampVoiceSpeed(project.voiceSpeed);
    addLog(Stage::Voice,
           QStringLiteral("使用%1「%2」按 %3 语速逐句合成配音")
               .arg(voice.cloned ? QStringLiteral("我的声音")
                                 : QStringLiteral("音色"),
                    voice.name,
                    DigitalData::voiceSpeedLabel(speed)),
           StudioData::Tone::Info);

    const QString key = QString::fromLatin1(
        QCryptographicHash::hash(
            QStringLiteral("%1|%2|%3|%4")
                .arg(model, voice.id,
                     QString::number(speed, 'f', 1), project.script)
                .toUtf8(),
            QCryptographicHash::Sha1)
            .toHex());
    const QString ttsDir = QDir(m_request.cacheDir).filePath(QStringLiteral("tts"));
    const QString cachedPath =
        QDir(ttsDir).filePath(QStringLiteral("%1.mp3").arg(key));
    qint64 durationMs = 0;
    bool cacheValid = QFileInfo::exists(cachedPath)
        && FfmpegUtils::mediaDurationMs(cachedPath, &durationMs)
        && durationMs > 0;
    const QString audioPath = cachedPath;
    if (cacheValid) {
        addLog(Stage::Voice, QStringLiteral("复用已合成的配音，跳过重复计费"),
               StudioData::Tone::Ai);
        setStage(Stage::Voice, StudioData::StageStatus::Running, 78.0,
                 QStringLiteral("复用已合成配音"));
    } else {
        if (!QDir().mkpath(ttsDir)) {
            if (error) {
                *error = QStringLiteral("无法创建配音缓存目录：%1").arg(ttsDir);
            }
            return false;
        }
        const QStringList chunks = splitTtsText(project.script);
        if (chunks.isEmpty()) {
            if (error) {
                *error = QStringLiteral("口播文案没有可合成的文字。");
            }
            return false;
        }
        const QString partDir =
            QDir(m_workDir).filePath(QStringLiteral("tts"));
        if (!QDir().mkpath(partDir)) {
            if (error) {
                *error = QStringLiteral("无法创建配音临时目录。");
            }
            return false;
        }
        QStringList parts;
        for (int index = 0; index < chunks.size(); ++index) {
            if (isCancelled()) {
                if (error) {
                    *error = QStringLiteral("已取消生成");
                }
                return false;
            }
            const int percent =
                5 + int(double(index) / chunks.size() * 65.0);
            setStage(Stage::Voice, StudioData::StageStatus::Running, percent,
                     QStringLiteral("正在合成配音 %1/%2")
                         .arg(index + 1)
                         .arg(chunks.size()));
            const QString partPath = QDir(partDir).filePath(
                QStringLiteral("part_%1.mp3")
                    .arg(index, 3, 10, QLatin1Char('0')));
            QString synthError;
            const auto status = [this, percent](const QString &text) {
                setStage(Stage::Voice, StudioData::StageStatus::Running,
                         percent, text);
            };
            if (!api->synthesizeSpeech(m_request.gatewayBaseUrl,
                                       m_request.apiKey, chunks.at(index),
                                       voice, speed, partPath, &synthError,
                                       status)) {
                if (error) {
                    *error = QStringLiteral("配音合成失败：%1").arg(synthError);
                }
                return false;
            }
            parts.append(partPath);
        }
        setStage(Stage::Voice, StudioData::StageStatus::Running, 72.0,
                 QStringLiteral("正在拼接配音"));
        QString concatError;
        if (!MediaUtils::concatAudio(parts, cachedPath, &concatError)) {
            if (error) {
                *error = QStringLiteral("配音拼接失败：%1").arg(concatError);
            }
            return false;
        }
        if (!FfmpegUtils::mediaDurationMs(cachedPath, &durationMs)
            || durationMs <= 0) {
            if (error) {
                *error = QStringLiteral("无法读取配音时长。");
            }
            return false;
        }
    }

    // 视频对口型接口要求音频 2–120 秒；剪映云渲染还要求成片大于 3 秒。
    if (durationMs < 3500) {
        if (error) {
            *error = QStringLiteral("配音时长不足 3.5 秒，请补充口播文案。");
        }
        return false;
    }
    if (durationMs > 120000) {
        if (error) {
            *error = QStringLiteral(
                "配音时长 %1，超过视频对口型 120 秒上限，请精简文案后重新生成。")
                         .arg(DigitalData::formatElapsed(durationMs));
        }
        return false;
    }
    m_audioDurationMs = durationMs;
    addLog(Stage::Voice,
           QStringLiteral("配音已合成 · %1")
               .arg(DigitalData::formatElapsed(durationMs)),
           StudioData::Tone::Ai);

    setStage(Stage::Voice, StudioData::StageStatus::Running, 86.0,
             QStringLiteral("正在上传配音"));
    QString uploadError;
    if (!capcut->uploadFile(audioPath, m_request.apiKey, &m_audioUrl,
                            &uploadError)) {
        if (error) {
            *error = QStringLiteral("上传配音失败：%1").arg(uploadError);
        }
        return false;
    }
    finishStage(
        Stage::Voice,
        QStringLiteral("%1 · %2")
            .arg(voice.name, DigitalData::formatElapsed(durationMs)));
    return true;
}

bool PipelineService::driveAvatar(ApiClient *api, QString *error)
{
    if (!api) {
        if (error) {
            *error = QStringLiteral("数字人客户端未初始化。");
        }
        return false;
    }
    setStage(Stage::Drive, StudioData::StageStatus::Running, 2.0,
             QStringLiteral("提交视频对口型任务"));
    QString taskId;
    QString submitError;
    if (!api->submitAvatarVideo(m_request.gatewayBaseUrl, m_request.apiKey,
                                m_avatarUrl, m_audioUrl, true, &taskId,
                                &submitError)) {
        if (error) {
            *error = submitError;
        }
        return false;
    }
    addLog(Stage::Drive,
           QStringLiteral("已提交口型驱动任务：%1").arg(taskId),
           StudioData::Tone::Info);

    QElapsedTimer clock;
    clock.start();
    int lastProgress = -1;
    QString lastStatus;
    int consecutiveErrors = 0;
    bool succeeded = false;
    while (clock.elapsed() < kAvatarTimeoutMs) {
        if (isCancelled()) {
            if (error) {
                *error = QStringLiteral("已取消生成");
            }
            return false;
        }
        AvatarTaskStatus status;
        QString statusError;
        if (!api->pollAvatarVideo(m_request.gatewayBaseUrl, m_request.apiKey,
                                  taskId, &status, &statusError,
                                  [this] { return isCancelled(); })) {
            if (isCancelled()) {
                if (error) {
                    *error = QStringLiteral("已取消生成");
                }
                return false;
            }
            ++consecutiveErrors;
            addLog(Stage::Drive,
                   QStringLiteral("查询口型任务失败，正在重试：%1")
                       .arg(statusError),
                   StudioData::Tone::Muted);
            if (consecutiveErrors >= 5) {
                if (error) {
                    *error = QStringLiteral("查询口型任务连续失败：%1")
                                 .arg(statusError);
                }
                return false;
            }
            QThread::msleep(kAvatarPollMs);
            continue;
        }
        consecutiveErrors = 0;
        const QString state = status.status.toLower();
        if (state == QLatin1String("succeeded")) {
            if (status.videoUrl.isEmpty()) {
                if (error) {
                    *error = QStringLiteral("口型任务完成，但没有返回成片地址。");
                }
                return false;
            }
            m_avatarOutputUrl = status.videoUrl;
            succeeded = true;
            break;
        }
        if (state == QLatin1String("failed")
            || state == QLatin1String("expired")) {
            if (error) {
                *error = status.error.isEmpty()
                    ? QStringLiteral("口型驱动任务%1。")
                          .arg(state == QLatin1String("expired")
                                   ? QStringLiteral("超时")
                                   : QStringLiteral("失败"))
                    : QStringLiteral("口型驱动失败：%1").arg(status.error);
            }
            return false;
        }

        const int percent = 5 + int(status.progress * 0.90);
        const QString detail = state == QLatin1String("queued")
            ? QStringLiteral("排队等待口型驱动…")
            : QStringLiteral("口型驱动中 %1%").arg(status.progress);
        setStage(Stage::Drive, StudioData::StageStatus::Running, percent,
                 detail);
        if (state != lastStatus || status.progress >= lastProgress + 20) {
            addLog(Stage::Drive, detail, StudioData::Tone::Ai);
            lastProgress = status.progress;
            lastStatus = state;
        }
        QThread::msleep(kAvatarPollMs);
    }
    if (!succeeded) {
        if (error) {
            *error = QStringLiteral("口型驱动超时，请稍后重试。");
        }
        return false;
    }
    addLog(Stage::Drive, QStringLiteral("口型与语音已逐帧对齐"),
           StudioData::Tone::Ok);
    finishStage(Stage::Drive, QStringLiteral("口型同步已对齐"));
    return true;
}

bool PipelineService::composeDraft(CapCutClient *capcut, AssetsClient *assets,
                                   ApiClient *api, HttpClient *http,
                                   QString *error)
{
    if (!capcut || !http) {
        if (error) {
            *error = QStringLiteral("成片合成客户端未初始化。");
        }
        return false;
    }
    const DigitalProject &project = m_request.project;
    const QPair<int, int> canvas = canvasSize(project.ratio);
    setStage(Stage::Render, StudioData::StageStatus::Running, 1.0,
             QStringLiteral("准备包装成片"));

    QVector<CaptionCue> captions;
    if (!buildCaptions(api, &captions, error)) {
        return false;
    }
    if (captions.isEmpty()) {
        if (error) {
            *error = QStringLiteral("没有可用的字幕内容。");
        }
        return false;
    }

    setStage(Stage::Render, StudioData::StageStatus::Running, 10.0,
             QStringLiteral("创建剪映草稿"));
    if (!capcut->createDraft(canvas.first, canvas.second, &m_draftUrl,
                             &m_draftId, error)) {
        return false;
    }
    addLog(Stage::Render,
           QStringLiteral("已创建 %1×%2 剪映草稿")
               .arg(canvas.first)
               .arg(canvas.second),
           StudioData::Tone::Info);

    setStage(Stage::Render, StudioData::StageStatus::Running, 16.0,
             QStringLiteral("写入数字人视频轨"));
    const qint64 totalUs = qMax<qint64>(2000000, m_audioDurationMs * 1000);
    QString videoError;
    // 画面静音、配音单独成轨：无论对口型接口是否带回音轨，都保证成片有且
    // 只有一条与口型同步的配音，不会出现重音或无声。
    if (!capcut->addVideo(m_draftUrl, m_avatarOutputUrl, 0, totalUs, 0.0,
                          &videoError)) {
        if (error) {
            *error = QStringLiteral("写入数字人视频失败：%1").arg(videoError);
        }
        return false;
    }
    CapCutAudioInfo voiceAudio;
    voiceAudio.url = m_audioUrl;
    voiceAudio.startUs = 0;
    voiceAudio.endUs = totalUs;
    voiceAudio.volume = 1.0;
    voiceAudio.durationUs = totalUs;
    QString voiceAudioError;
    if (!capcut->addAudios(m_draftUrl, {voiceAudio}, &voiceAudioError)) {
        if (error) {
            *error = QStringLiteral("写入配音音轨失败：%1").arg(voiceAudioError);
        }
        return false;
    }
    addLog(Stage::Render, QStringLiteral("数字人视频与配音已铺入主轨"),
           StudioData::Tone::Info);

    setStage(Stage::Render, StudioData::StageStatus::Running, 22.0,
             QStringLiteral("写入片头标题"));
    addTitleTrack(capcut, m_draftUrl, error);

    setStage(Stage::Render, StudioData::StageStatus::Running, 28.0,
             QStringLiteral("写入智能字幕"));
    if (!addCaptionTrack(capcut, m_draftUrl, captions, error)) {
        return false;
    }
    m_subtitleCount = captions.size();

    setStage(Stage::Render, StudioData::StageStatus::Running, 36.0,
             QStringLiteral("匹配背景音乐"));
    addBgmTrack(capcut, assets, m_draftUrl, error);

    if (!renderAndDownload(capcut, http, m_draftUrl, error)) {
        return false;
    }
    if (!downloadDraft(capcut, error)) {
        return false;
    }
    finishStage(
        Stage::Render,
        QStringLiteral("%1 · %2")
            .arg(DigitalData::formatElapsed(
                     m_outputDurationMs > 0 ? m_outputDurationMs
                                            : m_audioDurationMs),
                 formatFileSize(QFileInfo(m_videoPath).size())));
    return true;
}

bool PipelineService::buildCaptions(ApiClient *api,
                                    QVector<CaptionCue> *captions,
                                    QString *error)
{
    const DigitalProject &project = m_request.project;
    const DigitalTemplate tmpl =
        DigitalData::getTemplate(project.templateId);
    const auto pack = packFor(tmpl);
    setStage(Stage::Render, StudioData::StageStatus::Running, 2.0,
             QStringLiteral("正在生成字幕时间线"));

    QVector<CaptionCue> built;
    if (api) {
        QVector<AlignedCaption> aligned;
        QString alignError;
        if (api->alignCaptions(m_request.apiKey, m_audioUrl, project.script,
                               pack.maxChars, &aligned, &alignError)) {
            const qint64 durationUs = m_audioDurationMs * 1000;
            for (const AlignedCaption &line : aligned) {
                CaptionCue cue;
                cue.startUs = qBound<qint64>(0, line.startUs,
                                             qMax<qint64>(0, durationUs - 1000));
                cue.endUs = qBound<qint64>(cue.startUs + 1000, line.endUs,
                                           durationUs);
                cue.text = line.text;
                built.append(cue);
            }
            addLog(Stage::Render,
                   QStringLiteral("字幕与配音对齐完成 · %1 条")
                       .arg(built.size()),
                   StudioData::Tone::Ai);
        } else {
            addLog(Stage::Render,
                   QStringLiteral("字幕对齐失败，已按文案与配音时长估算：%1")
                       .arg(alignError),
                   StudioData::Tone::Muted);
        }
    }
    if (built.isEmpty()) {
        built = estimateCaptions(pack.maxChars);
    }
    if (built.isEmpty()) {
        if (error) {
            *error = QStringLiteral("无法生成字幕时间线。");
        }
        return false;
    }
    if (captions) {
        *captions = built;
    }
    m_subtitleCount = built.size();
    setStage(Stage::Render, StudioData::StageStatus::Running, 8.0,
             QStringLiteral("字幕时间线已就绪 · %1 条").arg(built.size()));
    return true;
}

QVector<CaptionCue> PipelineService::estimateCaptions(int maxChars) const
{
    const QStringList lines =
        splitCaptionLines(m_request.project.script, maxChars);
    QVector<CaptionCue> captions;
    if (lines.isEmpty()) {
        return captions;
    }
    const qint64 durationUs = qMax<qint64>(2000000, m_audioDurationMs * 1000);
    int totalChars = 0;
    for (const QString &line : lines) {
        totalChars += qMax(1, line.size());
    }
    qint64 cursor = 0;
    for (int index = 0; index < lines.size(); ++index) {
        const bool last = index == lines.size() - 1;
        qint64 end = durationUs;
        if (!last) {
            const double share =
                double(qMax(1, lines.at(index).size())) / totalChars;
            qint64 span = qRound(durationUs * share);
            span = qMax<qint64>(400000, span);
            const int remaining = lines.size() - index - 1;
            end = qMin(cursor + span, durationUs - remaining * 300000);
            end = qMax(end, cursor + 200000);
            end = qMin(end, durationUs);
        }
        if (end <= cursor) {
            end = qMin(durationUs, cursor + 200000);
        }
        if (end > cursor) {
            CaptionCue cue;
            cue.startUs = cursor;
            cue.endUs = end;
            cue.text = lines.at(index);
            captions.append(cue);
        }
        cursor = end;
        if (cursor >= durationUs) {
            break;
        }
    }
    return captions;
}

bool PipelineService::addTitleTrack(CapCutClient *capcut,
                                    const QString &draftUrl, QString *error)
{
    Q_UNUSED(error);
    const DigitalProject &project = m_request.project;
    const DigitalTemplate tmpl =
        DigitalData::getTemplate(project.templateId);
    const auto pack = packFor(tmpl);
    const QString title = titleForProject(project);
    if (title.isEmpty()) {
        return true;
    }
    const QPair<int, int> canvas = canvasSize(project.ratio);
    const qint64 durationUs = qMax<qint64>(2000000, m_audioDurationMs * 1000);
    const qint64 titleEndUs =
        qMin<qint64>(3500000, qMax<qint64>(1800000, durationUs / 5));

    CaptionStyle style;
    style.font = pack.font;
    style.fontSize = qMax(16, pack.fontSize + 4);
    style.textColor = pack.textColor;
    style.borderColor = pack.borderColor;
    style.borderAlpha = 0.65;
    style.borderWidth = 30.0;
    style.alignment = 1;
    style.transformY = canvas.second * 0.30;
    style.hasShadow = true;
    style.shadowAlpha = 0.5;
    style.shadowDiffuse = 12.0;
    style.shadowDistance = 5.0;

    CaptionCue cue;
    cue.startUs = 0;
    cue.endUs = titleEndUs;
    cue.text = title;
    cue.inAnimation = QStringLiteral("渐显");
    cue.inAnimationDurationUs = 200000;

    QString titleError;
    if (!capcut->addCaptions(draftUrl, {cue}, style, &titleError)) {
        addLog(Stage::Render,
               QStringLiteral("片头标题写入失败，已跳过：%1").arg(titleError),
               StudioData::Tone::Muted);
        return true;
    }
    addLog(Stage::Render, QStringLiteral("生成片头标题「%1」").arg(title),
           StudioData::Tone::Ai);
    return true;
}

bool PipelineService::addCaptionTrack(
    CapCutClient *capcut, const QString &draftUrl,
    const QVector<CaptionCue> &captions, QString *error)
{
    const DigitalProject &project = m_request.project;
    const DigitalTemplate tmpl =
        DigitalData::getTemplate(project.templateId);
    const auto pack = packFor(tmpl);
    const QPair<int, int> canvas = canvasSize(project.ratio);

    CaptionStyle style;
    style.font = pack.font;
    style.fontSize = pack.fontSize;
    style.textColor = pack.textColor;
    style.borderColor = pack.borderColor;
    style.borderAlpha = 0.55;
    style.borderWidth = 24.0;
    style.alignment = 1;
    style.transformY = -canvas.second * 0.38;
    style.hasShadow = true;
    style.shadowAlpha = 0.5;
    style.shadowDiffuse = 10.0;
    style.shadowDistance = 4.0;
    style.lineMaxWidth = 1.0;

    QStringList templateKeywords =
        DigitalData::keywords(project.script, tmpl);
    // AI 写稿返回的话题通常就是内容关键词，一并参与字幕高亮。
    for (QString topic : project.scriptTags) {
        topic.remove(QLatin1Char('#'));
        topic = topic.trimmed();
        if (!topic.isEmpty() && !templateKeywords.contains(topic)) {
            templateKeywords.append(topic);
        }
    }
    QVector<CaptionCue> cues = captions;
    for (CaptionCue &cue : cues) {
        QStringList hits;
        for (const QString &keyword : templateKeywords) {
            if (cue.text.contains(keyword)) {
                hits.append(keyword);
            }
        }
        if (!hits.isEmpty()) {
            cue.keyword = hits.join(QLatin1Char('|'));
            cue.keywordColor = tmpl.accent.name();
            cue.keywordBorderColor = pack.borderColor;
            cue.keywordFont = pack.font;
            cue.keywordFontSize = pack.fontSize + 2;
        }
    }

    QString captionError;
    if (!capcut->addCaptions(draftUrl, cues, style, &captionError)) {
        if (error) {
            *error = QStringLiteral("写入智能字幕失败：%1").arg(captionError);
        }
        return false;
    }
    addLog(Stage::Render,
           QStringLiteral("智能字幕已写入 · %1 条").arg(cues.size()),
           StudioData::Tone::Ok);
    return true;
}

bool PipelineService::addBgmTrack(CapCutClient *capcut, AssetsClient *assets,
                                  const QString &draftUrl, QString *error)
{
    Q_UNUSED(error);
    if (!m_request.includeBgm) {
        addLog(Stage::Render, QStringLiteral("BGM 已在成片设置中关闭"),
               StudioData::Tone::Muted, false);
        return true;
    }
    BgmTrack track;
    QString bgmError;
    if (!assets || !assets->randomBgm(&track, &bgmError)) {
        addLog(Stage::Render,
               QStringLiteral("BGM 获取失败，已跳过：%1").arg(bgmError),
               StudioData::Tone::Muted);
        return true;
    }
    m_bgmName = track.name;
    const qint64 totalUs = qMax<qint64>(2000000, m_audioDurationMs * 1000);
    const qint64 bgmUs = track.durationMs > 0
        ? track.durationMs * 1000
        : 60LL * 1000 * 1000;
    QVector<CapCutAudioInfo> audios;
    for (qint64 start = 0; start < totalUs; start += bgmUs) {
        CapCutAudioInfo audio;
        audio.url = track.url;
        audio.startUs = start;
        audio.endUs = qMin(totalUs, start + bgmUs);
        audio.volume = 0.10;
        audio.durationUs = bgmUs;
        audios.append(audio);
        if (audios.size() >= 60) {
            break;
        }
    }
    QString audioError;
    if (!capcut->addAudios(draftUrl, audios, &audioError)) {
        addLog(Stage::Render,
               QStringLiteral("BGM 写入失败，已跳过：%1").arg(audioError),
               StudioData::Tone::Muted);
        m_bgmName.clear();
        return true;
    }
    addLog(Stage::Render,
           QStringLiteral("已加入 BGM：%1").arg(m_bgmName),
           StudioData::Tone::Ai);
    return true;
}

bool PipelineService::renderAndDownload(CapCutClient *capcut, HttpClient *http,
                                        const QString &draftUrl,
                                        QString *error)
{
    setStage(Stage::Render, StudioData::StageStatus::Running, 38.0,
             QStringLiteral("提交云端渲染"));
    QString renderError;
    if (!capcut->genVideo(draftUrl, m_request.apiKey, &renderError)) {
        if (error) {
            *error = QStringLiteral("提交云端渲染失败：%1").arg(renderError);
        }
        return false;
    }
    addLog(Stage::Render, QStringLiteral("云端渲染任务已提交"),
           StudioData::Tone::Info);

    QElapsedTimer clock;
    clock.start();
    int lastProgress = -1;
    QString lastStatus;
    QString lastPollError;
    QString videoUrl;
    bool renderCompleted = false;
    while (clock.elapsed() < kRenderTimeoutMs) {
        if (isCancelled()) {
            if (error) {
                *error = QStringLiteral("已取消生成");
            }
            return false;
        }
        CapCutVideoStatus status;
        QString statusError;
        if (!capcut->genVideoStatus(draftUrl, &status, &statusError)) {
            lastPollError = statusError;
            addLog(Stage::Render,
                   QStringLiteral("查询渲染状态失败，正在重试：%1")
                       .arg(statusError),
                   StudioData::Tone::Muted);
            QThread::msleep(kRenderPollMs);
            continue;
        }
        const QString state = status.status.toLower();
        if (state == QLatin1String("completed")) {
            renderCompleted = true;
            videoUrl = status.videoUrl;
            break;
        }
        if (state == QLatin1String("failed")) {
            if (error) {
                *error = status.errorMessage.isEmpty()
                    ? QStringLiteral("云端渲染失败。")
                    : QStringLiteral("云端渲染失败：%1")
                          .arg(status.errorMessage);
            }
            return false;
        }
        const int percent = 38 + int(status.progress * 0.40);
        setStage(Stage::Render, StudioData::StageStatus::Running, percent,
                 QStringLiteral("云端渲染中 %1%").arg(status.progress));
        if (state != lastStatus || status.progress >= lastProgress + 15) {
            addLog(Stage::Render,
                   QStringLiteral("云端渲染中 %1%").arg(status.progress),
                   StudioData::Tone::Info);
            lastProgress = status.progress;
            lastStatus = state;
        }
        QThread::msleep(kRenderPollMs);
    }
    if (videoUrl.trimmed().isEmpty()) {
        if (error) {
            if (renderCompleted) {
                *error = QStringLiteral("云端渲染完成，但没有返回成片地址。");
            } else {
                *error = QStringLiteral("云端渲染超时（超过 30 分钟），请稍后在剪映草稿中查看。");
                if (!lastPollError.isEmpty()) {
                    *error += QStringLiteral("（最近状态查询错误：%1）")
                                  .arg(lastPollError);
                }
            }
        }
        return false;
    }

    m_generatedAt = QDateTime::currentMSecsSinceEpoch();
    m_resultId = QStringLiteral("digital-%1").arg(m_generatedAt);
    m_renderVideoUrl = videoUrl;
    const DigitalTemplate tmpl =
        DigitalData::getTemplate(m_request.project.templateId);
    QString baseName = titleForProject(m_request.project);
    if (baseName.isEmpty()) {
        baseName = tmpl.name;
    }
    baseName = ::MediaUtils::sanitizeFileComponent(baseName, 24);
    if (baseName.isEmpty()) {
        baseName = QStringLiteral("数字人口播");
    }
    if (!QDir().mkpath(m_request.outputDir)) {
        if (error) {
            *error = QStringLiteral("无法创建成片输出目录：%1")
                         .arg(m_request.outputDir);
        }
        return false;
    }
    m_videoPath = QDir(m_request.outputDir).filePath(
        QStringLiteral("%1_%2.mp4").arg(baseName, m_resultId));

    setStage(Stage::Render, StudioData::StageStatus::Running, 80.0,
             QStringLiteral("正在下载成片"));
    QString downloadError;
    const bool downloaded = http->downloadToFile(
        QUrl(videoUrl), m_videoPath, &downloadError, 30 * 60 * 1000,
        [this](qint64 received, qint64 total) {
            if (total <= 0) {
                return;
            }
            const double ratio =
                qBound(0.0, double(received) / double(total), 1.0);
            setStage(Stage::Render, StudioData::StageStatus::Running,
                     80.0 + ratio * 10.0,
                     QStringLiteral("正在下载成片 %1%").arg(qRound(ratio * 100)));
        },
        [this] { return isCancelled(); });
    if (!downloaded) {
        if (error) {
            *error = QStringLiteral("下载成片失败：%1").arg(downloadError);
        }
        return false;
    }
    if (!FfmpegUtils::mediaDurationMs(m_videoPath, &m_outputDurationMs)
        || m_outputDurationMs <= 0) {
        m_outputDurationMs = m_audioDurationMs;
    }
    addLog(Stage::Render,
           QStringLiteral("成片已下载 · %1 · %2")
               .arg(DigitalData::formatElapsed(m_outputDurationMs),
                    formatFileSize(QFileInfo(m_videoPath).size())),
           StudioData::Tone::Ok);

    // 结果页首帧预览失败不影响成片，预览只是附加信息。
    const QString previewDir =
        QDir(m_request.cacheDir).filePath(QStringLiteral("previews"));
    if (QDir().mkpath(previewDir)) {
        const QString previewPath =
            QDir(previewDir).filePath(QStringLiteral("%1.jpg").arg(m_resultId));
        QString previewError;
        if (FfmpegUtils::extractThumbnail(m_videoPath, 1000, previewPath,
                                          &previewError)) {
            m_previewPath = previewPath;
        } else {
            addLog(Stage::Render,
                   QStringLiteral("成片首帧预览生成失败：%1").arg(previewError),
                   StudioData::Tone::Muted);
        }
    }
    setStage(Stage::Render, StudioData::StageStatus::Running, 92.0,
             QStringLiteral("成片已保存到本地"));
    return true;
}

bool PipelineService::downloadDraft(CapCutClient *capcut, QString *error)
{
    Q_UNUSED(error);
    if (m_request.draftRoot.trimmed().isEmpty()) {
        addLog(Stage::Render,
               QStringLiteral("未配置剪映草稿目录，草稿保留在云端"),
               StudioData::Tone::Muted, false);
        return true;
    }
    setStage(Stage::Render, StudioData::StageStatus::Running, 94.0,
             QStringLiteral("正在下载剪映草稿"));
    QString draftError;
    QString draftPath;
    const DigitalTemplate tmpl =
        DigitalData::getTemplate(m_request.project.templateId);
    QString title = titleForProject(m_request.project);
    if (title.isEmpty()) {
        title = tmpl.name;
    }
    if (capcut->downloadDraft(m_draftId,
                              QStringLiteral("%1_数字人口播").arg(title),
                              m_request.draftRoot, &draftPath, &draftError)) {
        m_draftPath = draftPath;
        addLog(Stage::Render, QStringLiteral("剪映草稿已写入本地草稿目录"),
               StudioData::Tone::Ok);
    } else {
        addLog(Stage::Render,
               QStringLiteral("剪映草稿下载失败，草稿保留在云端：%1")
                   .arg(draftError),
               StudioData::Tone::Muted);
    }
    return true;
}

DigitalResult PipelineService::buildResult() const
{
    const qint64 generatedAt =
        m_generatedAt > 0 ? m_generatedAt : QDateTime::currentMSecsSinceEpoch();
    DigitalProject project = m_request.project;
    DigitalResult result = DigitalData::makeResult(project, generatedAt);
    if (!m_resultId.isEmpty()) {
        result.id = m_resultId;
    }
    const DigitalVoice voice =
        DigitalData::getVoice(project.voiceId, project.clonedVoices);
    const DigitalTemplate tmpl =
        DigitalData::getTemplate(project.templateId);
    const qint64 durationMs =
        m_outputDurationMs > 0 ? m_outputDurationMs : m_audioDurationMs;
    result.durationLabel = DigitalData::formatElapsed(durationMs);
    result.fileSize = formatFileSize(QFileInfo(m_videoPath).size());
    result.avatarResolution =
        QStringLiteral("%1×%2").arg(m_canvasWidth).arg(m_canvasHeight);
    if (m_avatarDurationMs > 0) {
        result.avatarDuration =
            DigitalData::formatElapsed(m_avatarDurationMs);
    }
    result.subtitleCount = m_subtitleCount;
    result.mouthSync = QStringLiteral("已对齐");
    result.draftGenerated = !m_draftPath.isEmpty();
    result.filePath = m_videoPath;
    result.draftPath = m_draftPath;
    result.previewPath = m_previewPath;
    result.videoUrl = m_renderVideoUrl;
    result.bgmName = m_bgmName;
    result.voiceModel = ApiClient::ttsModelForVoice(voice);
    result.highlights = {
        {QStringLiteral("数字人形象"),
         QStringLiteral("%1 · 视频对口型").arg(project.avatar.name)},
        {QStringLiteral("配音音色"),
         QStringLiteral("%1 · %2%3")
             .arg(voice.name,
                  voice.cloned ? QStringLiteral("我的声音") : voice.label,
                  qFuzzyCompare(DigitalData::clampVoiceSpeed(
                                    project.voiceSpeed), 1.0)
                      ? QString()
                      : QStringLiteral(" · 语速 %1")
                            .arg(DigitalData::voiceSpeedLabel(
                                project.voiceSpeed)))},
        {QStringLiteral("包装模板"), tmpl.name},
        {QStringLiteral("口型同步"), QStringLiteral("已对齐")},
        {QStringLiteral("智能字幕"),
         QStringLiteral("%1 条 · 关键词高亮").arg(m_subtitleCount)},
        {QStringLiteral("BGM"),
         m_bgmName.isEmpty() ? QStringLiteral("未启用") : m_bgmName},
        {QStringLiteral("成片时长"), result.durationLabel},
        {QStringLiteral("输出文件"), result.fileSize},
    };
    return result;
}

} // namespace Digital
