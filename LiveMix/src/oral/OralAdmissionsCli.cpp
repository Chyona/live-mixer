// 文件作用：升学规划模板的命令行成片入口（开发/验收测试用）。
// 复用 GUI 完全相同的 PipelineService 与 capcut-mate 落轨逻辑。

#include "OralAdmissionsCli.h"

#include "../api/HttpClient.h"
#include "../core/AppConfig.h"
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

    if (!QFileInfo::exists(videoPath)) {
        err << "口播视频不存在：" << videoPath << "\n";
        return 1;
    }
    ConfigStore store;
    QString loadError;
    if (!store.load(&loadError)) {
        err << "读取配置失败：" << loadError << "\n";
    }
    const AppConfig config = store.config();
    if (config.service.apiKey.trimmed().isEmpty()) {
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
    request.project.source.sample = false;
    request.project.ratio = QStringLiteral("9:16");
    request.project.outputBoth = true;
    request.project.breathCut = false;
    request.project.denoise = false;

    bool success = false;
    QString message;
    StudioData::OralResult result;
    PipelineService service(request);
    QObject::connect(&service, &PipelineService::finished,
                     [&success, &message, &result](bool ok, const QString &text,
                                                   const StudioData::OralResult &r) {
                         success = ok;
                         message = text;
                         result = r;
                     });
    QObject::connect(&service, &PipelineService::runUpdated,
                     [&err](const StudioData::OralRun &run) {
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
