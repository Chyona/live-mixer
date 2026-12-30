// LiveMix 客户端 API 客户端集成测试（Qt Test）。
//
// 直接编译 clients/desktop/src 中的 HttpClient / AsrClient / LlmClient / OralAsrClient，
// 通过本地 mock-service-plane（MOCK_URL）验证真实请求、流式解析、重试与错误处理。
// 不会访问任何真实付费接口；MOCK_URL 未设置时网络用例自动跳过。

#include <QtTest>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTemporaryFile>

#include "api/AsrClient.h"
#include "api/HttpClient.h"
#include "api/LlmClient.h"
#include "data/ClipTypes.h"
#include "oral/OralAsrClient.h"
#include "oral/OralTypes.h"

namespace {

QString mockUrl()
{
    return qEnvironmentVariable("MOCK_URL").trimmed();
}

struct AdminResponse
{
    int status = 0;
    QByteArray body;
    QJsonObject json;
};

AdminResponse adminCall(const QString &method, const QString &path,
                        const QJsonObject &payload = QJsonObject())
{
    AdminResponse result;
    const QString base = mockUrl();
    if (base.isEmpty()) {
        return result;
    }

    QNetworkAccessManager manager;
    QNetworkRequest request(QUrl(base + path));
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/json"));
    QNetworkReply *reply = nullptr;
    if (method == QLatin1String("GET")) {
        reply = manager.get(request);
    } else if (method == QLatin1String("DELETE")) {
        reply = manager.sendCustomRequest(request, "DELETE");
    } else {
        const QByteArray body = payload.isEmpty()
            ? QByteArray("{}")
            : QJsonDocument(payload).toJson(QJsonDocument::Compact);
        reply = manager.post(request, body);
    }

    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    if (reply->isRunning()) {
        loop.exec();
    }
    result.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    result.body = reply->readAll();
    result.json = QJsonDocument::fromJson(result.body).object();
    reply->deleteLater();
    return result;
}

AsrUtterance makeSegment(const QString &text, qint64 startMs, qint64 endMs)
{
    AsrUtterance utterance;
    utterance.text = text;
    utterance.startMs = startMs;
    utterance.endMs = endMs;
    return utterance;
}

LlmSelectionRequest makeSelectionRequest(const QString &model = QString())
{
    LlmSelectionRequest request;
    request.baseUrl = mockUrl() + QStringLiteral("/v1");
    request.apiKey = QStringLiteral("test-key-not-billable");
    request.model = model;
    request.systemPrompt = QStringLiteral("你是直播切片选片助手，只输出 JSON。");
    request.segments = {
        makeSegment(QStringLiteral("第一句话。"), 0, 1000),
        makeSegment(QStringLiteral("第二句话。"), 1000, 2000),
        makeSegment(QStringLiteral("第三句话。"), 2000, 3000),
    };
    return request;
}

QVector<QJsonObject> chatCompletionRequests()
{
    QVector<QJsonObject> result;
    const AdminResponse response = adminCall(
        QStringLiteral("GET"), QStringLiteral("/__admin/requests"));
    for (const QJsonValue &value :
         response.json.value(QStringLiteral("requests")).toArray()) {
        const QJsonObject record = value.toObject();
        if (record.value(QStringLiteral("path")).toString()
            != QLatin1String("/v1/chat/completions")) {
            continue;
        }
        result.append(
            QJsonDocument::fromJson(
                record.value(QStringLiteral("body")).toString().toUtf8())
                .object());
    }
    return result;
}

} // namespace

class TestLiveMixApi : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();

    void httpClientModelsAndRetryAfterParsing();
    void httpClientHandlesInjectedServerError();
    void asrAsyncTranscribeSuccess();
    void asrAsyncSubmitFailureDoesNotPoll();
    void asrAsyncPollRetriesTransientFailure();
    void llmSelectProjectStreamingAndUsage();
    void llmSelectProjectRetriesTruncatedResponse();
    void llmSelectProjectRetriesTruncatedPartialJson();
    void llmSelectProjectTruncationExhaustedReportsClearError();
    void llmTranslateCaptions();
    void llmMalformedContentFailsGracefully();
    void oralAsrTranscribeSync();
    void oralAsrFallbackClassification();
};

void TestLiveMixApi::initTestCase()
{
    if (mockUrl().isEmpty()) {
        qWarning("MOCK_URL 未设置：需要本地 mock service plane 的用例将被跳过");
    }
}

void TestLiveMixApi::init()
{
    if (mockUrl().isEmpty()) {
        return;
    }
    const AdminResponse reset = adminCall(QStringLiteral("POST"),
                                          QStringLiteral("/__admin/reset"));
    QCOMPARE(reset.status, 200);
    const AdminResponse config = adminCall(
        QStringLiteral("POST"), QStringLiteral("/__admin/config"),
        QJsonObject{
            {QStringLiteral("asr_polls"), 0},
            {QStringLiteral("video_polls"), 0},
            {QStringLiteral("voice_polls"), 0},
            {QStringLiteral("llm_content"), QString()},
        });
    QCOMPARE(config.status, 200);
}

void TestLiveMixApi::httpClientModelsAndRetryAfterParsing()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }

    HttpClient http;
    const HttpResponse response = http.get(QUrl(mockUrl() + QStringLiteral("/v1/models")));
    QVERIFY2(response.networkOk, qPrintable(response.error));
    QVERIFY(response.isHttpOk());
    QCOMPARE(response.httpStatus, 200);
    QCOMPARE(response.json.value(QStringLiteral("object")).toString(),
             QStringLiteral("list"));
    QVERIFY(!response.json.value(QStringLiteral("data")).toArray().isEmpty());
    QVERIFY(!response.diagnostic().isEmpty());

    QVERIFY(HttpClient::parseJsonObject(QByteArray("{not-json")).isEmpty());
    QCOMPARE(HttpClient::parseJsonObject(QByteArray(R"({"ok":true})"))
                 .value(QStringLiteral("ok"))
                 .toBool(),
             true);

    HttpResponse headerOnly;
    headerOnly.headers.insert("retry-after", "2");
    QCOMPARE(headerOnly.retryAfterMs(), 2000);
    headerOnly.headers.insert("retry-after", "120");
    QCOMPARE(headerOnly.retryAfterMs(60000), 60000);
    headerOnly.headers.insert("retry-after", "not-a-number");
    QCOMPARE(headerOnly.retryAfterMs(), 0);

    // 连接被拒绝时返回可诊断的网络错误，而不是卡死或崩溃。
    const HttpResponse failed = http.get(QUrl(QStringLiteral("http://127.0.0.1:1/health")), 1000);
    QVERIFY(!failed.networkOk);
    QCOMPARE(failed.httpStatus, 0);
    QVERIFY(!failed.isHttpOk());
    QVERIFY(!failed.error.isEmpty());
}

void TestLiveMixApi::httpClientHandlesInjectedServerError()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }

    const AdminResponse fault = adminCall(
        QStringLiteral("POST"), QStringLiteral("/__admin/faults"),
        QJsonObject{
            {QStringLiteral("id"), QStringLiteral("models-503")},
            {QStringLiteral("method"), QStringLiteral("GET")},
            {QStringLiteral("path"), QStringLiteral("/v1/models")},
            {QStringLiteral("times"), 1},
            {QStringLiteral("action"), QStringLiteral("status")},
            {QStringLiteral("status"), 503},
            {QStringLiteral("headers"), QJsonObject{{QStringLiteral("Retry-After"), QStringLiteral("5")}}},
            {QStringLiteral("body"), QStringLiteral("{\"error\":{\"message\":\"temporarily unavailable\"}}")},
        });
    QCOMPARE(fault.status, 200);
    QVERIFY(fault.json.value(QStringLiteral("ok")).toBool());

    HttpClient http;
    const HttpResponse limited = http.get(QUrl(mockUrl() + QStringLiteral("/v1/models")));
    // Qt 会把 HTTP 503 归类为 reply error，因此 networkOk=false，但 HTTP 状态与
    // Retry-After 响应头仍必须完整保留，供上层按限流/过载退避。
    QVERIFY(!limited.networkOk);
    QCOMPARE(limited.httpStatus, 503);
    QVERIFY(!limited.isHttpOk());
    QCOMPARE(limited.retryAfterMs(), 5000);
    QVERIFY(httpErrorMessage(limited, QStringLiteral("服务暂时不可用"))
                .contains(QStringLiteral("服务暂时不可用")));

    // 一次性故障被消耗后，下一次请求恢复正常。
    const HttpResponse recovered = http.get(QUrl(mockUrl() + QStringLiteral("/v1/models")));
    QVERIFY(recovered.networkOk);
    QCOMPARE(recovered.httpStatus, 200);
}

void TestLiveMixApi::asrAsyncTranscribeSuccess()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }

    HttpClient http;
    AsrClient client(&http);
    AsrTranscript transcript;
    QString error;
    int httpStatus = 0;
    bool taskSubmitted = false;
    bool taskTerminalFailure = false;
    const bool ok = client.transcribeAsync(
        QStringLiteral("http://127.0.0.1/mock/audio.mp3"),
        mockUrl() + QStringLiteral("/v1"),
        QStringLiteral("test-key-not-billable"),
        &transcript, &error, &httpStatus, nullptr, {}, &taskSubmitted,
        &taskTerminalFailure);
    QVERIFY2(ok, qPrintable(error));
    QVERIFY(taskSubmitted);
    QVERIFY(!taskTerminalFailure);
    QCOMPARE(httpStatus, 200);
    QVERIFY(!transcript.isEmpty());
    QVERIFY(!transcript.utterances.isEmpty());
    QVERIFY(transcript.durationMs() > 0);
    QVERIFY(!transcript.utterances.first().words.isEmpty());
}

void TestLiveMixApi::asrAsyncSubmitFailureDoesNotPoll()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }

    const AdminResponse fault = adminCall(
        QStringLiteral("POST"), QStringLiteral("/__admin/faults"),
        QJsonObject{
            {QStringLiteral("id"), QStringLiteral("asr-submit-401")},
            {QStringLiteral("method"), QStringLiteral("POST")},
            {QStringLiteral("path"), QStringLiteral("/v1/audio/transcriptions/tasks")},
            {QStringLiteral("times"), 1},
            {QStringLiteral("action"), QStringLiteral("status")},
            {QStringLiteral("status"), 401},
            {QStringLiteral("body"), QStringLiteral("{\"error\":{\"message\":\"invalid api key\"}}")},
        });
    QCOMPARE(fault.status, 200);

    HttpClient http;
    AsrClient client(&http);
    AsrTranscript transcript;
    QString error;
    int httpStatus = 0;
    bool taskSubmitted = true;
    bool taskTerminalFailure = false;
    QElapsedTimer timer;
    timer.start();
    const bool ok = client.transcribeAsync(
        QStringLiteral("http://127.0.0.1/mock/audio.mp3"),
        mockUrl() + QStringLiteral("/v1"),
        QStringLiteral("test-key-not-billable"),
        &transcript, &error, &httpStatus, nullptr, {}, &taskSubmitted,
        &taskTerminalFailure);
    QVERIFY(!ok);
    QVERIFY(!taskSubmitted);
    QVERIFY(!taskTerminalFailure);
    QCOMPARE(httpStatus, 401);
    QVERIFY(error.contains(QStringLiteral("invalid api key")));
    // 提交阶段失败应立即返回，不能进入 3 秒轮询等待。
    QVERIFY2(timer.elapsed() < 2500, qPrintable(QString::number(timer.elapsed())));
}

void TestLiveMixApi::asrAsyncPollRetriesTransientFailure()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }

    // 第一次查询返回 500 + Retry-After: 1，第二次查询必须成功拿到结果。
    const AdminResponse fault = adminCall(
        QStringLiteral("POST"), QStringLiteral("/__admin/faults"),
        QJsonObject{
            {QStringLiteral("id"), QStringLiteral("asr-poll-500")},
            {QStringLiteral("method"), QStringLiteral("GET")},
            {QStringLiteral("path"), QStringLiteral("/v1/audio/transcriptions/tasks/*")},
            {QStringLiteral("times"), 1},
            {QStringLiteral("action"), QStringLiteral("status")},
            {QStringLiteral("status"), 500},
            {QStringLiteral("headers"), QJsonObject{{QStringLiteral("Retry-After"), QStringLiteral("1")}}},
            {QStringLiteral("body"), QStringLiteral("{\"error\":{\"message\":\"temporary\"}}")},
        });
    QCOMPARE(fault.status, 200);

    HttpClient http;
    AsrClient client(&http);
    AsrTranscript transcript;
    QString error;
    bool taskSubmitted = false;
    bool taskTerminalFailure = false;
    const bool ok = client.transcribeAsync(
        QStringLiteral("http://127.0.0.1/mock/audio.mp3"),
        mockUrl() + QStringLiteral("/v1"),
        QStringLiteral("test-key-not-billable"),
        &transcript, &error, nullptr, nullptr, {}, &taskSubmitted,
        &taskTerminalFailure);
    QVERIFY2(ok, qPrintable(error));
    QVERIFY(taskSubmitted);
    QVERIFY(!transcript.isEmpty());
}

void TestLiveMixApi::llmSelectProjectStreamingAndUsage()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }

    HttpClient http;
    LlmClient llm(&http);
    LlmSelectionRequest request;
    request.baseUrl = mockUrl() + QStringLiteral("/v1");
    request.apiKey = QStringLiteral("test-key-not-billable");
    request.systemPrompt = QStringLiteral("你是直播切片选片助手，只输出 JSON。");
    request.segments = {
        makeSegment(QStringLiteral("第一句话。"), 0, 1000),
        makeSegment(QStringLiteral("第二句话。"), 1000, 2000),
        makeSegment(QStringLiteral("第三句话。"), 2000, 3000),
    };

    LlmSelectionResult result;
    QString error;
    QStringList thoughts;
    QStringList statuses;
    const bool ok = llm.selectProject(
        request, &result, &error,
        [&](const QString &thought) { thoughts.append(thought); },
        [&](const QString &status) { statuses.append(status); });
    QVERIFY2(ok, qPrintable(error));
    QCOMPARE(result.indices, QVector<int>({0, 1}));
    QCOMPARE(result.title, QStringLiteral("Mock 切片标题"));
    QVERIFY(!result.description.isEmpty());
    QVERIFY(!result.topics.isEmpty());
    QCOMPARE(result.promptTokens, 16);
    QVERIFY(result.completionTokens > 0);
    QVERIFY(result.totalTokens > result.promptTokens);
    QVERIFY(!statuses.isEmpty());
    QVERIFY(statuses.join(QLatin1Char(' ')).contains(QStringLiteral("选片")));

    // 默认不传 max_tokens，把输出上限交给模型/网关。
    const QVector<QJsonObject> requests = chatCompletionRequests();
    QCOMPARE(requests.size(), 1);
    QVERIFY(!requests.first().contains(QStringLiteral("max_tokens")));
}

void TestLiveMixApi::llmSelectProjectRetriesTruncatedResponse()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }

    HttpClient http;
    LlmClient llm(&http);
    LlmSelectionRequest request =
        makeSelectionRequest(QStringLiteral("mock-reasoning-empty"));
    LlmSelectionResult result;
    QString error;
    QStringList statuses;
    const bool ok = llm.selectProject(
        request, &result, &error,
        [](const QString &) {},
        [&](const QString &status) { statuses.append(status); });
    QVERIFY2(ok, qPrintable(error));
    QCOMPARE(result.indices, QVector<int>({0, 1}));
    QVERIFY(statuses.join(QLatin1Char(' ')).contains(
        QStringLiteral("扩大输出上限")));

    const QVector<QJsonObject> requests = chatCompletionRequests();
    QCOMPARE(requests.size(), 2);
    QVERIFY(!requests.at(0).contains(QStringLiteral("max_tokens")));
    QCOMPARE(requests.at(1).value(QStringLiteral("max_tokens")).toInt(), 16000);
}

void TestLiveMixApi::llmSelectProjectRetriesTruncatedPartialJson()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }

    HttpClient http;
    LlmClient llm(&http);
    LlmSelectionRequest request =
        makeSelectionRequest(QStringLiteral("mock-reasoning-partial"));
    LlmSelectionResult result;
    QString error;
    const bool ok = llm.selectProject(request, &result, &error);
    QVERIFY2(ok, qPrintable(error));
    QCOMPARE(result.indices, QVector<int>({0, 1}));

    const QVector<QJsonObject> requests = chatCompletionRequests();
    QCOMPARE(requests.size(), 2);
    QVERIFY(!requests.at(0).contains(QStringLiteral("max_tokens")));
    QCOMPARE(requests.at(1).value(QStringLiteral("max_tokens")).toInt(), 16000);
}

void TestLiveMixApi::llmSelectProjectTruncationExhaustedReportsClearError()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }

    HttpClient http;
    LlmClient llm(&http);
    LlmSelectionRequest request =
        makeSelectionRequest(QStringLiteral("mock-reasoning-always"));
    LlmSelectionResult result;
    QString error;
    const bool ok = llm.selectProject(request, &result, &error);
    QVERIFY(!ok);
    QVERIFY(error.contains(QStringLiteral("长度上限")));
    QVERIFY(error.contains(QStringLiteral("finishReason=length")));
    // 兜底只重试一次，且不把截断错误误判成可走 strictJson 的解析失败。
    QVERIFY(!error.contains(QStringLiteral("无法解析")));
    QVERIFY(!error.contains(QStringLiteral("未返回最终选片结果")));

    const QVector<QJsonObject> requests = chatCompletionRequests();
    QCOMPARE(requests.size(), 2);
    QVERIFY(!requests.at(0).contains(QStringLiteral("max_tokens")));
    QCOMPARE(requests.at(1).value(QStringLiteral("max_tokens")).toInt(), 16000);
}

void TestLiveMixApi::llmTranslateCaptions()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }

    HttpClient http;
    LlmClient llm(&http);
    LlmTranslationRequest request;
    request.baseUrl = mockUrl() + QStringLiteral("/v1");
    request.apiKey = QStringLiteral("test-key-not-billable");
    request.texts = {QStringLiteral("你好"), QStringLiteral("世界")};

    QStringList translations;
    QString error;
    const bool ok = llm.translateCaptions(request, &translations, &error);
    QVERIFY2(ok, qPrintable(error));
    QCOMPARE(translations.size(), 2);
    QVERIFY(!translations.at(0).isEmpty());
    QVERIFY(!translations.at(1).isEmpty());
    QVERIFY(translations.at(0) != request.texts.at(0));
    QVERIFY(translations.at(1) != request.texts.at(1));
}

void TestLiveMixApi::llmMalformedContentFailsGracefully()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }

    const AdminResponse overrideConfig = adminCall(
        QStringLiteral("POST"), QStringLiteral("/__admin/config"),
        QJsonObject{{QStringLiteral("llm_content"), QStringLiteral("not-valid-json")}});
    QCOMPARE(overrideConfig.status, 200);

    HttpClient http;
    LlmClient llm(&http);
    LlmSelectionRequest request;
    request.baseUrl = mockUrl() + QStringLiteral("/v1");
    request.apiKey = QStringLiteral("test-key-not-billable");
    request.systemPrompt = QStringLiteral("只输出 JSON");
    request.segments = {makeSegment(QStringLiteral("第一句话。"), 0, 1000)};

    LlmSelectionResult result;
    QString error;
    const bool ok = llm.selectProject(request, &result, &error);
    QVERIFY(!ok);
    QVERIFY(!error.isEmpty());
    QVERIFY(error.contains(QStringLiteral("JSON")));
}

void TestLiveMixApi::oralAsrTranscribeSync()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }

    QTemporaryFile audio(QDir::tempPath() + QStringLiteral("/livemix-test-audio-XXXXXX.mp3"));
    QVERIFY(audio.open());
    audio.write(QByteArray(2048, 'a'));
    audio.flush();

    HttpClient http;
    Oral::AsrClient client(&http);
    Oral::SpeechAnalysis analysis;
    QString error;
    const bool ok = client.transcribe(
        audio.fileName(), mockUrl() + QStringLiteral("/v1"),
        QStringLiteral("test-key-not-billable"), &analysis, &error);
    QVERIFY2(ok, qPrintable(error));
    QVERIFY(!analysis.utterances.isEmpty());
    QVERIFY(analysis.durationMs > 0);
    QVERIFY(analysis.charCount > 0);
    QCOMPARE(analysis.language, QStringLiteral("zh"));
    QVERIFY(!analysis.utterances.first().words.isEmpty());
    QVERIFY(analysis.utterances.first().words.first().endMs
            > analysis.utterances.first().words.first().startMs);
    QVERIFY(!analysis.speakers.isEmpty());
}

void TestLiveMixApi::oralAsrFallbackClassification()
{
    QVERIFY(Oral::asrErrorNeedsFallback(QStringLiteral("model not granted")));
    QVERIFY(Oral::asrErrorNeedsFallback(QStringLiteral("permission denied")));
    QVERIFY(Oral::asrErrorNeedsFallback(QStringLiteral("resource not_supported")));
    QVERIFY(!Oral::asrErrorNeedsFallback(QStringLiteral("request timeout")));
    QVERIFY(!Oral::asrErrorNeedsFallback(QStringLiteral("audio decode failed")));
    QVERIFY(!Oral::asrErrorNeedsFallback(QString()));
}

QTEST_GUILESS_MAIN(TestLiveMixApi)
#include "tst_livemix_api.moc"
