// 数字人口播剪映小助手客户端实现。
// 列表字段按接口要求序列化为 JSON 字符串，时间单位统一为微秒。

#include "DigitalCapCutClient.h"

#include "../api/HttpClient.h"
#include "../core/ServiceEndpoints.h"

#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace {

bool checkEnvelope(const HttpResponse &response, QJsonObject *json,
                   QString *error)
{
    if (!response.networkOk) {
        if (error) {
            *error = response.error.isEmpty() ? QStringLiteral("网络请求失败。")
                                              : response.error;
        }
        return false;
    }
    if (response.httpStatus != 200) {
        if (error) {
            *error = QStringLiteral("剪映小助手返回 HTTP %1。")
                         .arg(response.httpStatus);
        }
        return false;
    }
    if (response.json.isEmpty()) {
        if (error) {
            *error = QStringLiteral("剪映小助手返回了无法解析的响应。");
        }
        return false;
    }
    const int code = response.json.value(QStringLiteral("code")).toInt(-1);
    if (code != 0) {
        if (error) {
            const QString message =
                response.json.value(QStringLiteral("message")).toString();
            *error = message.isEmpty()
                ? QStringLiteral("剪映小助手返回错误码 %1。").arg(code)
                : message;
        }
        return false;
    }
    if (json) {
        *json = response.json;
    }
    return true;
}

} // namespace

namespace Digital {

CapCutClient::CapCutClient(HttpClient *http)
    : m_http(http)
    , m_base(http)
{
}

bool CapCutClient::uploadFile(const QString &filePath, const QString &apiKey,
                              QString *url, QString *error)
{
    return m_base.uploadFile(filePath, apiKey, url, error);
}

bool CapCutClient::createDraft(int width, int height, QString *draftUrl,
                               QString *draftId, QString *error)
{
    CapCutDraftInfo info;
    if (!m_base.createDraft(width, height, &info, error)) {
        return false;
    }
    if (draftUrl) {
        *draftUrl = info.draftUrl;
    }
    if (draftId) {
        *draftId = info.draftId;
    }
    return true;
}

bool CapCutClient::addVideo(const QString &draftUrl, const QString &videoUrl,
                            qint64 startUs, qint64 endUs, double volume,
                            QString *error)
{
    if (!m_http) {
        if (error) {
            *error = QStringLiteral("剪映小助手客户端未初始化。");
        }
        return false;
    }
    if (draftUrl.trimmed().isEmpty() || videoUrl.trimmed().isEmpty()
        || endUs <= startUs) {
        if (error) {
            *error = QStringLiteral("数字人视频轨参数无效。");
        }
        return false;
    }

    QJsonObject item;
    item.insert(QStringLiteral("video_url"), videoUrl);
    item.insert(QStringLiteral("start"), startUs);
    item.insert(QStringLiteral("end"), endUs);
    item.insert(QStringLiteral("volume"), qBound(0.0, volume, 10.0));
    QJsonArray videos;
    videos.append(item);

    QJsonObject payload;
    payload.insert(QStringLiteral("draft_url"), draftUrl);
    payload.insert(QStringLiteral("video_infos"),
                   QString::fromUtf8(
                       QJsonDocument(videos).toJson(QJsonDocument::Compact)));
    payload.insert(QStringLiteral("scale_x"), 1.0);
    payload.insert(QStringLiteral("scale_y"), 1.0);
    payload.insert(QStringLiteral("transform_x"), 0);
    payload.insert(QStringLiteral("transform_y"), 0);

    const HttpResponse response = m_http->postJson(
        ServiceEndpoints::capCutMateUrl(QStringLiteral("add_videos")), payload,
        QByteArray(), 120000);
    return checkEnvelope(response, nullptr, error);
}

bool CapCutClient::addCaptions(const QString &draftUrl,
                               const QVector<CaptionCue> &captions,
                               const CaptionStyle &style, QString *error)
{
    if (!m_http) {
        if (error) {
            *error = QStringLiteral("剪映小助手客户端未初始化。");
        }
        return false;
    }
    if (captions.isEmpty()) {
        return true;
    }

    QJsonArray items;
    for (const CaptionCue &caption : captions) {
        if (caption.endUs <= caption.startUs
            || caption.text.trimmed().isEmpty()) {
            continue;
        }
        QJsonObject item;
        item.insert(QStringLiteral("start"), caption.startUs);
        item.insert(QStringLiteral("end"), caption.endUs);
        item.insert(QStringLiteral("text"), caption.text);
        if (!caption.keyword.trimmed().isEmpty()) {
            item.insert(QStringLiteral("keyword"), caption.keyword);
            if (!caption.keywordColor.isEmpty()) {
                item.insert(QStringLiteral("keyword_color"),
                            caption.keywordColor);
            }
            if (!caption.keywordBorderColor.isEmpty()) {
                item.insert(QStringLiteral("keyword_border_color"),
                            caption.keywordBorderColor);
            }
            if (!caption.keywordFont.isEmpty()) {
                item.insert(QStringLiteral("keyword_font"),
                            caption.keywordFont);
            }
            if (caption.keywordFontSize > 0) {
                item.insert(QStringLiteral("keyword_font_size"),
                            caption.keywordFontSize);
            }
            item.insert(QStringLiteral("keyword_has_shadow"), style.hasShadow);
        }
        if (caption.fontSize > 0) {
            item.insert(QStringLiteral("font_size"), caption.fontSize);
        }
        if (!caption.inAnimation.isEmpty()) {
            item.insert(QStringLiteral("in_animation"), caption.inAnimation);
            if (caption.inAnimationDurationUs > 0) {
                item.insert(QStringLiteral("in_animation_duration"),
                            caption.inAnimationDurationUs);
            }
        }
        items.append(item);
    }
    if (items.isEmpty()) {
        return true;
    }

    QJsonObject shadow;
    shadow.insert(QStringLiteral("shadow_alpha"),
                  qBound(0.0, style.shadowAlpha, 1.0));
    shadow.insert(QStringLiteral("shadow_color"), QStringLiteral("#000000"));
    shadow.insert(QStringLiteral("shadow_diffuse"),
                  qBound(0.0, style.shadowDiffuse, 100.0));
    shadow.insert(QStringLiteral("shadow_distance"),
                  qBound(0.0, style.shadowDistance, 100.0));
    shadow.insert(QStringLiteral("shadow_angle"),
                  qBound(-180.0, style.shadowAngle, 180.0));

    QJsonObject payload;
    payload.insert(QStringLiteral("draft_url"), draftUrl);
    payload.insert(QStringLiteral("captions"),
                   QString::fromUtf8(
                       QJsonDocument(items).toJson(QJsonDocument::Compact)));
    payload.insert(QStringLiteral("text_color"), style.textColor);
    if (!style.borderColor.isEmpty()) {
        payload.insert(QStringLiteral("border_color"), style.borderColor);
        payload.insert(QStringLiteral("border_alpha"), style.borderAlpha);
        payload.insert(QStringLiteral("border_width"), style.borderWidth);
    }
    payload.insert(QStringLiteral("alignment"), style.alignment);
    payload.insert(QStringLiteral("alpha"), 1.0);
    if (!style.font.isEmpty()) {
        payload.insert(QStringLiteral("font"), style.font);
    }
    payload.insert(QStringLiteral("font_size"), qMax(1, style.fontSize));
    payload.insert(QStringLiteral("line_max_width"),
                   qBound(0.05, style.lineMaxWidth, 1.0));
    payload.insert(QStringLiteral("transform_x"), style.transformX);
    payload.insert(QStringLiteral("transform_y"), style.transformY);
    payload.insert(QStringLiteral("has_shadow"), style.hasShadow);
    payload.insert(QStringLiteral("shadow_info"), shadow);

    const HttpResponse response = m_http->postJson(
        ServiceEndpoints::capCutMateUrl(QStringLiteral("add_captions")),
        payload, QByteArray(), 120000);
    const bool ok = checkEnvelope(response, nullptr, error);
    if (!ok) {
        qWarning() << "digital add_captions failed; captions:" << items.size()
                   << "httpStatus:" << response.httpStatus
                   << "message:" << (error ? *error : QString());
    }
    return ok;
}

bool CapCutClient::addAudios(const QString &draftUrl,
                             const QVector<CapCutAudioInfo> &audios,
                             QString *error)
{
    return m_base.addAudios(draftUrl, audios, error);
}

bool CapCutClient::genVideo(const QString &draftUrl, const QString &apiKey,
                            QString *error)
{
    return m_base.genVideo(draftUrl, apiKey, error);
}

bool CapCutClient::genVideoStatus(const QString &draftUrl,
                                  CapCutVideoStatus *status, QString *error)
{
    return m_base.genVideoStatus(draftUrl, status, error);
}

bool CapCutClient::downloadDraft(const QString &draftId,
                                 const QString &draftTitle,
                                 const QString &targetRoot,
                                 QString *localPath, QString *error)
{
    return m_base.downloadDraft(draftId, draftTitle, targetRoot, localPath,
                                error);
}

} // namespace Digital
