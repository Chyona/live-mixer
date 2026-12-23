// 文件作用：升学规划模板的命令行成片入口（开发/验收测试用）。
// 复用 GUI 完全相同的 PipelineService 与 capcut-mate 落轨逻辑。

#include "OralAdmissionsCli.h"

#include "../api/HttpClient.h"
#include "../core/AppConfig.h"
#include "../services/TelemetryService.h"
#include "OralPipelineService.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>

#include <cstdio>

namespace Oral {

int runAdmissionsCli(const QString &videoPath, const QString &outputDir,
                     const QString &draftRoot, const QString &templateId,
                     bool draftOnly)
{
    QTextStream out(stdout);
    QTextStream err(stderr);

    ConfigStore store;
    QString loadError;
    const bool configLoaded = store.load(&loadError);
    const AppConfig config = store.config();
    Telemetry::updateConfig(config);
    if (!configLoaded) {
        Telemetry::reportRuntimeError(
            QStringLiteral("startup"), QStringLiteral("CLI 配置读取失败"),
            QStringLiteral("error=%1; path=%2").arg(loadError, store.filePath()),
            QString(), QStringLiteral("config_load"));
    }
    if (!QFileInfo::exists(videoPath)) {
        Telemetry::reportRuntimeError(
            QStringLiteral("import"), QStringLiteral("口播视频不存在"),
            QStringLiteral("path=%1").arg(videoPath), QString(),
            QStringLiteral("cli_preflight"));
        err << "口播视频不存在：" << videoPath << "\n";
        return 1;
    }
    if (!configLoaded) {
        err << "读取配置失败：" << loadError << "\n";
    }
    if (config.service.apiKey.trimmed().isEmpty()) {
        Telemetry::reportRuntimeError(
            QStringLiteral("settings"), QStringLiteral("未配置 API 密钥，无法开始 CLI 成片"),
            QStringLiteral("templateId=%1").arg(templateId), QString(),
            QStringLiteral("cli_preflight"));
        err << "未配置 API 密钥，请先在 LiveMix 设置中填写。\n";
        return 1;
    }

    PipelineRequest request;
    request.runId = 1;
    request.apiKey = config.service.apiKey;
    request.gatewayBaseUrl = config.service.apiUrl;
    request.cacheDir = config.storage.cacheDir;
    QString destination = outputDir.trimmed();
    if (destination.isEmpty()) {
        destination = QDir(config.storage.exportDir).filePath(
            QStringLiteral("口播成片"));
    }
    QString drafts = draftRoot.trimmed();
    if (drafts.isEmpty()) {
        drafts = config.storage.draftDir;
        if (drafts.trimmed().isEmpty()) {
            drafts = store.ensureDraftDirectory();
        }
    }
    request.outputDir = destination;
    request.draftRoot = drafts;
    request.draftOnly = draftOnly;

    request.project.templateId = templateId.trimmed().isEmpty()
                                     ? QStringLiteral("admissions")
                                     : templateId.trimmed();
    request.project.hasSource = true;
    request.project.source.filePath = videoPath;
    request.project.source.name = QFileInfo(videoPath).fileName();
    request.project.ratio = QStringLiteral("9:16");
    request.project.outputBoth = true;
    request.project.breathCut = false;
    request.project.denoise = false;

    bool success = false;
    QString message;
    StudioData::OralResult result;
    StudioData::OralRun lastRun;
    PipelineService service(request);
    QObject::connect(&service, &PipelineService::finished,
                     [&success, &message, &result](bool ok, const QString &text,
                                                   const StudioData::OralResult &r) {
                         success = ok;
                         message = text;
                         result = r;
                     });
    QObject::connect(&service, &PipelineService::runUpdated,
                     [&err, &lastRun](const StudioData::OralRun &run) {
                         lastRun = run;
                         const QString detail = run.stages.isEmpty()
                                                    ? QString()
                                                    : run.stages.last().detail;
                         if (!detail.isEmpty()) {
                             err << "[" << int(run.progress) << "%] " << detail
                                 << "\n";
                             err.flush();
                         }
                     });
    service.run();
    if (!success) {
        QString stageKey = QStringLiteral("Unknown");
        switch (lastRun.stage) {
        case StudioData::OralStage::Analyze:
            stageKey = QStringLiteral("Analyze");
            break;
        case StudioData::OralStage::Match:
            stageKey = QStringLiteral("Match");
            break;
        case StudioData::OralStage::Compose:
            stageKey = QStringLiteral("Compose");
            break;
        case StudioData::OralStage::Render:
            stageKey = QStringLiteral("Render");
            break;
        }
        const QString detail = QStringLiteral(
            "runId=%1; stage=%2; progress=%3; elapsedMs=%4; templateId=%5; "
            "source=%6; draftOnly=%7; cli=true")
            .arg(request.runId)
            .arg(stageKey)
            .arg(lastRun.progress, 0, 'f', 1)
            .arg(lastRun.elapsedMs)
            .arg(request.project.templateId)
            .arg(QFileInfo(videoPath).fileName())
            .arg(draftOnly ? QStringLiteral("true") : QStringLiteral("false"));
        Telemetry::reportTaskFailure(
            QStringLiteral("oral"), message, QString::number(request.runId), stageKey,
            detail, message.contains(QStringLiteral("已取消")));
    }

    QJsonObject summary;
    summary.insert(QStringLiteral("ok"), success);
    summary.insert(QStringLiteral("message"), message);
    summary.insert(QStringLiteral("draftId"), result.draftId);
    summary.insert(QStringLiteral("draftPath"), result.draftPath);
    summary.insert(QStringLiteral("videoPath"), result.filePath);
    summary.insert(QStringLiteral("templateId"), result.templateId);
    QTextStream(stdout) << QString::fromUtf8(
                               QJsonDocument(summary).toJson(QJsonDocument::Indented))
                        << "\n";
    return success ? 0 : 1;
}

} // namespace Oral
