// 文件作用：同步 HTTP 客户端实现（GET / JSON POST / 文件上传 / 文件下载）。
#include "HttpClient.h"

#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHttpMultiPart>
#include <QRegularExpression>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QSharedPointer>
#include <QTimer>
#include <QUrlQuery>

namespace {

void applyCommonHeaders(QNetworkRequest *request)
{
    request->setRawHeader("Accept", "application/json");
    request->setHeader(QNetworkRequest::UserAgentHeader,
                       QStringLiteral("LiveMixStudio/1.0"));
    // 对象存储下载地址可能经过重定向，允许同安全级别的跳转。
    request->setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                          QNetworkRequest::NoLessSafeRedirectPolicy);
}

QString uploadFileName(const QString &filePath)
{
    // 上传文件名使用纯 ASCII，避免 multipart 头里的中文编码问题。
    const QString suffix = QFileInfo(filePath).suffix().toLower();
    return suffix.isEmpty() ? QStringLiteral("upload.bin")
                            : QStringLiteral("upload.") + suffix;
}

QString sanitizedUrl(const QUrl &url)
{
    if (!url.isValid() || url.isEmpty()) {
        return QString();
    }
    QUrl copy;
    copy.setScheme(url.scheme());
    copy.setHost(url.host());
    if (url.port() > 0) {
        copy.setPort(url.port());
    }
    copy.setPath(url.path());
    // 不保留 query / fragment / userInfo：素材签名地址与参数可能含凭证。
    return copy.toString();
}

QString sanitizedBodySnippet(const QByteArray &body)
{
    if (body.isEmpty()) {
        return QString();
    }
    QString text = QString::fromUtf8(body.left(400));
    text.replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" "));
    text.replace(QRegularExpression(QStringLiteral("sk-[A-Za-z0-9_-]{8,}")),
                 QStringLiteral("sk-***"));
    text.replace(
        QRegularExpression(QStringLiteral("(?i)(bearer\\s+)[A-Za-z0-9._-]{8,}")),
        QStringLiteral("\\1***"));
    if (body.size() > 400) {
        text += QStringLiteral("…");
    }
    return text.trimmed();
}

} // namespace

HttpClient::HttpClient() = default;
HttpClient::~HttpClient() = default;

QJsonObject HttpClient::parseJsonObject(const QByteArray &body)
{
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(body, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return QJsonObject();
    }
    return document.object();
}

int HttpResponse::retryAfterMs(int maxMs) const
{
    const QByteArray raw = headers.value(QByteArrayLiteral("retry-after")).trimmed();
    if (raw.isEmpty()) {
        return 0;
    }
    bool ok = false;
    const int seconds = raw.toInt(&ok);
    if (ok) {
        return qBound(0, seconds * 1000, maxMs);
    }
    const QDateTime date =
        QDateTime::fromString(QString::fromLatin1(raw), Qt::RFC2822Date);
    if (date.isValid()) {
        const qint64 waitMs =
            QDateTime::currentDateTimeUtc().msecsTo(date.toUTC());
        if (waitMs > 0) {
            return int(qMin<qint64>(waitMs, maxMs));
        }
    }
    return 0;
}

QString HttpResponse::diagnostic() const
{
    QStringList parts;
    if (!requestMethod.isEmpty()) {
        parts.append(requestMethod);
    }
    const QString urlText = sanitizedUrl(requestUrl);
    if (!urlText.isEmpty()) {
        parts.append(urlText);
    }
    if (httpStatus > 0) {
        parts.append(QStringLiteral("HTTP %1").arg(httpStatus));
    } else if (!networkOk) {
        parts.append(QStringLiteral("no-http-response"));
    } else {
        parts.append(QStringLiteral("HTTP 0"));
    }
    if (!networkOk && !error.isEmpty()) {
        parts.append(QStringLiteral("error=%1").arg(error));
    }
    const QString bodySnippet = sanitizedBodySnippet(body);
    if (!bodySnippet.isEmpty()) {
        parts.append(QStringLiteral("body=%1").arg(bodySnippet));
    }
    return parts.join(QStringLiteral(" · "));
}

QString httpErrorMessage(const HttpResponse &response, const QString &message)
{
    const QString detail = response.diagnostic();
    if (detail.isEmpty()) {
        return message;
    }
    return QStringLiteral("%1（%2）").arg(message, detail);
}

HttpResponse HttpClient::waitForReply(QNetworkReply *reply, const QUrl &url,
                                      const QByteArray &method, int timeoutMs,
                                      const std::function<bool()> &shouldAbort)
{
    HttpResponse response;
    // 保持既有语义：调用方用 isHttpOk 判断成功，响应头仅作为附加信息。
    QEventLoop loop;
    QTimer timer;
    QTimer abortTimer;
    bool timedOut = false;
    bool aborted = false;

    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, reply, [&] {
        timedOut = true;
        reply->abort();
    });
    if (shouldAbort) {
        abortTimer.setInterval(120);
        QObject::connect(&abortTimer, &QTimer::timeout, reply, [&] {
            if (shouldAbort()) {
                aborted = true;
                reply->abort();
            }
        });
    }
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);

    timer.start(timeoutMs);
    if (shouldAbort) {
        abortTimer.start();
    }
    if (!reply->isFinished()) {
        loop.exec();
    }
    timer.stop();
    abortTimer.stop();

    response.requestUrl = url;
    response.requestMethod = QString::fromLatin1(method);
    response.httpStatus =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    response.networkOk = reply->error() == QNetworkReply::NoError;
    response.body = reply->readAll();
    response.json = parseJsonObject(response.body);
    const QList<QByteArray> headerNames = reply->rawHeaderList();
    for (const QByteArray &name : headerNames) {
        response.headers.insert(name.toLower(), reply->rawHeader(name));
    }
    if (!response.networkOk) {
        if (timedOut) {
            response.error = QStringLiteral("请求超时（%1 秒）").arg(timeoutMs / 1000);
        } else if (aborted) {
            response.error = QStringLiteral("请求已取消");
        } else {
            response.error = reply->errorString();
        }
    }

    reply->deleteLater();
    return response;
}

HttpResponse HttpClient::get(const QUrl &url, int timeoutMs,
                             const std::function<bool()> &shouldAbort)
{
    QNetworkRequest request(url);
    applyCommonHeaders(&request);
    return waitForReply(m_manager.get(request), url, QByteArrayLiteral("GET"),
                        timeoutMs, shouldAbort);
}

HttpResponse HttpClient::getWithHeaders(
    const QUrl &url, const QVector<QPair<QByteArray, QByteArray>> &headers,
    int timeoutMs, const std::function<bool()> &shouldAbort)
{
    QNetworkRequest request(url);
    applyCommonHeaders(&request);
    for (const QPair<QByteArray, QByteArray> &header : headers) {
        request.setRawHeader(header.first, header.second);
    }
    return waitForReply(m_manager.get(request), url, QByteArrayLiteral("GET"),
                        timeoutMs, shouldAbort);
}

HttpResponse HttpClient::postJson(const QUrl &url, const QJsonObject &payload,
                                  const QByteArray &authorization, int timeoutMs,
                                  const std::function<bool()> &shouldAbort)
{
    QNetworkRequest request(url);
    // ContentTypeHeader 只接受 QByteArray；传 QString 会被 Qt 6 忽略并打印
    // setHeader 警告，部分网关会因此拒绝请求。
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QByteArrayLiteral("application/json"));
    if (!authorization.isEmpty()) {
        request.setRawHeader("Authorization", authorization);
    }
    applyCommonHeaders(&request);

    const QByteArray body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    return waitForReply(m_manager.post(request, body), url, QByteArrayLiteral("POST"),
                        timeoutMs, shouldAbort);
}

HttpResponse HttpClient::postJsonStream(
    const QUrl &url, const QJsonObject &payload, const QByteArray &authorization,
    int idleTimeoutMs, const std::function<bool(const QByteArray &)> &onChunk,
    const std::function<bool()> &shouldAbort)
{
    HttpResponse response;
    response.requestUrl = url;
    response.requestMethod = QStringLiteral("POST");

    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QByteArrayLiteral("application/json"));
    if (!authorization.isEmpty()) {
        request.setRawHeader("Authorization", authorization);
    }
    applyCommonHeaders(&request);
    request.setRawHeader("Accept", "text/event-stream");

    const QByteArray body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    QNetworkReply *reply = m_manager.post(request, body);

    QEventLoop loop;
    QTimer timer;
    QTimer abortTimer;
    bool timedOut = false;
    bool aborted = false;
    bool stoppedAtDone = false;

    const auto consume = [&] {
        const QByteArray chunk = reply->readAll();
        if (chunk.isEmpty()) {
            return;
        }
        // 每收到一块数据就重新计时：只要服务端仍在持续输出就不算超时。
        if (loop.isRunning()) {
            timer.start(idleTimeoutMs);
        }
        response.body += chunk;
        if (onChunk && onChunk(chunk)) {
            stoppedAtDone = true;
            loop.quit();
        }
    };

    QObject::connect(reply, &QNetworkReply::readyRead, &loop, consume);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, reply, [&] {
        timedOut = true;
        reply->abort();
    });
    if (shouldAbort) {
        abortTimer.setInterval(120);
        QObject::connect(&abortTimer, &QTimer::timeout, reply, [&] {
            if (shouldAbort()) {
                aborted = true;
                reply->abort();
            }
        });
    }

    timer.setSingleShot(true);
    timer.start(idleTimeoutMs);
    if (shouldAbort) {
        abortTimer.start();
    }
    if (!reply->isFinished()) {
        loop.exec();
    }
    timer.stop();
    abortTimer.stop();
    if (!stoppedAtDone) {
        consume();
    }

    response.httpStatus =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    response.networkOk = reply->error() == QNetworkReply::NoError;
    response.json = parseJsonObject(response.body);
    const QList<QByteArray> headerNames = reply->rawHeaderList();
    for (const QByteArray &name : headerNames) {
        response.headers.insert(name.toLower(), reply->rawHeader(name));
    }
    if (!response.networkOk) {
        response.error = timedOut
                             ? QStringLiteral("请求超时（%1 秒未收到数据）")
                                   .arg(idleTimeoutMs / 1000)
                             : (aborted ? QStringLiteral("请求已取消")
                                        : reply->errorString());
    }

    reply->deleteLater();
    return response;
}

HttpResponse HttpClient::postMultipart(
    const QUrl &url, const QVector<QPair<QString, QString>> &fields,
    const QString &filePath, const QString &fileMimeType,
    const QByteArray &authorization, int timeoutMs,
    const std::function<bool()> &shouldAbort)
{
    HttpResponse response;
    response.requestUrl = url;
    response.requestMethod = QStringLiteral("POST");

    auto *multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);

    for (const QPair<QString, QString> &field : fields) {
        QHttpPart part;
        part.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QStringLiteral("form-data; name=\"%1\"").arg(field.first));
        part.setBody(field.second.toUtf8());
        multiPart->append(part);
    }

    // filePath 为空表示只提交文本字段（例如网关 ASR 用 file_url 传音频）。
    if (!filePath.isEmpty()) {
        auto *file = new QFile(filePath);
        if (!file->open(QIODevice::ReadOnly)) {
            response.error =
                QStringLiteral("无法读取待上传文件：%1").arg(file->errorString());
            delete file;
            delete multiPart;
            return response;
        }

        QHttpPart filePart;
        filePart.setHeader(
            QNetworkRequest::ContentDispositionHeader,
            QStringLiteral("form-data; name=\"file\"; filename=\"%1\"")
                .arg(uploadFileName(filePath)));
        // QHttpPart 的 Content-Type 只接受 QByteArray；传 QString 会被 Qt
        // 忽略并打印 setHeader 警告，上传分片可能丢失 MIME 类型。
        filePart.setHeader(
            QNetworkRequest::ContentTypeHeader,
            fileMimeType.isEmpty() ? QByteArrayLiteral("application/octet-stream")
                                   : fileMimeType.toUtf8());
        filePart.setBodyDevice(file);
        file->setParent(multiPart); // 由 multipart 统一释放
        multiPart->append(filePart);
    }

    QNetworkRequest request(url);
    applyCommonHeaders(&request);
    if (!authorization.isEmpty()) {
        request.setRawHeader("Authorization", authorization);
    }
    QNetworkReply *reply = m_manager.post(request, multiPart);
    multiPart->setParent(reply); // 请求结束后释放文件与表单

    response = waitForReply(reply, url, QByteArrayLiteral("POST"), timeoutMs,
                            shouldAbort);
    return response;
}

namespace {

// 从 Content-Range（bytes 0-0/12345）或整个响应的 Content-Length 读取总字节数。
qint64 totalBytesFromReply(QNetworkReply *reply)
{
    const QByteArray range = reply->rawHeader("Content-Range");
    const int slash = range.lastIndexOf('/');
    if (slash >= 0) {
        return range.mid(slash + 1).toLongLong();
    }
    if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200) {
        return reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
    }
    return -1;
}

} // namespace

QHash<QString, qint64> HttpClient::probeContentLengths(const QStringList &urls,
                                                       int timeoutMs)
{
    QHash<QString, qint64> lengths;
    if (urls.isEmpty()) {
        return lengths;
    }

    QEventLoop loop;
    QTimer timer;
    QList<QNetworkReply *> replies;
    int pending = urls.size();
    bool timedOut = false;
    replies.reserve(urls.size());

    for (const QString &urlString : urls) {
        QNetworkRequest request{QUrl(urlString)};
        applyCommonHeaders(&request);
        // 只取第一个字节；拿到响应头后立即中断，避免探测变成完整下载。
        request.setRawHeader("Range", "bytes=0-0");
        QNetworkReply *reply = m_manager.get(request);
        replies.append(reply);
        auto captured = QSharedPointer<bool>::create(false);

        QObject::connect(
            reply, &QNetworkReply::metaDataChanged, &loop,
            [&lengths, reply, urlString, captured] {
                if (*captured) {
                    return;
                }
                const qint64 total = totalBytesFromReply(reply);
                if (total > 0) {
                    lengths.insert(urlString, total);
                }
                *captured = true;
                reply->abort();
            });
        QObject::connect(
            reply, &QNetworkReply::finished, &loop,
            [&lengths, &pending, &loop, &timedOut, reply, urlString, captured] {
                if (!*captured && !timedOut) {
                    const qint64 total = totalBytesFromReply(reply);
                    if (total > 0) {
                        lengths.insert(urlString, total);
                    }
                }
                if (--pending <= 0) {
                    loop.quit();
                }
            });
    }

    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, [&] {
        timedOut = true;
        loop.quit();
    });
    timer.start(timeoutMs);
    loop.exec();
    timer.stop();

    for (QNetworkReply *reply : replies) {
        if (reply->isRunning()) {
            reply->abort();
        }
        reply->deleteLater();
    }
    return lengths;
}

bool HttpClient::downloadToFile(const QUrl &url, const QString &targetPath,
                                QString *error, int timeoutMs,
                                const std::function<void(qint64, qint64)> &progress,
                                const std::function<bool()> &shouldAbort)
{
    const QFileInfo targetInfo(targetPath);
    if (!QDir().mkpath(targetInfo.absolutePath())) {
        if (error) {
            *error = QStringLiteral("无法创建目录：%1").arg(targetInfo.absolutePath());
        }
        return false;
    }

    QSaveFile file(targetPath);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) {
            *error = QStringLiteral("无法写入文件：%1").arg(file.errorString());
        }
        return false;
    }

    QNetworkRequest request(url);
    applyCommonHeaders(&request);

    QNetworkReply *reply = m_manager.get(request);
    QEventLoop loop;
    QTimer timer;
    QTimer abortTimer;
    bool timedOut = false;
    bool aborted = false;
    QByteArray responseHead;
    QString writeError;

    QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&] {
        const QByteArray chunk = reply->readAll();
        if (responseHead.size() < 400) {
            responseHead.append(chunk.left(400 - responseHead.size()));
        }
        if (file.write(chunk) != chunk.size()) {
            if (writeError.isEmpty()) {
                writeError = file.errorString();
            }
            reply->abort();
        }
    });
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    if (progress) {
        QObject::connect(reply, &QNetworkReply::downloadProgress, &loop,
                         [&progress](qint64 received, qint64 total) {
                             progress(received, total);
                         });
    }
    QObject::connect(&timer, &QTimer::timeout, &loop, [&] {
        timedOut = true;
        reply->abort();
    });
    if (shouldAbort) {
        abortTimer.setInterval(120);
        QObject::connect(&abortTimer, &QTimer::timeout, &loop, [&] {
            if (shouldAbort()) {
                aborted = true;
                reply->abort();
            }
        });
    }

    timer.setSingleShot(true);
    timer.start(timeoutMs);
    if (shouldAbort) {
        abortTimer.start();
    }
    if (!reply->isFinished()) {
        loop.exec();
    }
    timer.stop();
    abortTimer.stop();

    const QByteArray tail = reply->readAll();
    if (responseHead.size() < 400) {
        responseHead.append(tail.left(400 - responseHead.size()));
    }
    if (file.write(tail) != tail.size() && writeError.isEmpty()) {
        writeError = file.errorString();
    }

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    bool ok = !timedOut && !aborted && writeError.isEmpty()
        && reply->error() == QNetworkReply::NoError
        && status >= 200 && status < 300;
    // 错误信息要能直接展示在界面上，不能带出带签名的完整 URL。
    QString replyError;
    if (aborted) {
        replyError = QStringLiteral("下载已取消");
    } else if (timedOut) {
        replyError = QStringLiteral("下载超时");
    } else if (status == 403) {
        replyError = QStringLiteral("服务器拒绝访问（HTTP 403，链接可能已失效）");
    } else if (status == 404) {
        replyError = QStringLiteral("文件不存在（HTTP 404）");
    } else if (status >= 400) {
        replyError = QStringLiteral("服务器返回 HTTP %1").arg(status);
    } else {
        QString text = reply->errorString();
        // errorString 形如 "Error transferring <url> - <reason>"，去掉 URL。
        const int dash = text.lastIndexOf(QStringLiteral(" - "));
        if (dash >= 0) {
            text = text.mid(dash + 3);
        }
        replyError = text;
    }
    if (!writeError.isEmpty()) {
        replyError = QStringLiteral("写入下载文件失败：%1").arg(writeError);
        ok = false;
    }
    if (!ok) {
        QStringList parts;
        parts.append(QStringLiteral("GET"));
        const QString safeUrl = sanitizedUrl(url);
        if (!safeUrl.isEmpty()) {
            parts.append(safeUrl);
        }
        parts.append(status > 0 ? QStringLiteral("HTTP %1").arg(status)
                                : QStringLiteral("no-http-response"));
        const QString bodySnippet = sanitizedBodySnippet(responseHead);
        if (!bodySnippet.isEmpty()) {
            parts.append(QStringLiteral("body=%1").arg(bodySnippet));
        }
        replyError += QStringLiteral("（%1）").arg(parts.join(QStringLiteral(" · ")));
    }
    reply->deleteLater();

    if (!ok) {
        file.cancelWriting();
        if (error) {
            *error = QStringLiteral("下载失败：%1").arg(replyError);
        }
        return false;
    }
    if (!file.commit()) {
        if (error) {
            *error = QStringLiteral("保存下载文件失败：%1").arg(file.errorString());
        }
        return false;
    }
    return true;
}
