#pragma once

// 文件作用：网关（api.jcaigc.cn）下的豆包 ASR 客户端。
// 直播一键成片使用异步识别接口：先 POST /v1/audio/transcriptions/tasks 提交
// 任务拿到 task_id，再 GET /v1/audio/transcriptions/tasks/{task_id} 轮询结果；
// 模型 volc.seedasr.auc（豆包标准版），音频以公网 URL（file_url）提交。
// 拆成短请求后，客户端与网关之间不再挂一条十几分钟无数据的同步长连接。

#include "../data/ClipTypes.h"

#include <QString>

#include <functional>

class HttpClient;

class AsrClient
{
public:
    explicit AsrClient(HttpClient *http);

    // gatewayBaseUrl 来自设置页的 API 地址（默认 https://api.jcaigc.cn/v1）。
    // 标准版只接受公网音频地址，调用前需要先把 MP3 上传成 URL。
    // 提交阶段失败时 httpStatus / retryAfterMs 供上层做限流退避；
    // 提交成功后查询阶段会在内部按间隔重试瞬时网络错误，直到拿到结果或超时。
    // 提交成功后不应重发同一分片（网关任务可能仍在执行并计费），
    // 因此通过 taskSubmitted / taskTerminalFailure 告知上层是否允许重试/二分。
    bool transcribeAsync(const QString &audioUrl, const QString &gatewayBaseUrl,
                         const QString &apiKey, AsrTranscript *transcript,
                         QString *error, int *httpStatus = nullptr,
                         int *retryAfterMs = nullptr,
                         const std::function<bool()> &shouldAbort = {},
                         bool *taskSubmitted = nullptr,
                         bool *taskTerminalFailure = nullptr);

    // 当前使用的 ASR 模型名（同时参与分片缓存键，避免模型切换后误用旧结果）。
    static QString modelName();

private:
    HttpClient *m_http = nullptr;
};
