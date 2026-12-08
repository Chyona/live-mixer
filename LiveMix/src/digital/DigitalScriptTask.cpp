// 数字人 AI 写稿任务实现。

#include "DigitalScriptTask.h"

#include "DigitalApiClient.h"
#include "../api/HttpClient.h"

namespace Digital {

ScriptTask::ScriptTask(const ScriptRequest &request, QObject *parent)
    : QObject(parent)
    , m_request(request)
{
}

void ScriptTask::run()
{
    HttpClient http;
    ApiClient client(&http);
    ScriptResult result;
    QString error;
    const bool ok = client.generateScript(
        m_request.baseUrl, m_request.apiKey, m_request.prompt,
        m_request.variant, &result, &error);
    emit finished(ok, result.script, result.title, result.description,
                  result.topics, error);
}

} // namespace Digital
