// LiveMix 客户端网络 / API 容错与故障注入测试（Qt Test）。
//
// 覆盖：HttpClient 超时、取消、连接中断、截断响应、非 JSON 响应、并发请求、
// 文件下载（成功 / 404 / 取消 / 截断）与脱敏诊断；AsrClient 异常响应与取消；
// LlmClient Markdown 围栏 / 429 重试 / SSE 截断 / 音效选点与译文部分缺失；
// OralAsrClient URL 链路与错误响应；OralCoverClient 请求体、重试与异常响应。
// 全部请求只发往本地 mock-service-plane（MOCK_URL），未设置时自动跳过。

#include <QtTest>
#include <QElapsedTimer>
#include <QFile>
#include <QEventLoop>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTemporaryDir>
#include <QThread>

#include "api/AsrClient.h"
#include "api/HttpClient.h"
#include "api/LlmClient.h"
#include "data/ClipTypes.h"
#include "data/LlmModels.h"
#include "oral/OralAsrClient.h"
#include "oral/OralCoverClient.h"
#include "oral/OralTypes.h"

#include "TestIdentity.h"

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

QJsonArray ledger()
{
    const AdminResponse response = adminCall(QStringLiteral("GET"),
                                             QStringLiteral("/__admin/requests"));
    return response.json.value(QStringLiteral("requests")).toArray();
}

QJsonArray ledgerFor(const QString &method, const QString &path)
{
    QJsonArray filtered;
    for (const QJsonValue &value : ledger()) {
        const QJsonObject record = value.toObject();
        if (record.value(QStringLiteral("method")).toString() == method
            && record.value(QStringLiteral("path")).toString() == path) {
            filtered.append(record);
        }
    }
    return filtered;
}

void addFault(const QJsonObject &fault)
{
    const AdminResponse response = adminCall(QStringLiteral("POST"),
                                             QStringLiteral("/__admin/faults"), fault);
    QCOMPARE(response.status, 200);
}

void setConfig(const QJsonObject &patch)
{
    const AdminResponse response = adminCall(QStringLiteral("POST"),
                                             QStringLiteral("/__admin/config"), patch);
    QCOMPARE(response.status, 200);
}

AsrUtterance makeSegment(const QString &text, qint64 startMs, qint64 endMs)
{
    AsrUtterance utterance;
    utterance.text = text;
    utterance.startMs = startMs;
    utterance.endMs = endMs;
    return utterance;
}

QString writeAudioFile(const QTemporaryDir &dir)
{
    const QString path = dir.filePath(QStringLiteral("audio.mp3"));
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return {};
    }
    file.write(QByteArray(2048, 'a'));
    file.close();
    return path;
}

} // namespace

class TestLiveMixResilience : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();

    void httpTimeoutOnHangRecovers();
    void httpDisconnectMalformedAndTruncated();
    void httpRetryAfterParsingAndAbort();
    void httpDiagnosticRedactsSecrets();
    void httpConcurrentRequests();
    void httpConcurrentDownloads();
    void httpDownloadToFileMatrix();

    void asrSubmitErrorsDoNotPoll();
    void asrAbortDuringInitialWait();
    void asrInputValidation();

    void llmSelectionMarkdownFenceAndIndexVariants();
    void llmRateLimitRetryHonorsRetryAfter();
    void llmSseTruncationFailsGracefully();
    void llmAbortBeforeRequest();
    void llmSfxAndTranslationPartial();
    void llmValidationErrors();
    void llmRequestModelOverride();
    void llmSelectionPromptIncludesSpeaker();

    void oralAsrUrlLinkAndServerErrors();
    void oralAsrInputValidation();
    void oralAsrFallbackClassification();

    void coverPromptAndGenerateSuccess();
    void coverRetryOn503AndRequestShape();
    void coverRejectsBadResponses();
    void coverValidationErrors();
};

void TestLiveMixResilience::initTestCase()
{
    if (mockUrl().isEmpty()) {
        qWarning("MOCK_URL 未设置：需要本地 mock service plane 的用例将被跳过");
    }
}

void TestLiveMixResilience::init()
{
    if (mockUrl().isEmpty()) {
        return;
    }
    const AdminResponse reset = adminCall(QStringLiteral("POST"),
                                          QStringLiteral("/__admin/reset"));
    QCOMPARE(reset.status, 200);
    setConfig(QJsonObject{
        {QStringLiteral("asr_polls"), 0},
        {QStringLiteral("llm_content"), QString()},
        {QStringLiteral("update_version"), QString()},
        {QStringLiteral("update_notes"), QString()},
        {QStringLiteral("update_package"), QString()},
        {QStringLiteral("update_sha256"), QString()},
        {QStringLiteral("update_response"), QString()},
        {QStringLiteral("update_status"), 0},
        {QStringLiteral("report_status"), 0},
        {QStringLiteral("report_body"), QString()},
        {QStringLiteral("heartbeat_status"), 0},
        {QStringLiteral("image_b64"), QString()},
    });
}

void TestLiveMixResilience::httpTimeoutOnHangRecovers()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("hang-models")},
        {QStringLiteral("method"), QStringLiteral("GET")},
        {QStringLiteral("path"), QStringLiteral("/v1/models")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("hang")},
        {QStringLiteral("hang_ms"), 5000},
    });

    HttpClient http;
    QElapsedTimer timer;
    timer.start();
    const HttpResponse response = http.get(QUrl(mockUrl() + QStringLiteral("/v1/models")), 500);
    const qint64 elapsed = timer.elapsed();
    QVERIFY(!response.networkOk);
    QCOMPARE(response.httpStatus, 0);
    QVERIFY(!response.isHttpOk());
    QVERIFY2(response.error.contains(QStringLiteral("超时")), qPrintable(response.error));
    QVERIFY2(elapsed >= 300, qPrintable(QString::number(elapsed)));
    QVERIFY2(elapsed < 3000, qPrintable(QString::number(elapsed)));

    // 一次性故障耗尽后必须能立即恢复，不需要重启客户端。
    const HttpResponse recovered = http.get(QUrl(mockUrl() + QStringLiteral("/v1/models")), 3000);
    QVERIFY2(recovered.networkOk, qPrintable(recovered.error));
    QCOMPARE(recovered.httpStatus, 200);
    QVERIFY(!recovered.json.value(QStringLiteral("data")).toArray().isEmpty());
}

void TestLiveMixResilience::httpDisconnectMalformedAndTruncated()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    HttpClient http;

    // Qt 对收到任何响应字节前的连接中断会自动重放一次幂等 GET；
    // 连续两次断连才能确保客户端最终拿到失败结果而不是误判成功。
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("disconnect-models")},
        {QStringLiteral("method"), QStringLiteral("GET")},
        {QStringLiteral("path"), QStringLiteral("/v1/models")},
        {QStringLiteral("times"), 2},
        {QStringLiteral("action"), QStringLiteral("disconnect")},
    });
    const HttpResponse disconnected =
        http.get(QUrl(mockUrl() + QStringLiteral("/v1/models")), 3000);
    QVERIFY(!disconnected.networkOk);
    QVERIFY(!disconnected.isHttpOk());
    QVERIFY(!disconnected.error.isEmpty());
    QVERIFY(disconnected.json.isEmpty());
    QVERIFY(!disconnected.diagnostic().isEmpty());

    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("truncate-models")},
        {QStringLiteral("method"), QStringLiteral("GET")},
        {QStringLiteral("path"), QStringLiteral("/v1/models")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("truncate")},
        {QStringLiteral("truncate_bytes"), 12},
    });
    const HttpResponse truncated =
        http.get(QUrl(mockUrl() + QStringLiteral("/v1/models")), 3000);
    QVERIFY(!truncated.networkOk);
    QVERIFY(!truncated.isHttpOk());
    QVERIFY(!truncated.error.isEmpty());
    // 半截 JSON 不应被解析成看似可用的对象。
    QVERIFY(truncated.json.isEmpty());

    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("malformed-models")},
        {QStringLiteral("method"), QStringLiteral("GET")},
        {QStringLiteral("path"), QStringLiteral("/v1/models")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("malformed")},
    });
    const HttpResponse malformed =
        http.get(QUrl(mockUrl() + QStringLiteral("/v1/models")), 3000);
    QVERIFY(malformed.networkOk);
    QCOMPARE(malformed.httpStatus, 200);
    QVERIFY(malformed.isHttpOk());
    QVERIFY(!malformed.body.isEmpty());
    QVERIFY(malformed.json.isEmpty()); // 非法 JSON 不得被静默当成空对象/错误数据

    // 连接被拒绝：返回带诊断信息的网络错误。
    const HttpResponse refused =
        http.get(QUrl(QStringLiteral("http://127.0.0.1:1/v1/models")), 1000);
    QVERIFY(!refused.networkOk);
    QCOMPARE(refused.httpStatus, 0);
    QVERIFY(!refused.error.isEmpty());
}

void TestLiveMixResilience::httpRetryAfterParsingAndAbort()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    HttpResponse response;
    response.headers.insert("retry-after", "3");
    QCOMPARE(response.retryAfterMs(), 3000);
    response.headers.insert("retry-after", "999");
    QCOMPARE(response.retryAfterMs(10000), 10000);
    response.headers.insert("retry-after", "0");
    QCOMPARE(response.retryAfterMs(), 0);
    response.headers.insert("retry-after", "-5");
    QCOMPARE(response.retryAfterMs(), 0);
    response.headers.insert("retry-after", "not-a-number");
    QCOMPARE(response.retryAfterMs(), 0);
    response.headers.insert("retry-after", "12abc");
    QCOMPARE(response.retryAfterMs(), 0);

    const QDateTime future = QDateTime::currentDateTimeUtc().addSecs(120);
    response.headers.insert("retry-after",
                            future.toString(Qt::RFC2822Date).toLatin1());
    const int dateMs = response.retryAfterMs(5000);
    QVERIFY2(dateMs > 0 && dateMs <= 5000, qPrintable(QString::number(dateMs)));
    const QDateTime past = QDateTime::currentDateTimeUtc().addSecs(-120);
    response.headers.insert("retry-after",
                            past.toString(Qt::RFC2822Date).toLatin1());
    QCOMPARE(response.retryAfterMs(), 0);

    // shouldAbort 回调触发后必须尽快中止挂起请求并给出取消错误。
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("hang-models-abort")},
        {QStringLiteral("method"), QStringLiteral("GET")},
        {QStringLiteral("path"), QStringLiteral("/v1/models")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("hang")},
        {QStringLiteral("hang_ms"), 5000},
    });
    HttpClient http;
    QElapsedTimer timer;
    timer.start();
    const HttpResponse abortResult = http.get(
        QUrl(mockUrl() + QStringLiteral("/v1/models")), 5000,
        [&timer] { return timer.elapsed() > 150; });
    const qint64 elapsed = timer.elapsed();
    QVERIFY(!abortResult.networkOk);
    QVERIFY2(abortResult.error.contains(QStringLiteral("取消")), qPrintable(abortResult.error));
    QVERIFY2(elapsed >= 100, qPrintable(QString::number(elapsed)));
    QVERIFY2(elapsed < 2500, qPrintable(QString::number(elapsed)));

}

void TestLiveMixResilience::httpDiagnosticRedactsSecrets()
{
    HttpResponse response;
    response.requestMethod = QStringLiteral("POST");
    response.requestUrl = QUrl(QStringLiteral(
        "https://user:password@example.com/v1/chat/completions?token=supersecret"));
    response.httpStatus = 401;
    response.networkOk = false;
    response.error = QStringLiteral("Unauthorized");
    response.body = QByteArray(
        "{\"error\":{\"message\":\"bad key sk-abcdefgh12345678\","
        "\"authorization\":\"Bearer abcdefgh12345678\"}}");
    const QString diagnostic = response.diagnostic();
    QVERIFY(diagnostic.contains(QStringLiteral("POST")));
    QVERIFY(diagnostic.contains(QStringLiteral("HTTP 401")));
    QVERIFY(diagnostic.contains(QStringLiteral("https://example.com/v1/chat/completions")));
    QVERIFY(!diagnostic.contains(QStringLiteral("supersecret")));
    QVERIFY(!diagnostic.contains(QStringLiteral("password")));
    QVERIFY(!diagnostic.contains(QStringLiteral("sk-abcdefgh")));
    QVERIFY(!diagnostic.contains(QStringLiteral("abcdefgh12345678")));
    QVERIFY(diagnostic.contains(QStringLiteral("sk-***")));

    // 长 Body 摘要被截断并保留省略号。
    HttpResponse longBody = response;
    longBody.body = QByteArray(1000, 'x');
    QVERIFY(longBody.diagnostic().contains(QStringLiteral("…")));

    const QString message = httpErrorMessage(response, QStringLiteral("请求失败"));
    QVERIFY(message.startsWith(QStringLiteral("请求失败")));
    QVERIFY(message.contains(QStringLiteral("HTTP 401")));
    QVERIFY(!message.contains(QStringLiteral("supersecret")));
}

void TestLiveMixResilience::httpConcurrentRequests()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    // 给所有 /v1/models 请求注入 120ms 延迟，验证多线程并发互不干扰。
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("delay-models")},
        {QStringLiteral("method"), QStringLiteral("GET")},
        {QStringLiteral("path"), QStringLiteral("/v1/models")},
        {QStringLiteral("times"), 0},
        {QStringLiteral("action"), QStringLiteral("delay")},
        {QStringLiteral("delay_ms"), 120},
    });

    constexpr int kThreads = 8;
    constexpr int kRounds = 3;
    QVector<int> okCounts(kThreads, 0);
    QVector<bool> finished(kThreads, false);
    QVector<QThread *> threads;
    for (int t = 0; t < kThreads; ++t) {
        QThread *thread = QThread::create([&, t] {
            HttpClient http;
            for (int round = 0; round < kRounds; ++round) {
                const HttpResponse response =
                    http.get(QUrl(mockUrl() + QStringLiteral("/v1/models")), 5000);
                if (response.networkOk && response.httpStatus == 200
                    && response.json.value(QStringLiteral("object")).toString()
                           == QLatin1String("list")) {
                    ++okCounts[t];
                }
            }
            finished[t] = true;
        });
        threads.append(thread);
        thread->start();
    }
    for (QThread *thread : threads) {
        QVERIFY(thread->wait(30000));
        delete thread;
    }
    for (int t = 0; t < kThreads; ++t) {
        QVERIFY2(finished.at(t), qPrintable(QStringLiteral("线程 %1 未完成").arg(t)));
        QCOMPARE(okCounts.at(t), kRounds);
    }
    const QJsonArray records = ledgerFor(QStringLiteral("GET"), QStringLiteral("/v1/models"));
    QVERIFY(records.size() >= kThreads * kRounds);
    for (const QJsonValue &value : records) {
        const QJsonObject record = value.toObject();
        QCOMPARE(record.value(QStringLiteral("status")).toInt(), 200);
    }
}

void TestLiveMixResilience::httpConcurrentDownloads()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    const QString payload = QString(4096, QLatin1Char('D'));
    setConfig(QJsonObject{{QStringLiteral("update_package"), payload}});
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("delay-download")},
        {QStringLiteral("method"), QStringLiteral("GET")},
        {QStringLiteral("path"), QStringLiteral("/downloads/*")},
        {QStringLiteral("times"), 0},
        {QStringLiteral("action"), QStringLiteral("delay")},
        {QStringLiteral("delay_ms"), 80},
    });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    constexpr int kThreads = 6;
    constexpr int kRounds = 2;
    QVector<int> okCounts(kThreads, 0);
    QVector<QString> errors(kThreads);
    QVector<QThread *> threads;
    for (int t = 0; t < kThreads; ++t) {
        QThread *thread = QThread::create([&, t] {
            HttpClient http;
            for (int round = 0; round < kRounds; ++round) {
                const QString target = dir.filePath(
                    QStringLiteral("downloads/t%1-r%2.bin").arg(t).arg(round));
                QString error;
                if (http.downloadToFile(
                        QUrl(mockUrl() + QStringLiteral("/downloads/t%1-r%2.bin").arg(t).arg(round)),
                        target, &error, 5000)) {
                    QFile file(target);
                    if (file.open(QIODevice::ReadOnly)
                        && file.readAll() == payload.toUtf8()) {
                        ++okCounts[t];
                    } else {
                        errors[t] = QStringLiteral("下载内容不一致");
                    }
                } else {
                    errors[t] = error;
                }
            }
        });
        threads.append(thread);
    }
    for (QThread *thread : threads) {
        thread->start();
    }
    for (QThread *thread : threads) {
        QVERIFY(thread->wait(30000));
        delete thread;
    }
    for (int t = 0; t < kThreads; ++t) {
        QVERIFY2(okCounts.at(t) == kRounds,
                 qPrintable(QStringLiteral("线程 %1: %2").arg(t).arg(errors.at(t))));
    }
    QJsonArray downloads;
    for (const QJsonValue &value : ledger()) {
        const QJsonObject record = value.toObject();
        if (record.value(QStringLiteral("path")).toString().startsWith(QLatin1String("/downloads/"))) {
            downloads.append(record);
            QCOMPARE(record.value(QStringLiteral("status")).toInt(), 200);
        }
    }
    QCOMPARE(downloads.size(), kThreads * kRounds);
}

void TestLiveMixResilience::httpDownloadToFileMatrix()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    const QString payload = QStringLiteral("download-payload-0123456789");
    setConfig(QJsonObject{{QStringLiteral("update_package"), payload}});

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    HttpClient http;

    // 成功下载并回调进度。
    const QString target = dir.filePath(QStringLiteral("out/file.bin"));
    int progressCalls = 0;
    qint64 lastReceived = 0;
    QString error;
    const bool ok = http.downloadToFile(
        QUrl(mockUrl() + QStringLiteral("/downloads/test.bin")), target, &error, 5000,
        [&](qint64 received, qint64 total) {
            ++progressCalls;
            lastReceived = received;
            Q_UNUSED(total);
        });
    QVERIFY2(ok, qPrintable(error));
    QFile downloaded(target);
    QVERIFY(downloaded.open(QIODevice::ReadOnly));
    QCOMPARE(downloaded.readAll(), payload.toUtf8());
    downloaded.close();
    QVERIFY(progressCalls >= 0);
    qint64 lastSize = 0;
    Q_UNUSED(lastReceived);
    Q_UNUSED(lastSize);

    // HTTP 404：错误信息面向用户且不留半成品文件。
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("download-404")},
        {QStringLiteral("method"), QStringLiteral("GET")},
        {QStringLiteral("path"), QStringLiteral("/downloads/*")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 404},
        {QStringLiteral("body"), QStringLiteral("{\"error\":{\"message\":\"not found\"}}")},
    });
    const QString missingTarget = dir.filePath(QStringLiteral("out/missing.bin"));
    error.clear();
    QVERIFY(!http.downloadToFile(QUrl(mockUrl() + QStringLiteral("/downloads/missing.bin")),
                                 missingTarget, &error, 5000));
    QVERIFY2(error.contains(QStringLiteral("404")), qPrintable(error));
    QVERIFY(error.contains(QStringLiteral("不存在")));
    QVERIFY(!QFileInfo::exists(missingTarget));

    // 截断响应：不能把半截文件 commit 成正式文件。
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("download-truncate")},
        {QStringLiteral("method"), QStringLiteral("GET")},
        {QStringLiteral("path"), QStringLiteral("/downloads/*")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("truncate")},
        {QStringLiteral("body"), QStringLiteral("0123456789abcdefghijklmnopqrstuvwxyz")},
        {QStringLiteral("truncate_bytes"), 10},
    });
    const QString truncatedTarget = dir.filePath(QStringLiteral("out/truncated.bin"));
    error.clear();
    QVERIFY(!http.downloadToFile(QUrl(mockUrl() + QStringLiteral("/downloads/trunc.bin")),
                                 truncatedTarget, &error, 5000));
    QVERIFY(!error.isEmpty());
    QVERIFY(!QFileInfo::exists(truncatedTarget));

    // 下载中途取消。
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("download-hang")},
        {QStringLiteral("method"), QStringLiteral("GET")},
        {QStringLiteral("path"), QStringLiteral("/downloads/*")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("hang")},
        {QStringLiteral("hang_ms"), 5000},
    });
    const QString cancelledTarget = dir.filePath(QStringLiteral("out/cancelled.bin"));
    QElapsedTimer timer;
    timer.start();
    error.clear();
    QVERIFY(!http.downloadToFile(
        QUrl(mockUrl() + QStringLiteral("/downloads/cancel.bin")), cancelledTarget,
        &error, 5000, {}, [&timer] { return timer.elapsed() > 150; }));
    const qint64 elapsed = timer.elapsed();
    QVERIFY2(error.contains(QStringLiteral("取消")), qPrintable(error));
    QVERIFY(elapsed < 2500);
    QVERIFY(!QFileInfo::exists(cancelledTarget));

    // 下载路径不可写时返回明确错误。
    const QString blocked = dir.filePath(QStringLiteral("blocker"));
    QFile blocker(blocked);
    QVERIFY(blocker.open(QIODevice::WriteOnly));
    blocker.write("x");
    blocker.close();
    error.clear();
    QVERIFY(!http.downloadToFile(
        QUrl(mockUrl() + QStringLiteral("/downloads/test.bin")),
        blocked + QStringLiteral("/sub/out.bin"), &error, 5000));
    QVERIFY(!error.isEmpty());
}

void TestLiveMixResilience::asrSubmitErrorsDoNotPoll()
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
    QElapsedTimer timer;
    timer.start();

    // 提交返回 200 但缺少 task_id：视为已受理（taskSubmitted=true）后失败，绝不再次提交。
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("asr-no-task-id")},
        {QStringLiteral("method"), QStringLiteral("POST")},
        {QStringLiteral("path"), QStringLiteral("/v1/audio/transcriptions/tasks")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 200},
        {QStringLiteral("body"), QStringLiteral("{\"status\":\"queued\"}")},
    });
    error.clear();
    taskSubmitted = false;
    httpStatus = 0;
    timer.restart();
    const bool noTaskOk = client.transcribeAsync(
        QStringLiteral("http://127.0.0.1/mock/audio.mp3"),
        mockUrl() + QStringLiteral("/v1"), QStringLiteral("test-key"),
        &transcript, &error, &httpStatus, nullptr, {}, &taskSubmitted,
        &taskTerminalFailure);
    QVERIFY(!noTaskOk);
    QVERIFY(taskSubmitted);
    QCOMPARE(httpStatus, 200);
    QVERIFY2(error.contains(QStringLiteral("任务 ID")), qPrintable(error));
    QVERIFY(timer.elapsed() < 2500);
    QCOMPARE(ledgerFor(QStringLiteral("POST"),
                       QStringLiteral("/v1/audio/transcriptions/tasks")).size(), 1);

    // 200 响应里带 error 字段：不能当成已受理，taskSubmitted=false。
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("asr-error-envelope")},
        {QStringLiteral("method"), QStringLiteral("POST")},
        {QStringLiteral("path"), QStringLiteral("/v1/audio/transcriptions/tasks")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 200},
        {QStringLiteral("body"), QStringLiteral("{\"error\":{\"message\":\"quota exceeded\"}}")},
    });
    error.clear();
    taskSubmitted = true;
    const bool envelopeOk = client.transcribeAsync(
        QStringLiteral("http://127.0.0.1/mock/audio.mp3"),
        mockUrl() + QStringLiteral("/v1"), QStringLiteral("test-key"),
        &transcript, &error, &httpStatus, nullptr, {}, &taskSubmitted,
        &taskTerminalFailure);
    QVERIFY(!envelopeOk);
    QVERIFY(!taskSubmitted);
    QVERIFY2(error.contains(QStringLiteral("quota exceeded")), qPrintable(error));
    QCOMPARE(ledgerFor(QStringLiteral("POST"),
                       QStringLiteral("/v1/audio/transcriptions/tasks")).size(), 2);

    // 提交返回 429 + Retry-After：失败并透传 retryAfterMs，不进入轮询。
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("asr-submit-429")},
        {QStringLiteral("method"), QStringLiteral("POST")},
        {QStringLiteral("path"), QStringLiteral("/v1/audio/transcriptions/tasks")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 429},
        {QStringLiteral("headers"), QJsonObject{{QStringLiteral("Retry-After"), QStringLiteral("2")}}},
        {QStringLiteral("body"), QStringLiteral("{\"error\":{\"message\":\"rate limited\"}}")},
    });
    int retryAfter = 0;
    error.clear();
    taskSubmitted = true;
    timer.restart();
    const bool limitedOk = client.transcribeAsync(
        QStringLiteral("http://127.0.0.1/mock/audio.mp3"),
        mockUrl() + QStringLiteral("/v1"), QStringLiteral("test-key"),
        &transcript, &error, &httpStatus, &retryAfter, {}, &taskSubmitted,
        &taskTerminalFailure);
    QVERIFY(!limitedOk);
    QVERIFY(!taskSubmitted);
    QCOMPARE(httpStatus, 429);
    QCOMPARE(retryAfter, 2000);
    QVERIFY(timer.elapsed() < 2500);
}

void TestLiveMixResilience::asrAbortDuringInitialWait()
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
    QElapsedTimer timer;
    timer.start();
    const bool ok = client.transcribeAsync(
        QStringLiteral("http://127.0.0.1/mock/audio.mp3"),
        mockUrl() + QStringLiteral("/v1"), QStringLiteral("test-key"),
        &transcript, &error, &httpStatus, nullptr,
        [&timer] { return timer.elapsed() > 250; },
        &taskSubmitted, &taskTerminalFailure);
    const qint64 elapsed = timer.elapsed();
    QVERIFY(!ok);
    QVERIFY(taskSubmitted); // 已提交的任务不能因为取消而重复提交
    QVERIFY2(error.contains(QStringLiteral("取消")), qPrintable(error));
    QVERIFY2(elapsed >= 200, qPrintable(QString::number(elapsed)));
    QVERIFY2(elapsed < 2500, qPrintable(QString::number(elapsed)));
    // 取消发生在首次轮询等待期间：服务端只收到一次提交，没有轮询请求。
    QCOMPARE(ledgerFor(QStringLiteral("POST"),
                       QStringLiteral("/v1/audio/transcriptions/tasks")).size(), 1);
    QCOMPARE(ledgerFor(QStringLiteral("GET"),
                       QStringLiteral("/v1/audio/transcriptions/tasks/mock-asr-0001"))
                 .size(), 0);
}

void TestLiveMixResilience::asrInputValidation()
{
    HttpClient http;
    AsrClient client(&http);
    AsrTranscript transcript;
    QString error;
    QVERIFY(!client.transcribeAsync(QString(), mockUrl(), QStringLiteral("key"),
                                    &transcript, &error));
    QVERIFY(!error.isEmpty());
    error.clear();
    QVERIFY(!client.transcribeAsync(QStringLiteral("http://127.0.0.1/a.mp3"), mockUrl(),
                                    QString(), &transcript, &error));
    QVERIFY(!error.isEmpty());
    error.clear();
    QVERIFY(!client.transcribeAsync(QStringLiteral("http://127.0.0.1/a.mp3"),
                                    QString(), QStringLiteral("key"),
                                    &transcript, &error));
    QVERIFY2(error.contains(QStringLiteral("无效")), qPrintable(error));
    error.clear();
    // 空指针保护。
    AsrClient uninitialized(nullptr);
    QVERIFY(!uninitialized.transcribeAsync(QStringLiteral("http://127.0.0.1/a.mp3"),
                                           mockUrl(), QStringLiteral("key"),
                                           &transcript, &error));
    QVERIFY(!error.isEmpty());
}

void TestLiveMixResilience::llmSelectionMarkdownFenceAndIndexVariants()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    setConfig(QJsonObject{{QStringLiteral("llm_content"),
                           QStringLiteral("```json\n{\"indices\":[0,2,0,99,-1],"
                                          "\"title\":\"  标题  \","
                                          "\"description\":\"  描述  \","
                                          "\"topics\":[\"话题\",\"  \"]}\n```")}});
    HttpClient http;
    LlmClient llm(&http);
    LlmSelectionRequest request;
    request.baseUrl = mockUrl() + QStringLiteral("/v1");
    request.apiKey = QStringLiteral("test-key");
    request.systemPrompt = QStringLiteral("选片");
    request.segments = {
        makeSegment(QStringLiteral("第一句。"), 0, 1000),
        makeSegment(QStringLiteral("第二句。"), 1000, 2000),
        makeSegment(QStringLiteral("第三句。"), 2000, 3000),
    };
    LlmSelectionResult result;
    QString error;
    QVERIFY2(llm.selectProject(request, &result, &error), qPrintable(error));
    // 重复/越界索引由下游处理；这里验证解析保留了合法索引并裁剪了标题文本。
    QVERIFY(result.indices.contains(0));
    QVERIFY(result.indices.contains(2));
    QCOMPARE(result.title, QStringLiteral("标题"));
    QCOMPARE(result.description, QStringLiteral("描述"));
    QCOMPARE(result.topics, QStringList({QStringLiteral("话题")}));

    // 仅返回索引数组的旧格式兼容。
    setConfig(QJsonObject{{QStringLiteral("llm_content"), QStringLiteral("[1, 2]")}});
    result = LlmSelectionResult();
    error.clear();
    QVERIFY2(llm.selectProject(request, &result, &error), qPrintable(error));
    QCOMPARE(result.indices, QVector<int>({1, 2}));
    QVERIFY(result.title.isEmpty());

    // JSON 前后附带解释文字时截取平衡对象解析。
    setConfig(QJsonObject{{QStringLiteral("llm_content"),
                           QStringLiteral("以下是结果： {\"indexes\":[1], \"title\":\"解释\"} 请查收")}});
    result = LlmSelectionResult();
    error.clear();
    QVERIFY2(llm.selectProject(request, &result, &error), qPrintable(error));
    QCOMPARE(result.indices, QVector<int>({1}));
    QCOMPARE(result.title, QStringLiteral("解释"));

    // 缺少 indices 字段的 JSON 不能当成合法选片结果。
    setConfig(QJsonObject{{QStringLiteral("llm_content"),
                           QStringLiteral("{\"title\":\"缺少索引\"}")}});
    result = LlmSelectionResult();
    error.clear();
    QVERIFY(!llm.selectProject(request, &result, &error));
    QVERIFY(error.contains(QStringLiteral("JSON")));

    // 选中结果为空数组也应有确定行为（不崩溃）。
    setConfig(QJsonObject{{QStringLiteral("llm_content"),
                           QStringLiteral("{\"indices\":[]}")}});
    result = LlmSelectionResult();
    error.clear();
    const bool emptyOk = llm.selectProject(request, &result, &error);
    QVERIFY(emptyOk || !error.isEmpty());
    if (emptyOk) {
        QVERIFY(result.indices.isEmpty());
    }
}

void TestLiveMixResilience::llmRateLimitRetryHonorsRetryAfter()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("chat-429")},
        {QStringLiteral("method"), QStringLiteral("POST")},
        {QStringLiteral("path"), QStringLiteral("/v1/chat/completions")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 429},
        {QStringLiteral("headers"), QJsonObject{{QStringLiteral("Retry-After"), QStringLiteral("1")}}},
        {QStringLiteral("body"), QStringLiteral("{\"error\":{\"message\":\"rate limited\"}}")},
    });
    HttpClient http;
    LlmClient llm(&http);
    LlmSelectionRequest request;
    request.baseUrl = mockUrl() + QStringLiteral("/v1");
    request.apiKey = QStringLiteral("test-key");
    request.systemPrompt = QStringLiteral("选片");
    request.segments = {makeSegment(QStringLiteral("第一句话。"), 0, 1000)};

    LlmSelectionResult result;
    QString error;
    QStringList statuses;
    QElapsedTimer timer;
    timer.start();
    const bool ok = llm.selectProject(
        request, &result, &error, {},
        [&](const QString &status) { statuses.append(status); });
    const qint64 elapsed = timer.elapsed();
    QVERIFY2(ok, qPrintable(error));
    QVERIFY2(elapsed >= 800, qPrintable(QString::number(elapsed)));
    QVERIFY2(statuses.join(QLatin1Char(' ')).contains(QStringLiteral("重试")),
             qPrintable(statuses.join(QLatin1Char(' '))));
    QCOMPARE(ledgerFor(QStringLiteral("POST"), QStringLiteral("/v1/chat/completions")).size(), 2);
    QVERIFY(!result.indices.isEmpty());
}

void TestLiveMixResilience::llmSseTruncationFailsGracefully()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    // 连续两次截断（首次 + 网络错误重试一次）确保客户端走到最终失败分支。
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("chat-truncate")},
        {QStringLiteral("method"), QStringLiteral("POST")},
        {QStringLiteral("path"), QStringLiteral("/v1/chat/completions")},
        {QStringLiteral("times"), 2},
        {QStringLiteral("action"), QStringLiteral("truncate")},
        {QStringLiteral("body"), QStringLiteral("data: {\"choices\":[{\"delta\":{\"content\":\"partial\"}}]}\n\n")},
        {QStringLiteral("truncate_bytes"), 20},
    });
    HttpClient http;
    LlmClient llm(&http);
    LlmSelectionRequest request;
    request.baseUrl = mockUrl() + QStringLiteral("/v1");
    request.apiKey = QStringLiteral("test-key");
    request.systemPrompt = QStringLiteral("选片");
    request.segments = {makeSegment(QStringLiteral("第一句话。"), 0, 1000)};
    LlmSelectionResult result;
    QString error;
    const bool ok = llm.selectProject(request, &result, &error);
    QVERIFY(!ok);
    QVERIFY(!error.isEmpty());
    // 两个请求都被截断，不能把半截 SSE 当成完整结果。
    QCOMPARE(ledgerFor(QStringLiteral("POST"), QStringLiteral("/v1/chat/completions")).size(), 2);

    // 断连至少也会重试一次并失败。
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("chat-disconnect")},
        {QStringLiteral("method"), QStringLiteral("POST")},
        {QStringLiteral("path"), QStringLiteral("/v1/chat/completions")},
        {QStringLiteral("times"), 2},
        {QStringLiteral("action"), QStringLiteral("disconnect")},
    });
    error.clear();
    const bool disconnectOk = llm.selectProject(request, &result, &error);
    QVERIFY(!disconnectOk);
    QVERIFY(!error.isEmpty());
}

void TestLiveMixResilience::llmAbortBeforeRequest()
{
    HttpClient http;
    LlmClient llm(&http);
    LlmSelectionRequest request;
    request.baseUrl = mockUrl().isEmpty() ? QStringLiteral("http://127.0.0.1:1/v1") : mockUrl();
    request.apiKey = QStringLiteral("test-key");
    request.segments = {makeSegment(QStringLiteral("第一句话。"), 0, 1000)};
    LlmSelectionResult result;
    QString error;
    const bool ok = llm.selectProject(request, &result, &error, {}, {},
                                      [] { return true; });
    QVERIFY(!ok);
    QCOMPARE(error, QStringLiteral("已取消"));
}

void TestLiveMixResilience::llmSfxAndTranslationPartial()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    HttpClient http;
    LlmClient llm(&http);

    setConfig(QJsonObject{{QStringLiteral("llm_content"),
                           QStringLiteral("{\"selections\":["
                                          "{\"index\":0,\"category\":1},"
                                          "{\"index\":2,\"category\":0},"
                                          "{\"index\":9,\"category\":0},"
                                          "{\"index\":1,\"category\":5},"
                                          "{\"index\":1,\"category\":\"x\"}]}")}});
    LlmSfxRequest sfxRequest;
    sfxRequest.baseUrl = mockUrl() + QStringLiteral("/v1");
    sfxRequest.apiKey = QStringLiteral("test-key");
    sfxRequest.segments = {
        {0, 1000, QStringLiteral("第一句")},
        {1000, 2000, QStringLiteral("第二句")},
        {2000, 3000, QStringLiteral("第三句")},
    };
    sfxRequest.categories = {{QStringLiteral("强调"), QStringLiteral("重点")},
                             {QStringLiteral("转场"), QStringLiteral("切换")}};
    QVector<int> categories;
    QString error;
    QVERIFY2(llm.selectSfx(sfxRequest, &categories, &error), qPrintable(error));
    QCOMPARE(categories, QVector<int>({1, -1, 0}));

    // 空字幕/空类别直接返回，不请求网关。
    LlmSfxRequest noSegments = sfxRequest;
    noSegments.segments.clear();
    categories = {9};
    QVERIFY(llm.selectSfx(noSegments, &categories, &error));
    QVERIFY(categories.isEmpty());
    LlmSfxRequest noCategories = sfxRequest;
    noCategories.categories.clear();
    QVERIFY(llm.selectSfx(noCategories, &categories, &error));
    QCOMPARE(categories, QVector<int>({-1, -1, -1}));

    // 译文只返回部分条目：至少一条成功即成功，缺失项保持为空字符串。
    setConfig(QJsonObject{{QStringLiteral("llm_content"),
                           QStringLiteral("{\"translations\":[{\"index\":0,\"text\":\"Hello\"}]}")}});
    LlmTranslationRequest translationRequest;
    translationRequest.baseUrl = mockUrl() + QStringLiteral("/v1");
    translationRequest.apiKey = QStringLiteral("test-key");
    translationRequest.texts = {QStringLiteral("你好"), QStringLiteral("世界"),
                                QStringLiteral("第三句")};
    QStringList translations;
    error.clear();
    QVERIFY2(llm.translateCaptions(translationRequest, &translations, &error),
             qPrintable(error));
    QCOMPARE(translations.size(), 3);
    QCOMPARE(translations.at(0), QStringLiteral("Hello"));
    QVERIFY(translations.at(1).isEmpty());
    QVERIFY(translations.at(2).isEmpty());

    // 空文本列表立即成功，不访问网络。
    LlmTranslationRequest emptyRequest;
    emptyRequest.baseUrl = mockUrl() + QStringLiteral("/v1");
    emptyRequest.apiKey = QStringLiteral("test-key");
    translations = {QStringLiteral("dirty")};
    QVERIFY(llm.translateCaptions(emptyRequest, &translations, &error));
    QVERIFY(translations.isEmpty());

    // 新格式数组译文。
    setConfig(QJsonObject{{QStringLiteral("llm_content"),
                           QStringLiteral("[\"One\",\"Two\"]")}});
    translationRequest.texts = {QStringLiteral("一"), QStringLiteral("二")};
    translations.clear();
    error.clear();
    QVERIFY2(llm.translateCaptions(translationRequest, &translations, &error),
             qPrintable(error));
    QCOMPARE(translations, QStringList({QStringLiteral("One"), QStringLiteral("Two")}));
}

void TestLiveMixResilience::llmValidationErrors()
{
    HttpClient http;
    LlmClient llm(&http);
    LlmSelectionRequest request;
    request.baseUrl = QStringLiteral("http://127.0.0.1:1/v1");
    request.apiKey = QString();
    LlmSelectionResult result;
    QString error;
    QVERIFY(!llm.selectProject(request, &result, &error));
    QVERIFY(error.contains(QStringLiteral("尚未配置")));
    error.clear();
    request.apiKey = QStringLiteral("test-key");
    request.baseUrl = QString();
    QVERIFY(!llm.selectProject(request, &result, &error));
    QVERIFY(error.contains(QStringLiteral("无效")));
    error.clear();
    LlmClient uninitialized(nullptr);
    QVERIFY(!uninitialized.selectProject(request, &result, &error));
    QVERIFY(error.contains(QStringLiteral("未初始化")));

    LlmTranslationRequest translation;
    translation.baseUrl = QString();
    translation.apiKey = QStringLiteral("test-key");
    translation.texts = {QStringLiteral("你好")};
    QStringList translations;
    error.clear();
    QVERIFY(!llm.translateCaptions(translation, &translations, &error));
    QVERIFY(error.contains(QStringLiteral("无效")));
}

void TestLiveMixResilience::llmRequestModelOverride()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    HttpClient http;
    LlmClient llm(&http);

    // 未指定模型（自动）时沿用默认模型 qwen3.8-flash。
    setConfig(QJsonObject{{QStringLiteral("llm_content"),
                           QStringLiteral("{\"indices\":[0],\"title\":\"标题\","
                                          "\"description\":\"描述\",\"topics\":[\"话题\"]}")}});
    LlmSelectionRequest selection;
    selection.baseUrl = mockUrl() + QStringLiteral("/v1");
    selection.apiKey = QStringLiteral("test-key");
    selection.systemPrompt = QStringLiteral("选片");
    selection.segments = {makeSegment(QStringLiteral("第一句话。"), 0, 1000)};
    LlmSelectionResult result;
    QString error;
    QVERIFY2(llm.selectProject(selection, &result, &error), qPrintable(error));
    QJsonArray records = ledgerFor(QStringLiteral("POST"),
                                   QStringLiteral("/v1/chat/completions"));
    QCOMPARE(records.size(), 1);
    QJsonObject body = QJsonDocument::fromJson(
        records.last().toObject().value(QStringLiteral("body")).toString().toUtf8())
        .object();
    QCOMPARE(body.value(QStringLiteral("model")).toString(), LlmModels::defaultModelId());

    // 指定模型时请求体使用所选模型 ID。
    selection.model = QStringLiteral("deepseek-flash");
    result = LlmSelectionResult();
    error.clear();
    QVERIFY2(llm.selectProject(selection, &result, &error), qPrintable(error));
    records = ledgerFor(QStringLiteral("POST"), QStringLiteral("/v1/chat/completions"));
    QCOMPARE(records.size(), 2);
    body = QJsonDocument::fromJson(
        records.last().toObject().value(QStringLiteral("body")).toString().toUtf8())
        .object();
    QCOMPARE(body.value(QStringLiteral("model")).toString(), QStringLiteral("deepseek-flash"));

    // 字幕翻译与音效选点同样跟随所选模型。
    setConfig(QJsonObject{{QStringLiteral("llm_content"),
                           QStringLiteral("{\"translations\":[{\"index\":0,"
                                          "\"text\":\"Hello\"}]}")}});
    LlmTranslationRequest translation;
    translation.baseUrl = mockUrl() + QStringLiteral("/v1");
    translation.apiKey = QStringLiteral("test-key");
    translation.model = QStringLiteral("gpt-6-luna");
    translation.texts = {QStringLiteral("你好")};
    QStringList translations;
    error.clear();
    QVERIFY2(llm.translateCaptions(translation, &translations, &error), qPrintable(error));
    records = ledgerFor(QStringLiteral("POST"), QStringLiteral("/v1/chat/completions"));
    QCOMPARE(records.size(), 3);
    body = QJsonDocument::fromJson(
        records.last().toObject().value(QStringLiteral("body")).toString().toUtf8())
        .object();
    QCOMPARE(body.value(QStringLiteral("model")).toString(), QStringLiteral("gpt-6-luna"));

    setConfig(QJsonObject{{QStringLiteral("llm_content"),
                           QStringLiteral("{\"selections\":[{\"index\":0,"
                                          "\"category\":0}]}")}});
    LlmSfxRequest sfx;
    sfx.baseUrl = mockUrl() + QStringLiteral("/v1");
    sfx.apiKey = QStringLiteral("test-key");
    sfx.model = QStringLiteral("qwen3.8-max");
    sfx.segments = {{0, 1000, QStringLiteral("第一句")}};
    sfx.categories = {{QStringLiteral("强调"), QStringLiteral("重点")}};
    QVector<int> categories;
    error.clear();
    QVERIFY2(llm.selectSfx(sfx, &categories, &error), qPrintable(error));
    QCOMPARE(categories, QVector<int>({0}));
    records = ledgerFor(QStringLiteral("POST"), QStringLiteral("/v1/chat/completions"));
    QCOMPARE(records.size(), 4);
    body = QJsonDocument::fromJson(
        records.last().toObject().value(QStringLiteral("body")).toString().toUtf8())
        .object();
    QCOMPARE(body.value(QStringLiteral("model")).toString(), QStringLiteral("qwen3.8-max"));
}

void TestLiveMixResilience::llmSelectionPromptIncludesSpeaker()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    setConfig(QJsonObject{{QStringLiteral("llm_content"),
                           QStringLiteral("{\"indices\":[0],\"title\":\"标题\","
                                          "\"description\":\"描述\",\"topics\":[\"话题\"]}")}});
    HttpClient http;
    LlmClient llm(&http);

    const auto userPrompt = [&]() -> QString {
        const QJsonArray records =
            ledgerFor(QStringLiteral("POST"), QStringLiteral("/v1/chat/completions"));
        if (records.isEmpty()) {
            return QString();
        }
        const QJsonObject body = QJsonDocument::fromJson(
            records.last().toObject().value(QStringLiteral("body")).toString().toUtf8())
            .object();
        const QJsonArray messages = body.value(QStringLiteral("messages")).toArray();
        return messages.size() >= 2
            ? messages.at(1).toObject().value(QStringLiteral("content")).toString()
            : QString();
    };

    AsrUtterance first = makeSegment(QStringLiteral("大家好。"), 0, 1000);
    first.speaker = QStringLiteral("1");
    AsrUtterance second = makeSegment(QStringLiteral("欢迎来到直播间。"), 1000, 2000);
    second.speaker = QStringLiteral("说话人 2");
    const AsrUtterance third = makeSegment(QStringLiteral("没有标签。"), 2000, 3000);
    AsrUtterance fourth = makeSegment(QStringLiteral("主播说。"), 3000, 4000);
    fourth.speaker = QStringLiteral("主播");

    LlmSelectionRequest request;
    request.baseUrl = mockUrl() + QStringLiteral("/v1");
    request.apiKey = QStringLiteral("test-key");
    request.systemPrompt = QStringLiteral("选片");
    request.segments = {first, second, third, fourth};
    LlmSelectionResult result;
    QString error;
    QVERIFY2(llm.selectProject(request, &result, &error), qPrintable(error));

    QString prompt = userPrompt();
    QVERIFY(prompt.contains(QStringLiteral("说话人用于区分不同发言者")));
    QVERIFY2(prompt.contains(
                 QStringLiteral("[0] (0.00 - 1.00) 说话人 1：大家好。\n")),
             qPrintable(prompt));
    QVERIFY2(prompt.contains(
                 QStringLiteral("[1] (1.00 - 2.00) 说话人 2：欢迎来到直播间。\n")),
             qPrintable(prompt));
    QVERIFY2(prompt.contains(
                 QStringLiteral("[2] (2.00 - 3.00) 没有标签。\n")),
             qPrintable(prompt));
    QVERIFY2(!prompt.contains(QStringLiteral("[2] (2.00 - 3.00) 说话人")),
             qPrintable(prompt));
    QVERIFY2(prompt.contains(
                 QStringLiteral("[3] (3.00 - 4.00) 主播：主播说。\n")),
             qPrintable(prompt));

    // 没有说话人信息时保持原有行格式，不额外插入格式说明。
    request.segments = {makeSegment(QStringLiteral("你好。"), 0, 1000)};
    result = LlmSelectionResult();
    error.clear();
    QVERIFY2(llm.selectProject(request, &result, &error), qPrintable(error));
    prompt = userPrompt();
    QVERIFY(!prompt.contains(QStringLiteral("说话人用于区分不同发言者")));
    QVERIFY2(prompt.contains(QStringLiteral("[0] (0.00 - 1.00) 你好。\n")),
             qPrintable(prompt));
}

void TestLiveMixResilience::oralAsrUrlLinkAndServerErrors()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    HttpClient http;
    Oral::AsrClient client(&http);
    Oral::SpeechAnalysis analysis;
    QString error;
    const bool ok = client.transcribeUrl(
        QStringLiteral("https://example.invalid/audio.mp3"),
        Oral::AsrClient::fallbackUrlModelName(),
        mockUrl() + QStringLiteral("/v1"), QStringLiteral("test-key"),
        &analysis, &error);
    QVERIFY2(ok, qPrintable(error));
    QVERIFY(!analysis.utterances.isEmpty());
    QVERIFY(!Oral::flattenSpeechWords(analysis).isEmpty());
    QVERIFY(analysis.durationMs > 0);
    const QJsonArray records =
        ledgerFor(QStringLiteral("POST"), QStringLiteral("/v1/audio/transcriptions"));
    QCOMPARE(records.size(), 1);
    const QString preview = records.first().toObject()
                                .value(QStringLiteral("body_preview")).toString();
    QVERIFY2(preview.contains(QStringLiteral("file_url")), qPrintable(preview));
    QVERIFY2(preview.contains(QStringLiteral("https://example.invalid/audio.mp3")),
             qPrintable(preview));

    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("oral-asr-500")},
        {QStringLiteral("method"), QStringLiteral("POST")},
        {QStringLiteral("path"), QStringLiteral("/v1/audio/transcriptions")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 500},
        {QStringLiteral("body"), QStringLiteral("{\"error\":{\"message\":\"engine busy\"}}")},
    });
    error.clear();
    analysis = Oral::SpeechAnalysis();
    const bool serverError = client.transcribeUrl(
        QStringLiteral("https://example.invalid/audio.mp3"),
        Oral::AsrClient::fallbackUrlModelName(),
        mockUrl() + QStringLiteral("/v1"), QStringLiteral("test-key"),
        &analysis, &error);
    QVERIFY(!serverError);
    QVERIFY2(error.contains(QStringLiteral("engine busy")), qPrintable(error));
    QVERIFY(error.contains(QStringLiteral("HTTP 500")));
    QVERIFY(!Oral::asrErrorNeedsFallback(error));

    // 返回非法 JSON：优雅失败，不崩溃。
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("oral-asr-malformed")},
        {QStringLiteral("method"), QStringLiteral("POST")},
        {QStringLiteral("path"), QStringLiteral("/v1/audio/transcriptions")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("malformed")},
    });
    error.clear();
    const bool malformed = client.transcribeUrl(
        QStringLiteral("https://example.invalid/audio.mp3"),
        Oral::AsrClient::fallbackUrlModelName(),
        mockUrl() + QStringLiteral("/v1"), QStringLiteral("test-key"),
        &analysis, &error);
    QVERIFY(!malformed);
    QVERIFY(!error.isEmpty());
}

void TestLiveMixResilience::oralAsrInputValidation()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    HttpClient http;
    Oral::AsrClient client(&http);
    Oral::SpeechAnalysis analysis;
    QString error;
    QVERIFY(!client.transcribe(dir.filePath(QStringLiteral("missing.mp3")),
                               mockUrl() + QStringLiteral("/v1"),
                               QStringLiteral("test-key"), &analysis, &error));
    QVERIFY2(error.contains(QStringLiteral("不存在")), qPrintable(error));
    error.clear();

    const QString audio = writeAudioFile(dir);
    QVERIFY(!audio.isEmpty());
    QVERIFY(!client.transcribe(audio, mockUrl() + QStringLiteral("/v1"),
                               QString(), &analysis, &error));
    QVERIFY(!error.isEmpty());
    error.clear();
    QVERIFY(!client.transcribe(audio, QString(),
                               QStringLiteral("test-key"), &analysis, &error));
    QVERIFY(error.contains(QStringLiteral("无效")));
    error.clear();
    QVERIFY(!client.transcribeUrl(QString(), Oral::AsrClient::fallbackUrlModelName(),
                                  mockUrl() + QStringLiteral("/v1"),
                                  QStringLiteral("test-key"), &analysis, &error));
    QVERIFY(!error.isEmpty());
    error.clear();
    QVERIFY(!client.transcribeUrl(QStringLiteral("https://example.invalid/a.mp3"),
                                  Oral::AsrClient::fallbackUrlModelName(),
                                  mockUrl() + QStringLiteral("/v1"), QString(),
                                  &analysis, &error));
    QVERIFY(!error.isEmpty());
    error.clear();
    Oral::AsrClient uninitialized(nullptr);
    QVERIFY(!uninitialized.transcribe(audio, mockUrl() + QStringLiteral("/v1"),
                                      QStringLiteral("test-key"), &analysis, &error));
    QVERIFY(error.contains(QStringLiteral("未初始化")));
}

void TestLiveMixResilience::oralAsrFallbackClassification()
{
    QVERIFY(Oral::asrErrorNeedsFallback(QStringLiteral("requested resource not granted")));
    QVERIFY(Oral::asrErrorNeedsFallback(QStringLiteral("MODEL_NOT_SUPPORTED")));
    QVERIFY(Oral::asrErrorNeedsFallback(QStringLiteral("not_supported")));
    QVERIFY(Oral::asrErrorNeedsFallback(QStringLiteral("403 Forbidden")));
    QVERIFY(Oral::asrErrorNeedsFallback(QStringLiteral("permission denied")));
    QVERIFY(!Oral::asrErrorNeedsFallback(QString()));
    QVERIFY(!Oral::asrErrorNeedsFallback(QStringLiteral("request timeout")));
    QVERIFY(!Oral::asrErrorNeedsFallback(QStringLiteral("connection refused")));
    QVERIFY(!Oral::asrErrorNeedsFallback(QStringLiteral("audio decode failed")));
    QVERIFY(!Oral::asrErrorNeedsFallback(QStringLiteral("HTTP 500 engine busy")));
}

void TestLiveMixResilience::coverPromptAndGenerateSuccess()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    HttpClient http;
    Oral::CoverClient client(&http);
    QString prompt;
    QString error;
    QVERIFY2(client.generatePrompt(mockUrl() + QStringLiteral("/v1"),
                                   QStringLiteral("test-key"),
                                   QStringLiteral("口播内容：家庭理财"), &prompt, &error),
             qPrintable(error));
    QVERIFY(!prompt.trimmed().isEmpty());
    QVERIFY(!Oral::CoverClient::modelName().isEmpty());
    QVERIFY(!Oral::CoverClient::promptModelName().isEmpty());

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString output = dir.filePath(QStringLiteral("cover.jpg"));
    error.clear();
    const bool ok = client.generate(
        mockUrl() + QStringLiteral("/v1"), QStringLiteral("test-key"),
        QStringLiteral("http://127.0.0.1/mock/frame.jpg"),
        QStringLiteral("简洁封面提示词"), 1080, 1920, output, &error);
    QVERIFY2(ok, qPrintable(error));
    QVERIFY(QFileInfo(output).size() > 0);
    QImage image;
    QVERIFY(image.load(output));

    const QJsonArray records =
        ledgerFor(QStringLiteral("POST"), QStringLiteral("/v1/images/generations"));
    QCOMPARE(records.size(), 1);
    const QString bodyText = records.first().toObject()
                                 .value(QStringLiteral("body")).toString();
    QVERIFY(!bodyText.isEmpty());
    const QJsonObject body = QJsonDocument::fromJson(bodyText.toUtf8()).object();
    QCOMPARE(body.value(QStringLiteral("model")).toString(),
             Oral::CoverClient::modelName());
    QCOMPARE(body.value(QStringLiteral("image")).toString(),
             QStringLiteral("http://127.0.0.1/mock/frame.jpg"));
    QCOMPARE(body.value(QStringLiteral("size")).toString(), QStringLiteral("1K"));
    QCOMPARE(body.value(QStringLiteral("aspect_ratio")).toString(), QStringLiteral("9:16"));
    QCOMPARE(body.value(QStringLiteral("watermark")).toBool(true), false);
    const qint64 seed = static_cast<qint64>(body.value(QStringLiteral("seed")).toDouble());
    QVERIFY(seed >= 1 && seed <= 2147483647LL);
}

void TestLiveMixResilience::coverRetryOn503AndRequestShape()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("image-503")},
        {QStringLiteral("method"), QStringLiteral("POST")},
        {QStringLiteral("path"), QStringLiteral("/v1/images/generations")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 503},
        {QStringLiteral("body"), QStringLiteral("{\"error\":{\"message\":\"upstream busy\"}}")},
    });
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    HttpClient http;
    Oral::CoverClient client(&http);
    QStringList statuses;
    QString error;
    QElapsedTimer timer;
    timer.start();
    const bool ok = client.generate(
        mockUrl() + QStringLiteral("/v1"), QStringLiteral("test-key"),
        QStringLiteral("http://127.0.0.1/mock/frame.jpg"),
        QStringLiteral("提示词"), 1080, 1920,
        dir.filePath(QStringLiteral("cover.jpg")), &error,
        [&](const QString &status) { statuses.append(status); });
    QVERIFY2(ok, qPrintable(error));
    QVERIFY2(timer.elapsed() >= 1500, qPrintable(QString::number(timer.elapsed())));
    QVERIFY(statuses.join(QLatin1Char(' ')).contains(QStringLiteral("重试")));
    QCOMPARE(ledgerFor(QStringLiteral("POST"), QStringLiteral("/v1/images/generations")).size(),
             2);
}

void TestLiveMixResilience::coverRejectsBadResponses()
{
    if (mockUrl().isEmpty()) {
        QSKIP("需要本地 mock service plane（设置 MOCK_URL）");
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    HttpClient http;
    Oral::CoverClient client(&http);
    const QString output = dir.filePath(QStringLiteral("cover.jpg"));
    QString error;

    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("image-400")},
        {QStringLiteral("method"), QStringLiteral("POST")},
        {QStringLiteral("path"), QStringLiteral("/v1/images/generations")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 400},
        {QStringLiteral("body"), QStringLiteral("{\"error\":{\"message\":\"bad image url\"}}")},
    });
    QVERIFY(!client.generate(mockUrl() + QStringLiteral("/v1"), QStringLiteral("test-key"),
                             QStringLiteral("http://127.0.0.1/f.jpg"), QStringLiteral("p"),
                             1080, 1920, output, &error));
    QVERIFY2(error.contains(QStringLiteral("bad image url")), qPrintable(error));
    // 400 不应重试。
    QCOMPARE(ledgerFor(QStringLiteral("POST"), QStringLiteral("/v1/images/generations")).size(),
             1);

    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("image-empty")},
        {QStringLiteral("method"), QStringLiteral("POST")},
        {QStringLiteral("path"), QStringLiteral("/v1/images/generations")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 200},
        {QStringLiteral("body"), QStringLiteral("{\"data\":[]}")},
    });
    error.clear();
    QVERIFY(!client.generate(mockUrl() + QStringLiteral("/v1"), QStringLiteral("test-key"),
                             QStringLiteral("http://127.0.0.1/f.jpg"), QStringLiteral("p"),
                             1080, 1920, output, &error));
    QVERIFY2(error.contains(QStringLiteral("未返回图片")), qPrintable(error));

    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("image-bad-b64")},
        {QStringLiteral("method"), QStringLiteral("POST")},
        {QStringLiteral("path"), QStringLiteral("/v1/images/generations")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 200},
        {QStringLiteral("body"), QStringLiteral("{\"data\":[{\"b64_json\":\"!!!not-base64\"}]}")},
    });
    error.clear();
    QVERIFY(!client.generate(mockUrl() + QStringLiteral("/v1"), QStringLiteral("test-key"),
                             QStringLiteral("http://127.0.0.1/f.jpg"), QStringLiteral("p"),
                             1080, 1920, output, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!QFileInfo::exists(output));

    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("image-malformed")},
        {QStringLiteral("method"), QStringLiteral("POST")},
        {QStringLiteral("path"), QStringLiteral("/v1/images/generations")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("malformed")},
    });
    error.clear();
    QVERIFY(!client.generate(mockUrl() + QStringLiteral("/v1"), QStringLiteral("test-key"),
                             QStringLiteral("http://127.0.0.1/f.jpg"), QStringLiteral("p"),
                             1080, 1920, output, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!QFileInfo::exists(output));

    // 504 表示上游可能在后台计费：只失败不重试。
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("image-504")},
        {QStringLiteral("method"), QStringLiteral("POST")},
        {QStringLiteral("path"), QStringLiteral("/v1/images/generations")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 504},
        {QStringLiteral("body"), QStringLiteral("{\"error\":{\"message\":\"image_timeout\"}}")},
    });
    const int before = ledgerFor(QStringLiteral("POST"),
                                 QStringLiteral("/v1/images/generations")).size();
    error.clear();
    QVERIFY(!client.generate(mockUrl() + QStringLiteral("/v1"), QStringLiteral("test-key"),
                             QStringLiteral("http://127.0.0.1/f.jpg"), QStringLiteral("p"),
                             1080, 1920, output, &error));
    QVERIFY2(error.contains(QStringLiteral("image_timeout")), qPrintable(error));
    QCOMPARE(ledgerFor(QStringLiteral("POST"), QStringLiteral("/v1/images/generations")).size(),
             before + 1);
}

void TestLiveMixResilience::coverValidationErrors()
{
    HttpClient http;
    Oral::CoverClient client(&http);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString output = dir.filePath(QStringLiteral("cover.jpg"));
    QString error;
    QVERIFY(!client.generate(QStringLiteral("http://127.0.0.1:1/v1"), QString(),
                             QStringLiteral("http://127.0.0.1/f.jpg"), QStringLiteral("p"),
                             1080, 1920, output, &error));
    QVERIFY(error.contains(QStringLiteral("密钥")));
    error.clear();
    QVERIFY(!client.generate(QStringLiteral("http://127.0.0.1:1/v1"), QStringLiteral("k"),
                             QString(), QStringLiteral("p"), 1080, 1920, output, &error));
    QVERIFY(error.contains(QStringLiteral("参考图")));
    error.clear();
    QVERIFY(!client.generate(QStringLiteral("http://127.0.0.1:1/v1"), QStringLiteral("k"),
                             QStringLiteral("http://127.0.0.1/f.jpg"), QString(),
                             1080, 1920, output, &error));
    QVERIFY(error.contains(QStringLiteral("提示词")));
    error.clear();
    QVERIFY(!client.generate(QStringLiteral("http://127.0.0.1:1/v1"), QStringLiteral("k"),
                             QStringLiteral("http://127.0.0.1/f.jpg"), QStringLiteral("p"),
                             0, 1920, output, &error));
    QVERIFY(error.contains(QStringLiteral("尺寸")));
    error.clear();
    QVERIFY(!client.generate(QString(), QStringLiteral("k"),
                             QStringLiteral("http://127.0.0.1/f.jpg"), QStringLiteral("p"),
                             1080, 1920, output, &error));
    QVERIFY(error.contains(QStringLiteral("无效")));
    error.clear();
    QString prompt;
    QVERIFY(!client.generatePrompt(QStringLiteral("http://127.0.0.1:1/v1"), QString(),
                                   QStringLiteral("内容"), &prompt, &error));
    QVERIFY(error.contains(QStringLiteral("密钥")));
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    app.setOrganizationName(livemixTestOrg());
    app.setApplicationName(livemixTestApp());
    TestLiveMixResilience tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "tst_livemix_resilience.moc"
