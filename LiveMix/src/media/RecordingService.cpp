#include "RecordingService.h"

#include "../core/AppConfig.h"
#include "../core/MediaUtils.h"
#include "../data/MediaRepository.h"
#include "../services/TelemetryService.h"
#include "FfmpegLocator.h"
#include "MediaProbe.h"

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

constexpr qint64 kStderrTailLimit = 16 * 1024;
constexpr int kProbeTimeoutMs = 8000;
constexpr int kDownloadIdleTimeoutMs = 60000;
constexpr int kProbeSniffBytes = 8192;
constexpr int kProgressIntervalMs = 100;
// 抖音直播间页面约 1.3 MB，留足余量；解析超时略大于页面拉取时间。
constexpr int kDouyinPageTimeoutMs = 25000;
constexpr int kDouyinProbeTimeoutMs = 8000;
constexpr int kDouyinPageLimitBytes = 16 * 1024 * 1024;
// 视频号直播信息接口返回体很小，超时与流探测沿用抖音的节奏。
constexpr int kWechatChannelsInfoTimeoutMs = 20000;
constexpr int kWechatChannelsProbeTimeoutMs = 8000;
constexpr int kWechatChannelsBodyLimitBytes = 2 * 1024 * 1024;
// 快手直播间页面约 100 KB（服务端渲染），留足余量；解析节奏沿用抖音。
constexpr int kKuaishouPageTimeoutMs = 25000;
constexpr int kKuaishouProbeTimeoutMs = 8000;
constexpr int kKuaishouPageLimitBytes = 16 * 1024 * 1024;
// 快手风控限流时仍返回 HTTP 200 错误页（errorType.type=2「请求过快」），
// 短暂退避后重新拉取页面通常可恢复。
constexpr int kKuaishouPageMaxRetries = 3;
constexpr int kKuaishouPageRetryDelayMs = 1200;
// B站直播接口返回体较小（播放地址约 20 KB），超时与流探测沿用视频号节奏。
constexpr int kBilibiliApiTimeoutMs = 20000;
constexpr int kBilibiliProbeTimeoutMs = 8000;
constexpr int kBilibiliBodyLimitBytes = 2 * 1024 * 1024;

enum class OnlineLinkKind {
    DirectFile, // 渐进式 mp4/mov，直接下载原文件
    Stream,     // HLS/直播/未知，交给 ffmpeg
};

QString lastErrorLine(const QString &text)
{
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (int i = lines.size() - 1; i >= 0; --i) {
        const QString line = lines[i].trimmed();
        if (line.isEmpty()) {
            continue;
        }
        return line.size() > 400 ? line.left(400) + QStringLiteral("…") : line;
    }
    return QString();
}

bool urlLooksLikeMp4File(const QString &uri)
{
    const QString suffix = QFileInfo(QUrl(uri).path()).suffix().toLower();
    return suffix == QLatin1String("mp4") || suffix == QLatin1String("m4v")
        || suffix == QLatin1String("mov");
}

bool looksLikeHlsPlaylist(const QByteArray &head, const QString &contentType)
{
    const QString type = contentType.toLower();
    if (type.contains(QLatin1String("mpegurl")) || type.contains(QLatin1String("m3u8"))) {
        return true;
    }

    QByteArray body = head;
    if (body.startsWith("\xEF\xBB\xBF")) {
        body.remove(0, 3);
    }
    return body.trimmed().startsWith("#EXTM3U");
}

OnlineLinkKind classifyOnlineLink(const QByteArray &head, const QString &contentType)
{
    const QString type = contentType.toLower();
    if (looksLikeHlsPlaylist(head, contentType)) {
        return OnlineLinkKind::Stream;
    }

    if (type.startsWith(QLatin1String("video/mp4"))
        || type.startsWith(QLatin1String("video/quicktime"))
        || type.startsWith(QLatin1String("application/mp4"))
        || type.startsWith(QLatin1String("video/x-m4v"))) {
        return OnlineLinkKind::DirectFile;
    }

    // 部分对象存储返回 application/octet-stream，按 MP4 box 头兜底识别。
    if (head.size() >= 12 && head.mid(4, 4) == QByteArrayLiteral("ftyp")) {
        return OnlineLinkKind::DirectFile;
    }
    return OnlineLinkKind::Stream;
}

QString browserUserAgent()
{
    return QStringLiteral(
        "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 "
        "(KHTML, like Gecko) Chrome/141.0.0.0 Safari/537.36");
}

bool isDouyinLiveRoomUrl(const QUrl &url)
{
    return url.host().compare(QLatin1String("live.douyin.com"), Qt::CaseInsensitive) == 0;
}

// 直播间短链（v.douyin.com）会跳转到 live.douyin.com 房间页，一并支持。
bool isDouyinShareUrl(const QUrl &url)
{
    if (isDouyinLiveRoomUrl(url)) {
        return true;
    }
    return url.host().compare(QLatin1String("v.douyin.com"), Qt::CaseInsensitive) == 0;
}

QString douyinRoomIdFromUrl(const QUrl &url)
{
    static const QRegularExpression pattern(QStringLiteral("^/(\\d+)"));
    const QRegularExpressionMatch match = pattern.match(url.path());
    return match.hasMatch() ? match.captured(1) : QString();
}

QString douyinDecodeUrl(QString url)
{
    url.replace(QStringLiteral("\\u0026"), QStringLiteral("&"));
    url.replace(QStringLiteral("\\u002F"), QStringLiteral("/"));
    url.replace(QStringLiteral("\\u003D"), QStringLiteral("="));
    url.replace(QStringLiteral("\\/"), QStringLiteral("/"));
    return url;
}

// 页面把内嵌 JSON 的引号转义成 \"，先还原才能按字段解析。
QString douyinNormalizedHtml(const QByteArray &body)
{
    QString html = QString::fromUtf8(body);
    html.replace(QStringLiteral("\\\""), QStringLiteral("\""));
    return html;
}

// start 指向 '{'，返回配对 '}' 为止的完整对象文本。
QString jsonObjectAt(const QString &text, int start)
{
    int depth = 0;
    bool inString = false;
    for (int i = start; i < text.size(); ++i) {
        const QChar ch = text.at(i);
        if (inString) {
            if (ch == QLatin1Char('\\')) {
                ++i;
            } else if (ch == QLatin1Char('"')) {
                inString = false;
            }
            continue;
        }
        if (ch == QLatin1Char('"')) {
            inString = true;
        } else if (ch == QLatin1Char('{')) {
            ++depth;
        } else if (ch == QLatin1Char('}') && --depth == 0) {
            return text.mid(start, i - start + 1);
        }
    }
    return QString();
}

QString douyinQualityUrl(const QJsonObject &urls)
{
    // 与录制脚本保持一致的优先级：高清优先，其次最高清 / 标清。
    static const QStringList preferred = {
        QStringLiteral("HD1"), QStringLiteral("FULL_HD1"),
        QStringLiteral("SD1"), QStringLiteral("SD2"),
    };
    for (const QString &quality : preferred) {
        const QString url = urls.value(quality).toString();
        if (url.startsWith(QLatin1String("http"), Qt::CaseInsensitive)) {
            return url;
        }
    }
    // 清晰度键可能随页面版本变化，兜底取第一个可用地址。
    for (auto it = urls.constBegin(); it != urls.constEnd(); ++it) {
        const QString url = it.value().toString();
        if (url.startsWith(QLatin1String("http"), Qt::CaseInsensitive)) {
            return url;
        }
    }
    return QString();
}

QString douyinPullUrlMap(const QString &html, const QString &key)
{
    const QString needle = QLatin1Char('"') + key + QLatin1String("\":");
    int from = 0;
    while (true) {
        const int keyPos = html.indexOf(needle, from);
        if (keyPos < 0) {
            return QString();
        }
        from = keyPos + needle.size();

        int bracePos = from;
        while (bracePos < html.size() && html.at(bracePos).isSpace()) {
            ++bracePos;
        }
        if (bracePos >= html.size() || html.at(bracePos) != QLatin1Char('{')) {
            continue;
        }

        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(
            jsonObjectAt(html, bracePos).toUtf8(), &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            continue;
        }
        const QString url = douyinQualityUrl(document.object());
        if (!url.isEmpty()) {
            return url;
        }
    }
}

struct DouyinStream
{
    QString uri;
    QString kind; // flv / hls
};

DouyinStream douyinStreamFromHtml(const QByteArray &body)
{
    DouyinStream stream;
    const QString html = douyinNormalizedHtml(body);
    if (html.isEmpty()) {
        return stream;
    }

    // 优先 FLV：长连接更适合长时间录制。
    stream.uri = douyinPullUrlMap(html, QStringLiteral("flv_pull_url"));
    if (!stream.uri.isEmpty()) {
        stream.kind = QStringLiteral("flv");
        return stream;
    }

    stream.uri = douyinPullUrlMap(html, QStringLiteral("hls_pull_url_map"));
    if (!stream.uri.isEmpty()) {
        stream.kind = QStringLiteral("hls");
        return stream;
    }

    static const QRegularExpression hlsStringPattern(
        QStringLiteral("\"hls_pull_url\"\\s*:\\s*\"([^\"]+)\""));
    const QRegularExpressionMatch hlsStringMatch = hlsStringPattern.match(html);
    if (hlsStringMatch.hasMatch()) {
        stream.uri = douyinDecodeUrl(hlsStringMatch.captured(1));
        stream.kind = QStringLiteral("hls");
        return stream;
    }

    // 最后兜底：页面任意位置的 m3u8 地址。
    static const QRegularExpression m3u8Pattern(
        QStringLiteral("https?://[^\"]*\\.m3u8[^\"]*"));
    const QRegularExpressionMatch m3u8Match = m3u8Pattern.match(html);
    if (m3u8Match.hasMatch()) {
        stream.uri = douyinDecodeUrl(m3u8Match.captured(0));
        stream.kind = QStringLiteral("hls");
    }
    return stream;
}

QString wechatChannelsApiUrl()
{
    return QStringLiteral(
        "https://channels.weixin.qq.com/finder-preview/api/live/get_live_info");
}

// 视频号直播分享链接形如：
// https://channels.weixin.qq.com/finder-preview/pages/live?eid=<exportId>
// 部分入口使用 ?id=<shortUri>，页面路径也可能是 /web/pages/live。
bool isWechatChannelsLiveUrl(const QUrl &url)
{
    if (url.host().compare(QLatin1String("channels.weixin.qq.com"),
                           Qt::CaseInsensitive) != 0) {
        return false;
    }
    const QString path = url.path();
    return path.endsWith(QLatin1String("/pages/live"), Qt::CaseInsensitive)
        || path.contains(QLatin1String("/pages/live/"), Qt::CaseInsensitive);
}

bool wechatChannelsIdsFromUrl(const QUrl &url, QString *exportId, QString *shortUri)
{
    const QUrlQuery query(url);
    const QString eid =
        query.queryItemValue(QStringLiteral("eid"), QUrl::FullyDecoded).trimmed();
    const QString id =
        query.queryItemValue(QStringLiteral("id"), QUrl::FullyDecoded).trimmed();
    if (exportId) {
        *exportId = eid;
    }
    if (shortUri) {
        *shortUri = id;
    }
    return !eid.isEmpty() || !id.isEmpty();
}

// 接口下发的 CDN 地址是 http://，页面会统一升级到 https://，这里保持一致。
QString preferHttpsStreamUrl(const QString &url)
{
    QString result = url.trimmed();
    if (result.startsWith(QLatin1String("http://"), Qt::CaseInsensitive)) {
        result.replace(0, 7, QStringLiteral("https://"));
    }
    return result;
}

struct WechatChannelsStream
{
    QString uri;
    QString kind; // flv / hls
    QString authorName;
    bool open = false;
    bool ended = false;
    bool noPermission = false;
    QString noPermissionWording;
};

WechatChannelsStream wechatChannelsStreamFromInfo(const QJsonObject &liveInfo)
{
    WechatChannelsStream stream;
    stream.authorName =
        liveInfo.value(QStringLiteral("authorInfo"))
            .toObject()
            .value(QStringLiteral("nickname"))
            .toString()
            .trimmed();
    stream.noPermission =
        liveInfo.value(QStringLiteral("noPermission")).toBool();
    stream.noPermissionWording =
        liveInfo.value(QStringLiteral("noPermissionWording")).toString().trimmed();

    // MM_FINDER_LIVE_STATUS：1 = 直播中，2 = 已结束。
    const int liveStatus = liveInfo.value(QStringLiteral("liveStatus")).toInt();
    stream.open = liveStatus == 1;
    stream.ended = liveStatus == 2;

    // 优先 FLV：长连接更适合长时间录制；HLS 作为回退。
    const QString flv =
        liveInfo.value(QStringLiteral("flvStreamInfo"))
            .toObject()
            .value(QStringLiteral("liveCdnUrl"))
            .toString();
    if (!flv.trimmed().isEmpty()) {
        stream.uri = preferHttpsStreamUrl(flv);
        stream.kind = QStringLiteral("flv");
        return stream;
    }

    const QString hls =
        liveInfo.value(QStringLiteral("hlsStreamInfo"))
            .toObject()
            .value(QStringLiteral("liveCdnUrl"))
            .toString();
    if (!hls.trimmed().isEmpty()) {
        stream.uri = preferHttpsStreamUrl(hls);
        stream.kind = QStringLiteral("hls");
    }
    return stream;
}

bool isKuaishouLiveHost(const QUrl &url)
{
    return url.host().compare(QLatin1String("live.kuaishou.com"),
                              Qt::CaseInsensitive) == 0;
}

// 快手直播间地址形如 https://live.kuaishou.com/u/<账号>；
// 分享短链（v.kuaishou.com）会跳转到直播间页面，一并支持。
QString kuaishouUserIdFromUrl(const QUrl &url)
{
    static const QRegularExpression pattern(QStringLiteral("^/u/([^/]+)"));
    const QRegularExpressionMatch match = pattern.match(url.path());
    return match.hasMatch() ? match.captured(1).trimmed() : QString();
}

bool isKuaishouLiveUrl(const QUrl &url)
{
    return isKuaishouLiveHost(url) && !kuaishouUserIdFromUrl(url).isEmpty();
}

bool isKuaishouShareUrl(const QUrl &url)
{
    if (isKuaishouLiveHost(url)) {
        return true;
    }
    return url.host().compare(QLatin1String("v.kuaishou.com"),
                              Qt::CaseInsensitive) == 0;
}

// 页面内嵌的 __INITIAL_STATE__ 含 undefined / 单引号等 JS 字面量，
// 无法整体按 JSON 解析；这里只截取指定 key 对应的对象文本再解析。
QString jsonObjectAtKey(const QString &text, const QString &key, int from = 0,
                        int *keyPosOut = nullptr)
{
    const QString needle = QLatin1Char('"') + key + QLatin1String("\":");
    int searchFrom = from;
    while (true) {
        const int keyPos = text.indexOf(needle, searchFrom);
        if (keyPos < 0) {
            return QString();
        }
        searchFrom = keyPos + needle.size();

        int bracePos = searchFrom;
        while (bracePos < text.size() && text.at(bracePos).isSpace()) {
            ++bracePos;
        }
        if (bracePos >= text.size() || text.at(bracePos) != QLatin1Char('{')) {
            continue;
        }
        const QString objectText = jsonObjectAt(text, bracePos);
        if (!objectText.isEmpty()) {
            if (keyPosOut) {
                *keyPosOut = keyPos;
            }
            return objectText;
        }
    }
}

QString kuaishouFlvUrl(const QJsonObject &quality)
{
    // 部分页面版本会直接下发 flvPlayUrl / playUrl。
    static const QStringList directKeys = {
        QStringLiteral("flvPlayUrl"),
        QStringLiteral("playUrl"),
    };
    for (const QString &key : directKeys) {
        const QString url = quality.value(key).toString().trimmed();
        if (url.startsWith(QLatin1String("http"), Qt::CaseInsensitive)) {
            return url;
        }
    }

    const QJsonArray reps = quality.value(QStringLiteral("adaptationSet"))
                                .toObject()
                                .value(QStringLiteral("representation"))
                                .toArray();
    QString bestUrl;
    int bestBitrate = -1;
    bool bestHidden = true;
    for (const QJsonValue &value : reps) {
        const QJsonObject rep = value.toObject();
        const QString url = rep.value(QStringLiteral("url")).toString().trimmed();
        if (!url.startsWith(QLatin1String("http"), Qt::CaseInsensitive)) {
            continue;
        }
        const bool hidden = rep.value(QStringLiteral("hidden")).toBool();
        const int bitrate = rep.value(QStringLiteral("bitrate")).toInt();
        // 优先非隐藏清晰度，再按码率选最高清。
        const bool better = bestUrl.isEmpty()
            || (bestHidden && !hidden)
            || (bestHidden == hidden && bitrate > bestBitrate);
        if (better) {
            bestUrl = url;
            bestBitrate = bitrate;
            bestHidden = hidden;
        }
    }
    return bestUrl;
}

QString httpsStreamUrlOrEmpty(const QString &value)
{
    const QString trimmed = value.trimmed();
    return trimmed.startsWith(QLatin1String("http"), Qt::CaseInsensitive)
        ? preferHttpsStreamUrl(trimmed)
        : QString();
}

struct KuaishouStream
{
    QString uri;
    QString kind; // flv / hls
    QString authorName;
    bool live = false;
    bool knownLiveState = false;
    int errorType = 0;
    QString errorTitle;

    bool rateLimited() const
    {
        return errorType == 2
            || errorTitle.contains(QStringLiteral("请求过快"));
    }
};

KuaishouStream kuaishouStreamFromHtml(const QByteArray &body)
{
    KuaishouStream stream;
    const QString html = QString::fromUtf8(body);
    if (html.isEmpty()) {
        return stream;
    }

    const QString livingNeedle = QStringLiteral("\"isLiving\":");
    const int livingPos = html.indexOf(livingNeedle);
    if (livingPos >= 0) {
        int valuePos = livingPos + livingNeedle.size();
        while (valuePos < html.size() && html.at(valuePos).isSpace()) {
            ++valuePos;
        }
        if (html.mid(valuePos, 4) == QLatin1String("true")) {
            stream.live = true;
            stream.knownLiveState = true;
        } else if (html.mid(valuePos, 5) == QLatin1String("false")) {
            stream.knownLiveState = true;
        }
    }

    int liveKeyPos = -1;
    const QString liveText =
        jsonObjectAtKey(html, QStringLiteral("liveStream"), 0, &liveKeyPos);

    // 页面异常时 playList 项会带 errorType（例如 type=2 请求过快、type=22 链接不存在）。
    const QString errorText = jsonObjectAtKey(
        html, QStringLiteral("errorType"), liveKeyPos > 0 ? liveKeyPos : 0);
    if (!errorText.isEmpty()) {
        QJsonParseError errorParseError;
        const QJsonDocument errorDocument =
            QJsonDocument::fromJson(errorText.toUtf8(), &errorParseError);
        if (errorParseError.error == QJsonParseError::NoError
            && errorDocument.isObject()) {
            const QJsonObject errorObject = errorDocument.object();
            stream.errorType = errorObject.value(QStringLiteral("type")).toInt();
            stream.errorTitle =
                errorObject.value(QStringLiteral("title")).toString().trimmed();
        }
    }

    if (liveText.isEmpty()) {
        return stream;
    }

    QJsonParseError parseError;
    const QJsonDocument document =
        QJsonDocument::fromJson(liveText.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return stream;
    }
    const QJsonObject liveStream = document.object();

    const QString authorText =
        jsonObjectAtKey(html, QStringLiteral("author"), liveKeyPos);
    if (!authorText.isEmpty()) {
        QJsonParseError authorParseError;
        const QJsonDocument authorDocument =
            QJsonDocument::fromJson(authorText.toUtf8(), &authorParseError);
        if (authorParseError.error == QJsonParseError::NoError
            && authorDocument.isObject()) {
            stream.authorName = authorDocument.object()
                                    .value(QStringLiteral("name"))
                                    .toString()
                                    .trimmed();
        }
    }

    const QJsonObject playUrls =
        liveStream.value(QStringLiteral("playUrls")).toObject();
    const QJsonObject h264 = playUrls.value(QStringLiteral("h264")).toObject();

    // 优先 FLV：长连接更适合长时间录制；HLS 作为回退。
    const QString flv = kuaishouFlvUrl(h264);
    if (!flv.isEmpty()) {
        stream.uri = preferHttpsStreamUrl(flv);
        stream.kind = QStringLiteral("flv");
        return stream;
    }

    QString url = httpsStreamUrlOrEmpty(
        h264.value(QStringLiteral("hlsPlayUrl")).toString());
    if (url.isEmpty()) {
        url = httpsStreamUrlOrEmpty(
            liveStream.value(QStringLiteral("hlsPlayUrl")).toString());
    }
    if (!url.isEmpty()) {
        stream.uri = url;
        stream.kind = QStringLiteral("hls");
        return stream;
    }

    // 没有 h264 时退而使用 hevc FLV。
    const QString hevcFlv = kuaishouFlvUrl(playUrls.value(QStringLiteral("hevc")).toObject());
    if (!hevcFlv.isEmpty()) {
        stream.uri = preferHttpsStreamUrl(hevcFlv);
        stream.kind = QStringLiteral("flv");
    }
    return stream;
}

bool isBilibiliLiveHost(const QUrl &url)
{
    return url.host().compare(QLatin1String("live.bilibili.com"),
                              Qt::CaseInsensitive) == 0;
}

// B站直播间地址形如 https://live.bilibili.com/<房间号>，
// 也兼容 /h5/<房间号> 与 /blanc/<房间号> 两种页面路径。
QString bilibiliRoomIdFromUrl(const QUrl &url)
{
    static const QRegularExpression pattern(
        QStringLiteral("^/(?:h5/|blanc/)?(\\d+)(?:/|$)"));
    const QRegularExpressionMatch match = pattern.match(url.path());
    return match.hasMatch() ? match.captured(1) : QString();
}

bool isBilibiliLiveUrl(const QUrl &url)
{
    return isBilibiliLiveHost(url) && !bilibiliRoomIdFromUrl(url).isEmpty();
}

// b23.tv 短链会跳转到直播间页面，一并支持。
bool isBilibiliShareUrl(const QUrl &url)
{
    if (isBilibiliLiveHost(url)) {
        return true;
    }
    return url.host().compare(QLatin1String("b23.tv"), Qt::CaseInsensitive) == 0;
}

QString bilibiliRoomInfoUrl(const QString &roomId)
{
    return QStringLiteral("https://api.live.bilibili.com/room/v1/Room/get_info"
                          "?room_id=%1")
        .arg(roomId);
}

QString bilibiliPlayInfoUrl(const QString &roomId)
{
    return QStringLiteral(
               "https://api.live.bilibili.com/xlive/web-room/v2/index/getRoomPlayInfo"
               "?room_id=%1&protocol=0,1&format=0,1,2&codec=0,1&qn=10000"
               "&platform=web&ptype=8&dolby=5&panorama=1")
        .arg(roomId);
}

QJsonObject bilibiliCodecObject(const QJsonArray &streams, const QString &protocol,
                                const QString &format, const QString &codec)
{
    for (const QJsonValue &streamValue : streams) {
        const QJsonObject stream = streamValue.toObject();
        if (stream.value(QStringLiteral("protocol_name")).toString() != protocol) {
            continue;
        }
        const QJsonArray formats = stream.value(QStringLiteral("format")).toArray();
        for (const QJsonValue &formatValue : formats) {
            const QJsonObject formatObject = formatValue.toObject();
            if (formatObject.value(QStringLiteral("format_name")).toString() != format) {
                continue;
            }
            const QJsonArray codecs = formatObject.value(QStringLiteral("codec")).toArray();
            for (const QJsonValue &codecValue : codecs) {
                const QJsonObject codecObject = codecValue.toObject();
                if (codecObject.value(QStringLiteral("codec_name")).toString() == codec) {
                    return codecObject;
                }
            }
        }
    }
    return QJsonObject();
}

// 完整播放地址由 host + base_url + extra 拼接而成；
// base_url 通常以 '?' 结尾，extra 是不带前导 '?' 的签名参数串。
QString bilibiliStreamUrl(const QJsonObject &codec)
{
    const QString baseUrl = codec.value(QStringLiteral("base_url")).toString().trimmed();
    const QJsonArray urlInfos = codec.value(QStringLiteral("url_info")).toArray();
    for (const QJsonValue &infoValue : urlInfos) {
        const QJsonObject info = infoValue.toObject();
        QString host = info.value(QStringLiteral("host")).toString().trimmed();
        const QString extra = info.value(QStringLiteral("extra")).toString().trimmed();
        if (host.isEmpty()) {
            continue;
        }
        if (host.startsWith(QLatin1String("//"))) {
            host.prepend(QStringLiteral("https:"));
        }

        QString url;
        if (baseUrl.startsWith(QLatin1String("http"), Qt::CaseInsensitive)) {
            url = baseUrl;
        } else if (baseUrl.startsWith(QLatin1Char('/'))) {
            url = host + baseUrl;
        } else if (!baseUrl.isEmpty()) {
            url = host + QLatin1Char('/') + baseUrl;
        } else {
            url = host;
        }
        if (!extra.isEmpty()) {
            if (url.endsWith(QLatin1Char('?')) || url.endsWith(QLatin1Char('&'))) {
                url += extra;
            } else if (url.contains(QLatin1Char('?'))) {
                url += QLatin1Char('&') + extra;
            } else {
                url += QLatin1Char('?') + extra;
            }
        }
        if (url.startsWith(QLatin1String("http"), Qt::CaseInsensitive)) {
            return url;
        }
    }
    return QString();
}

struct BilibiliStream
{
    QString uri;
    QString kind; // flv / hls
};

BilibiliStream bilibiliStreamFromPlayInfo(const QJsonObject &data)
{
    BilibiliStream stream;
    const QJsonObject playurl =
        data.value(QStringLiteral("playurl_info"))
            .toObject()
            .value(QStringLiteral("playurl"))
            .toObject();
    const QJsonArray streams = playurl.value(QStringLiteral("stream")).toArray();
    if (streams.isEmpty()) {
        return stream;
    }

    struct Candidate
    {
        const char *protocol;
        const char *format;
        const char *codec;
        const char *kind;
    };
    // 优先 H.264 FLV：长连接更适合长时间录制；其次 MPEG-TS 的 HLS，最后兜底其它编码。
    static const Candidate candidates[] = {
        {"http_stream", "flv", "avc", "flv"},
        {"http_hls", "ts", "avc", "hls"},
        {"http_stream", "flv", "hevc", "flv"},
        {"http_hls", "ts", "hevc", "hls"},
        {"http_hls", "fmp4", "avc", "hls"},
    };
    for (const Candidate &candidate : candidates) {
        const QJsonObject codec = bilibiliCodecObject(
            streams, QString::fromLatin1(candidate.protocol),
            QString::fromLatin1(candidate.format),
            QString::fromLatin1(candidate.codec));
        if (codec.isEmpty()) {
            continue;
        }
        const QString url = bilibiliStreamUrl(codec);
        if (!url.isEmpty()) {
            stream.uri = url;
            stream.kind = QString::fromLatin1(candidate.kind);
            return stream;
        }
    }
    return stream;
}

QString downloadFileName(const QString &uri)
{
    const QFileInfo urlInfo(QUrl(uri).path());
    QString base = urlInfo.completeBaseName();
    QString suffix = urlInfo.suffix().toLower();
    if (base.isEmpty()) {
        base = QStringLiteral("source");
    }
    if (suffix != QLatin1String("mp4") && suffix != QLatin1String("m4v")
        && suffix != QLatin1String("mov")) {
        suffix = QStringLiteral("mp4");
    }
    return MediaUtils::sanitizeFileComponent(base, 80) + QLatin1Char('.') + suffix;
}

bool prepareOutputDirectory(const QString &rootPath, const QString &title,
                            QString *outputDir, QString *error)
{
    if (!QDir().mkpath(rootPath)) {
        if (error) {
            *error = QStringLiteral("无法创建录制目录：%1").arg(rootPath);
        }
        return false;
    }

    const QString stamp =
        QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    const QString folderBase =
        stamp + QLatin1Char('-') + MediaUtils::sanitizeFileComponent(title);
    QString path = QDir(rootPath).filePath(folderBase);
    for (int suffix = 2; QFileInfo::exists(path) && suffix < 1000; ++suffix) {
        path = QDir(rootPath).filePath(folderBase + QLatin1Char('-')
                                       + QString::number(suffix));
    }
    if (!QDir().mkpath(path)) {
        if (error) {
            *error = QStringLiteral("无法创建录制目录：%1").arg(path);
        }
        return false;
    }
    if (outputDir) {
        *outputDir = path;
    }
    return true;
}

struct AudioProbeInfo
{
    bool hasAudio = false;
    QString codec;
};

AudioProbeInfo audioInfoFromProbe(const ProbeInfo &probe)
{
    AudioProbeInfo info;
    QJsonParseError parseError;
    const QJsonDocument document =
        QJsonDocument::fromJson(probe.json.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return info;
    }

    const QJsonArray streams =
        document.object().value(QStringLiteral("streams")).toArray();
    for (const QJsonValue &value : streams) {
        const QJsonObject stream = value.toObject();
        if (stream.value(QStringLiteral("codec_type")).toString()
            != QLatin1String("audio")) {
            continue;
        }
        info.hasAudio = true;
        info.codec =
            stream.value(QStringLiteral("codec_name")).toString().toLower();
        break;
    }
    return info;
}

QString downloadErrorText(int status, const QString &networkError)
{
    if (status == 403) {
        return QStringLiteral("服务器拒绝访问（HTTP 403，链接可能已失效）");
    }
    if (status == 404) {
        return QStringLiteral("文件不存在（HTTP 404）");
    }
    if (status >= 400) {
        return QStringLiteral("服务器返回 HTTP %1").arg(status);
    }

    QString text = networkError;
    // errorString 形如 "Error transferring <url> - <reason>"，去掉 URL。
    const int dash = text.lastIndexOf(QStringLiteral(" - "));
    if (dash >= 0) {
        text = text.mid(dash + 3);
    }
    return text.isEmpty() ? QStringLiteral("网络错误") : text;
}

} // namespace

struct RecordingService::Probe
{
    QString uri;
    QString title;
    qint64 pendingId = -1;
    QNetworkReply *reply = nullptr;
    QTimer *timer = nullptr;
    QByteArray head;
    bool decided = false;
};

struct RecordingService::DouyinResolve
{
    enum class Phase {
        Page,  // 拉取直播间页面并解析流地址
        Probe, // 确认解析出的流地址可播放
    };

    Phase phase = Phase::Page;
    QString pageUri;
    QString title;
    QString roomUri;
    QString roomId;
    QString streamUri;
    QString streamKind; // flv / hls
    qint64 pendingId = -1;
    bool probeDirectTried = false;
    QNetworkReply *reply = nullptr;
    QTimer *timer = nullptr;
    QByteArray body;
    bool decided = false;
};

struct RecordingService::WechatChannelsResolve
{
    enum class Phase {
        Info,  // 调用 get_live_info 接口解析流地址
        Probe, // 确认解析出的流地址可播放
    };

    Phase phase = Phase::Info;
    QString pageUri;
    QString title;
    QString exportId;
    QString shortUri;
    QString streamUri;
    QString streamKind; // flv / hls
    QString authorName;
    qint64 pendingId = -1;
    bool probeDirectTried = false;
    QNetworkReply *reply = nullptr;
    QTimer *timer = nullptr;
    bool decided = false;
};

struct RecordingService::KuaishouResolve
{
    enum class Phase {
        Page,  // 打开直播间页面并解析流地址
        Probe, // 确认解析出的流地址可播放
    };

    Phase phase = Phase::Page;
    QString pageUri;
    QString title;
    QString userId;
    QString streamUri;
    QString streamKind; // flv / hls
    QString authorName;
    qint64 pendingId = -1;
    int pageRetryCount = 0;
    bool pageDirectTried = false;
    bool probeDirectTried = false;
    QNetworkReply *reply = nullptr;
    QTimer *timer = nullptr;
    QTimer *retryTimer = nullptr;
    QByteArray body;
    bool decided = false;
};

struct RecordingService::BilibiliResolve
{
    enum class Phase {
        Info,     // get_info 获取真实房间号、开播状态与标题
        PlayInfo, // getRoomPlayInfo 解析播放地址
        Probe,    // 确认解析出的流地址可播放
    };

    Phase phase = Phase::Info;
    QString pageUri;
    QString title;
    QString roomId;
    QString roomTitle;
    QString streamUri;
    QString streamKind; // flv / hls
    qint64 pendingId = -1;
    bool probeDirectTried = false;
    QNetworkReply *reply = nullptr;
    QTimer *timer = nullptr;
    QByteArray body;
    bool decided = false;
};

struct RecordingService::Job
{
    enum class Mode {
        Stream,
        Download,
    };

    Mode mode = Mode::Stream;
    qint64 sourceId = -1;
    qint64 sessionId = -1;
    // 落库的源地址，以及用户最初输入的地址（抖音短链解析后两者可能不同）。
    QString sourceUri;
    QString requestedUri;
    QString title;
    QString outputDir;
    QString outputPath;
    qint64 startedAtMs = 0;
    bool stopRequested = false;
    bool finalized = false;

    // ffmpeg HLS 录制。
    QProcess *process = nullptr;
    QFile *logFile = nullptr;
    int lastExitCode = -1;
    bool lastCrashExit = false;
    QByteArray stdoutBuffer;
    QString stderrTail;
    qint64 firstOutTimeMs = -1;
    qint64 lastOutTimeMs = -1;
    qint64 lastDurationMs = 0;

    // HTTP 直链下载。
    QNetworkReply *reply = nullptr;
    QFile *downloadFile = nullptr;
    QString tempPath;
    QString normalizedTempPath;
    QTimer *idleTimer = nullptr;
    qint64 receivedBytes = 0;
    qint64 totalBytes = -1;
    qint64 lastProgressMs = 0;
    bool downloadTimedOut = false;
    QString writeError;
    QProcess *normalizeProcess = nullptr;
    ProbeInfo probe;
    QString warning;
};

RecordingService::RecordingService(ConfigStore *configStore, MediaRepository *repository,
                                   QObject *parent)
    : QObject(parent)
    , m_configStore(configStore)
    , m_repository(repository)
    , m_network(new QNetworkAccessManager(this))
    , m_directNetwork(new QNetworkAccessManager(this))
{
    m_directNetwork->setProxy(QNetworkProxy::NoProxy);
}

RecordingService::~RecordingService()
{
    blockSignals(true);
    stopAllAndWait();
}

RecordingService::StartResult RecordingService::startOnlineRecording(
    const QString &uri, const QString &title)
{
    StartResult result;
    const QString sourceUri = uri.trimmed();
    if (sourceUri.isEmpty()) {
        result.error = QStringLiteral("视频地址不能为空。");
        return result;
    }
    if (!m_repository || !m_repository->isOpen()) {
        result.error = QStringLiteral("本地数据库不可用，无法开始录制。");
        return result;
    }
    if (!m_configStore) {
        result.error = QStringLiteral("配置未加载，无法开始录制。");
        return result;
    }

    qint64 duplicateSourceId = -1;
    qint64 duplicatePendingId = -1;
    if (hasActiveDuplicate(sourceUri, &duplicateSourceId, &duplicatePendingId)) {
        result.duplicate = true;
        result.sourceId = duplicateSourceId;
        result.pendingId = duplicatePendingId;
        result.error = QStringLiteral("该地址已在录制或下载中，请勿重复添加。");
        return result;
    }

    const AppConfig config = m_configStore->config();
    QString ffmpeg = config.recording.ffmpegPath.trimmed();
    if (!ffmpeg.isEmpty()) {
        const QFileInfo info(ffmpeg);
        if (!info.isFile() || !info.isExecutable()) {
            result.error = QStringLiteral("配置中的 ffmpeg 路径无效：%1").arg(ffmpeg);
            return result;
        }
    } else {
        ffmpeg = FfmpegLocator::ffmpegPath();
    }
    if (ffmpeg.isEmpty()) {
        result.error = QStringLiteral(
            "未找到 ffmpeg。请重新安装应用，或设置 LIVEMIX_FFMPEG_DIR 指向包含 ffmpeg 的目录。");
        return result;
    }
    if (FfmpegLocator::ffprobePath().isEmpty()) {
        result.error = QStringLiteral(
            "未找到 ffprobe。请重新安装应用，或设置 LIVEMIX_FFMPEG_DIR 指向包含 ffprobe 的目录。");
        return result;
    }

    const QUrl parsedUri(sourceUri);
    const QString scheme = parsedUri.scheme().toLower();
    const bool httpScheme =
        scheme == QLatin1String("http") || scheme == QLatin1String("https");
    if (httpScheme && isDouyinShareUrl(parsedUri)) {
        if (isDouyinLiveRoomUrl(parsedUri) && douyinRoomIdFromUrl(parsedUri).isEmpty()) {
            result.error = QStringLiteral("无法识别抖音直播间号，请检查链接。");
            return result;
        }
        result.pendingId = m_nextPendingId++;
        beginDouyinResolve(sourceUri, title.trimmed(), result.pendingId);
        result.ok = true;
        return result;
    }
    if (httpScheme && isWechatChannelsLiveUrl(parsedUri)) {
        QString exportId;
        QString shortUri;
        if (!wechatChannelsIdsFromUrl(parsedUri, &exportId, &shortUri)) {
            result.error = QStringLiteral("无法识别视频号直播间号，请检查链接。");
            return result;
        }
        result.pendingId = m_nextPendingId++;
        beginWechatChannelsResolve(sourceUri, title.trimmed(), result.pendingId);
        result.ok = true;
        return result;
    }
    if (httpScheme && isKuaishouShareUrl(parsedUri)) {
        if (isKuaishouLiveHost(parsedUri)
            && kuaishouUserIdFromUrl(parsedUri).isEmpty()) {
            result.error = QStringLiteral("无法识别快手直播间地址，请检查链接。");
            return result;
        }
        result.pendingId = m_nextPendingId++;
        beginKuaishouResolve(sourceUri, title.trimmed(), result.pendingId);
        result.ok = true;
        return result;
    }
    if (httpScheme && isBilibiliShareUrl(parsedUri)) {
        if (isBilibiliLiveHost(parsedUri)
            && bilibiliRoomIdFromUrl(parsedUri).isEmpty()) {
            result.error = QStringLiteral("无法识别B站直播间号，请检查链接。");
            return result;
        }
        result.pendingId = m_nextPendingId++;
        beginBilibiliResolve(sourceUri, title.trimmed(), result.pendingId);
        result.ok = true;
        return result;
    }
    if (httpScheme) {
        // 先嗅探响应，再决定是直链下载还是 ffmpeg 录制。
        result.pendingId = m_nextPendingId++;
        beginLinkProbe(sourceUri, title.trimmed(), result.pendingId);
        result.ok = true;
        return result;
    }
    if (scheme == QLatin1String("rtmp") || scheme == QLatin1String("rtmps")
        || scheme == QLatin1String("rtsp")) {
        return startStreamRecording(sourceUri, title);
    }

    result.error = QStringLiteral("仅支持 http / https / rtmp / rtsp 视频地址。");
    return result;
}

void RecordingService::beginLinkProbe(const QString &uri, const QString &title,
                                      qint64 pendingId)
{
    auto *probe = new Probe;
    probe->uri = uri;
    probe->title = title;
    probe->pendingId = pendingId;

    QNetworkRequest request{QUrl(uri)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("LiveMixStudio/1.0"));
    request.setRawHeader("Accept", "*/*");
    request.setRawHeader("Range", "bytes=0-8191");
    probe->reply = m_network->get(request);
    m_probes.insert(probe);

    probe->timer = new QTimer(probe->reply);
    probe->timer->setSingleShot(true);
    connect(probe->timer, &QTimer::timeout, this, [this, probe] {
        finishLinkProbe(probe, true);
    });
    probe->timer->start(kProbeTimeoutMs);

    connect(probe->reply, &QNetworkReply::readyRead, this, [this, probe] {
        if (probe->decided) {
            return;
        }
        probe->head.append(probe->reply->readAll());
        if (probe->head.size() > kProbeSniffBytes) {
            probe->head.truncate(kProbeSniffBytes);
        }
        if (probe->head.size() >= kProbeSniffBytes) {
            finishLinkProbe(probe, false);
        }
    });
    connect(probe->reply, &QNetworkReply::finished, this, [this, probe] {
        finishLinkProbe(probe, false);
    });
}

void RecordingService::finishLinkProbe(Probe *probe, bool timedOut)
{
    if (!probe || probe->decided) {
        return;
    }
    probe->decided = true;

    QNetworkReply *reply = probe->reply;
    probe->reply = nullptr;
    QByteArray head = probe->head;
    QString contentType;
    int status = 0;
    bool networkError = false;
    if (reply) {
        head.append(reply->readAll());
        if (head.size() > kProbeSniffBytes) {
            head.truncate(kProbeSniffBytes);
        }
        contentType = QString::fromLatin1(reply->rawHeader("Content-Type"));
        status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        networkError = reply->error() != QNetworkReply::NoError
            && reply->error() != QNetworkReply::OperationCanceledError;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }

    if (probe->timer) {
        probe->timer->stop();
        probe->timer->disconnect(this);
        probe->timer->deleteLater();
        probe->timer = nullptr;
    }

    const QString uri = probe->uri;
    const QString title = probe->title;
    const qint64 pendingId = probe->pendingId;
    m_probes.remove(probe);
    delete probe;

    OnlineLinkKind kind = OnlineLinkKind::Stream;
    const bool fallback = status >= 400 || timedOut || (networkError && head.size() < 12);
    if (fallback) {
        // 探测失败时按扩展名兜底；失败信息交给最终执行的任务报告。
        kind = urlLooksLikeMp4File(uri) ? OnlineLinkKind::DirectFile
                                        : OnlineLinkKind::Stream;
    } else {
        kind = classifyOnlineLink(head, contentType);
    }

    if (kind == OnlineLinkKind::DirectFile) {
        startDownloadJob(uri, title, pendingId);
        return;
    }

    // 无扩展名或 MIME 不标准的 HLS 链接，ffmpeg 不会按内容自动识别，
    // 这里把探测结果作为显式 demuxer 传下去。
    const bool forceHls = !fallback && looksLikeHlsPlaylist(head, contentType);
    const StartResult result =
        startStreamRecording(uri, title, forceHls, QString(), pendingId);
    if (!result.ok) {
        if (!result.duplicate) {
            Telemetry::reportRuntimeError(
                QStringLiteral("recording"), result.error,
                QStringLiteral("pendingId=%1; title=%2; uri=%3")
                    .arg(pendingId)
                    .arg(title)
                    .arg(QUrl(uri).adjusted(QUrl::RemoveQuery | QUrl::RemoveUserInfo).toString()),
                QString::number(pendingId), QStringLiteral("start_stream"));
        }
        emit recordingFinished(-1, pendingId, false, result.error);
    }
}

void RecordingService::abortPendingProbes()
{
    const QList<Probe *> probes = m_probes.values();
    for (Probe *probe : probes) {
        if (!probe) {
            continue;
        }
        probe->decided = true;
        m_probes.remove(probe);
        if (probe->timer) {
            probe->timer->stop();
            probe->timer->disconnect(this);
            probe->timer->deleteLater();
            probe->timer = nullptr;
        }
        if (probe->reply) {
            probe->reply->disconnect(this);
            probe->reply->abort();
            probe->reply->deleteLater();
            probe->reply = nullptr;
        }
        delete probe;
    }
}

void RecordingService::beginDouyinResolve(const QString &pageUri, const QString &title,
                                         qint64 pendingId)
{
    auto *resolve = new DouyinResolve;
    resolve->pageUri = pageUri;
    resolve->title = title;
    resolve->roomId = douyinRoomIdFromUrl(QUrl(pageUri));
    resolve->pendingId = pendingId;

    QNetworkRequest request{QUrl(pageUri)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, browserUserAgent());
    request.setRawHeader(
        "Accept",
        "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8");
    request.setRawHeader("Accept-Language", "zh-CN,zh;q=0.9");
    request.setRawHeader("Referer", "https://live.douyin.com/");
    resolve->reply = m_network->get(request);
    m_douyinResolves.insert(resolve);

    resolve->timer = new QTimer(resolve->reply);
    resolve->timer->setSingleShot(true);
    connect(resolve->timer, &QTimer::timeout, this, [this, resolve] {
        finishDouyinPage(resolve, true);
    });
    resolve->timer->start(kDouyinPageTimeoutMs);

    connect(resolve->reply, &QNetworkReply::readyRead, this, [resolve] {
        if (!resolve->reply || resolve->decided) {
            return;
        }
        resolve->body.append(resolve->reply->readAll());
        if (resolve->body.size() >= kDouyinPageLimitBytes) {
            resolve->body.truncate(kDouyinPageLimitBytes);
            // 流地址通常出现在页面靠前位置，超出上限时直接按已收到的内容解析。
            resolve->reply->abort();
        }
    });
    connect(resolve->reply, &QNetworkReply::finished, this, [this, resolve] {
        finishDouyinPage(resolve, false);
    });
}

void RecordingService::finishDouyinPage(DouyinResolve *resolve, bool timedOut)
{
    if (!resolve || resolve->decided || resolve->phase != DouyinResolve::Phase::Page) {
        return;
    }
    resolve->decided = true;

    QNetworkReply *reply = resolve->reply;
    resolve->reply = nullptr;
    QByteArray body = resolve->body;
    resolve->body.clear();

    QString finalUri = resolve->pageUri;
    int status = 0;
    bool networkError = false;
    QString networkErrorText;
    if (reply) {
        body.append(reply->readAll());
        if (body.size() > kDouyinPageLimitBytes) {
            body.truncate(kDouyinPageLimitBytes);
        }
        status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->url().isValid()) {
            finalUri = reply->url().toString();
        }
        networkError = reply->error() != QNetworkReply::NoError
            && reply->error() != QNetworkReply::OperationCanceledError;
        networkErrorText = reply->errorString();
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    if (resolve->timer) {
        resolve->timer->stop();
        resolve->timer->disconnect(this);
        resolve->timer->deleteLater();
        resolve->timer = nullptr;
    }

    if (timedOut) {
        failDouyinResolve(resolve,
                          QStringLiteral("抖音直播间解析失败：打开直播间页面超时。"));
        return;
    }
    if (status >= 400) {
        failDouyinResolve(
            resolve,
            QStringLiteral("抖音直播间解析失败：页面返回 HTTP %1（房间不存在或链接已失效）。")
                .arg(status));
        return;
    }
    if (networkError && body.isEmpty()) {
        QString reason = networkErrorText;
        // errorString 形如 "Error transferring <url> - <reason>"，去掉 URL。
        const int dash = reason.lastIndexOf(QStringLiteral(" - "));
        if (dash >= 0) {
            reason = reason.mid(dash + 3);
        }
        failDouyinResolve(resolve,
                          QStringLiteral("抖音直播间解析失败：%1")
                              .arg(reason.isEmpty() ? QStringLiteral("网络错误") : reason));
        return;
    }

    const QUrl finalUrl(finalUri);
    if (!isDouyinLiveRoomUrl(finalUrl)) {
        failDouyinResolve(
            resolve,
            QStringLiteral("抖音直播间解析失败：该链接不是有效的抖音直播间地址。"));
        return;
    }
    if (resolve->roomId.isEmpty()) {
        resolve->roomId = douyinRoomIdFromUrl(finalUrl);
    }
    if (resolve->roomId.isEmpty()) {
        failDouyinResolve(
            resolve,
            QStringLiteral("抖音直播间解析失败：无法从链接中识别直播间号。"));
        return;
    }

    const DouyinStream stream = douyinStreamFromHtml(body);
    if (stream.uri.isEmpty()) {
        failDouyinResolve(
            resolve,
            QStringLiteral("抖音直播间解析失败：未找到直播流，可能未开播、已下播，"
                           "或该直播需要登录才能观看。"));
        return;
    }

    resolve->roomUri = finalUri;
    resolve->streamUri = stream.uri;
    resolve->streamKind = stream.kind;
    beginDouyinStreamProbe(resolve);
}

void RecordingService::beginDouyinStreamProbe(DouyinResolve *resolve)
{
    if (!resolve) {
        return;
    }
    resolve->phase = DouyinResolve::Phase::Probe;
    resolve->decided = false;
    resolve->body.clear();

    QNetworkRequest request{QUrl(resolve->streamUri)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, browserUserAgent());
    request.setRawHeader("Accept", "*/*");
    request.setRawHeader("Range", "bytes=0-4095");
    request.setRawHeader("Referer", "https://live.douyin.com/");
    QNetworkAccessManager *network =
        resolve->probeDirectTried ? m_directNetwork : m_network;
    resolve->reply = network->get(request);

    resolve->timer = new QTimer(resolve->reply);
    resolve->timer->setSingleShot(true);
    connect(resolve->timer, &QTimer::timeout, this, [this, resolve] {
        finishDouyinStreamProbe(resolve, true);
    });
    resolve->timer->start(kDouyinProbeTimeoutMs);

    // 直播流不会自行结束，拿到响应头即可判断流是否可播放。
    connect(resolve->reply, &QNetworkReply::metaDataChanged, this, [this, resolve] {
        if (resolve->decided || !resolve->reply) {
            return;
        }
        const int status =
            resolve->reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if ((status >= 200 && status < 300) || status >= 400) {
            finishDouyinStreamProbe(resolve, false);
        }
    });
    connect(resolve->reply, &QNetworkReply::finished, this, [this, resolve] {
        finishDouyinStreamProbe(resolve, false);
    });
}

void RecordingService::finishDouyinStreamProbe(DouyinResolve *resolve, bool timedOut)
{
    if (!resolve || resolve->decided || resolve->phase != DouyinResolve::Phase::Probe) {
        return;
    }
    resolve->decided = true;

    QNetworkReply *reply = resolve->reply;
    resolve->reply = nullptr;
    int status = 0;
    bool networkError = false;
    QString networkErrorText;
    if (reply) {
        status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        networkError = reply->error() != QNetworkReply::NoError
            && reply->error() != QNetworkReply::OperationCanceledError;
        networkErrorText = reply->errorString();
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    if (resolve->timer) {
        resolve->timer->stop();
        resolve->timer->disconnect(this);
        resolve->timer->deleteLater();
        resolve->timer = nullptr;
    }

    const bool probeOk = !timedOut && status >= 200 && status < 300;
    if (!probeOk && !resolve->probeDirectTried) {
        resolve->probeDirectTried = true;
        qWarning().noquote()
            << QStringLiteral("抖音直播流经系统代理探测失败（%1），改为直连重试")
                   .arg(timedOut ? QStringLiteral("超时")
                                 : (status > 0 ? QStringLiteral("HTTP %1").arg(status)
                                               : QStringLiteral("网络错误")));
        beginDouyinStreamProbe(resolve);
        return;
    }

    if (timedOut) {
        failDouyinResolve(resolve,
                          QStringLiteral("抖音直播录制失败：连接直播间流超时。"));
        return;
    }
    if (status == 403) {
        failDouyinResolve(
            resolve,
            QStringLiteral("抖音直播录制失败：直播间流拒绝访问（HTTP 403，"
                           "可能已下播或链接已失效）。"));
        return;
    }
    if (status >= 400) {
        failDouyinResolve(
            resolve,
            QStringLiteral("抖音直播录制失败：直播间流不可用（HTTP %1，可能已下播）。")
                .arg(status));
        return;
    }
    if (status < 200 || status >= 300) {
        QString reason = networkErrorText;
        const int dash = reason.lastIndexOf(QStringLiteral(" - "));
        if (dash >= 0) {
            reason = reason.mid(dash + 3);
        }
        if (!networkError || reason.isEmpty()) {
            reason = QStringLiteral("无法连接直播间流。");
        }
        failDouyinResolve(resolve, QStringLiteral("抖音直播录制失败：%1").arg(reason));
        return;
    }

    const QString roomUri = resolve->roomUri;
    const QString roomId = resolve->roomId;
    const QString title = resolve->title;
    const QString streamUri = resolve->streamUri;
    const QString streamKind = resolve->streamKind;
    const qint64 pendingId = resolve->pendingId;
    const QString requestedUri = resolve->pageUri;
    m_douyinResolves.remove(resolve);
    delete resolve;

    qInfo().noquote() << QStringLiteral("抖音直播间 %1：已解析 %2 流，开始录制")
                             .arg(roomId, streamKind);
    const QString resolvedTitle =
        title.isEmpty() ? QStringLiteral("抖音直播 %1").arg(roomId) : title;
    const StartResult result = startStreamRecording(
        roomUri, resolvedTitle, false, streamUri, pendingId, QString(), QString(),
        requestedUri);
    if (!result.ok) {
        if (!result.duplicate) {
            Telemetry::reportRuntimeError(
                QStringLiteral("recording"), result.error,
                QStringLiteral("pendingId=%1; title=%2; pageUri=%3; roomId=%4; streamKind=%5")
                    .arg(pendingId)
                    .arg(resolvedTitle)
                    .arg(roomUri)
                    .arg(roomId)
                    .arg(streamKind),
                QString::number(pendingId), QStringLiteral("start_stream"));
        }
        emit recordingFinished(-1, pendingId, false, result.error);
    }
}

void RecordingService::failDouyinResolve(DouyinResolve *resolve, const QString &message)
{
    if (!resolve) {
        return;
    }
    resolve->decided = true;
    const qint64 pendingId = resolve->pendingId;
    m_douyinResolves.remove(resolve);

    if (resolve->timer) {
        resolve->timer->stop();
        resolve->timer->disconnect(this);
        resolve->timer->deleteLater();
        resolve->timer = nullptr;
    }
    if (resolve->reply) {
        resolve->reply->disconnect(this);
        resolve->reply->abort();
        resolve->reply->deleteLater();
        resolve->reply = nullptr;
    }
    const QString detail = QStringLiteral(
        "pendingId=%1; phase=%2; pageUri=%3; roomId=%4; streamKind=%5; title=%6")
        .arg(pendingId)
        .arg(resolve->phase == DouyinResolve::Phase::Page ? QStringLiteral("Page")
                                                          : QStringLiteral("Probe"))
        .arg(resolve->pageUri)
        .arg(resolve->roomId)
        .arg(resolve->streamKind)
        .arg(resolve->title);
    delete resolve;

    qWarning().noquote() << message;
    Telemetry::reportRuntimeError(
        QStringLiteral("recording"), message, detail, QString::number(pendingId),
        QStringLiteral("resolve"));
    emit recordingFinished(-1, pendingId, false, message);
}

void RecordingService::abortPendingDouyinResolves()
{
    const QList<DouyinResolve *> resolves = m_douyinResolves.values();
    for (DouyinResolve *resolve : resolves) {
        if (!resolve) {
            continue;
        }
        resolve->decided = true;
        m_douyinResolves.remove(resolve);
        if (resolve->timer) {
            resolve->timer->stop();
            resolve->timer->disconnect(this);
            resolve->timer->deleteLater();
            resolve->timer = nullptr;
        }
        if (resolve->reply) {
            resolve->reply->disconnect(this);
            resolve->reply->abort();
            resolve->reply->deleteLater();
            resolve->reply = nullptr;
        }
        delete resolve;
    }
}

void RecordingService::beginWechatChannelsResolve(const QString &pageUri,
                                                  const QString &title,
                                                  qint64 pendingId)
{
    auto *resolve = new WechatChannelsResolve;
    resolve->pageUri = pageUri;
    resolve->title = title;
    resolve->pendingId = pendingId;
    wechatChannelsIdsFromUrl(QUrl(pageUri), &resolve->exportId, &resolve->shortUri);

    QJsonObject payload;
    payload.insert(QStringLiteral("baseReq"), QJsonObject());
    if (!resolve->exportId.isEmpty()) {
        payload.insert(QStringLiteral("exportId"), resolve->exportId);
    }
    if (!resolve->shortUri.isEmpty()) {
        payload.insert(QStringLiteral("shortUri"), resolve->shortUri);
    }
    // 桌面页会请求二维码 URL；录制不需要，保持 false 减小响应。
    payload.insert(QStringLiteral("needQrcodeUrl"), false);

    QNetworkRequest request{QUrl(wechatChannelsApiUrl())};
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/json"));
    request.setHeader(QNetworkRequest::UserAgentHeader, browserUserAgent());
    request.setRawHeader("Accept", "application/json, text/plain, */*");
    request.setRawHeader("Origin", "https://channels.weixin.qq.com");
    request.setRawHeader("Referer", pageUri.toUtf8());
    resolve->reply = m_network->post(
        request, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    m_wechatChannelsResolves.insert(resolve);

    resolve->timer = new QTimer(resolve->reply);
    resolve->timer->setSingleShot(true);
    connect(resolve->timer, &QTimer::timeout, this, [this, resolve] {
        finishWechatChannelsInfo(resolve, true);
    });
    resolve->timer->start(kWechatChannelsInfoTimeoutMs);

    connect(resolve->reply, &QNetworkReply::finished, this, [this, resolve] {
        finishWechatChannelsInfo(resolve, false);
    });
}

void RecordingService::finishWechatChannelsInfo(WechatChannelsResolve *resolve,
                                                bool timedOut)
{
    if (!resolve || resolve->decided
        || resolve->phase != WechatChannelsResolve::Phase::Info) {
        return;
    }
    resolve->decided = true;

    QNetworkReply *reply = resolve->reply;
    resolve->reply = nullptr;
    QByteArray body;
    int status = 0;
    bool networkError = false;
    QString networkErrorText;
    if (reply) {
        body = reply->readAll();
        if (body.size() > kWechatChannelsBodyLimitBytes) {
            body.truncate(kWechatChannelsBodyLimitBytes);
        }
        status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        networkError = reply->error() != QNetworkReply::NoError
            && reply->error() != QNetworkReply::OperationCanceledError;
        networkErrorText = reply->errorString();
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    if (resolve->timer) {
        resolve->timer->stop();
        resolve->timer->disconnect(this);
        resolve->timer->deleteLater();
        resolve->timer = nullptr;
    }

    if (timedOut) {
        failWechatChannelsResolve(
            resolve, QStringLiteral("视频号直播间解析失败：请求直播信息超时。"));
        return;
    }
    if (status >= 400) {
        failWechatChannelsResolve(
            resolve,
            QStringLiteral("视频号直播间解析失败：接口返回 HTTP %1（链接可能已失效）。")
                .arg(status));
        return;
    }
    if (networkError && body.isEmpty()) {
        QString reason = networkErrorText;
        // errorString 形如 "Error transferring <url> - <reason>"，去掉 URL。
        const int dash = reason.lastIndexOf(QStringLiteral(" - "));
        if (dash >= 0) {
            reason = reason.mid(dash + 3);
        }
        failWechatChannelsResolve(
            resolve,
            QStringLiteral("视频号直播间解析失败：%1")
                .arg(reason.isEmpty() ? QStringLiteral("网络错误") : reason));
        return;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        failWechatChannelsResolve(
            resolve, QStringLiteral("视频号直播间解析失败：直播信息格式异常。"));
        return;
    }

    const QJsonObject root = document.object();
    // 接口异常有两种形态：errCode/errMsg，或 HTTP 200 + error.message。
    const int errCode = root.value(QStringLiteral("errCode")).toInt();
    QString errMsg = root.value(QStringLiteral("errMsg")).toString().trimmed();
    if (errMsg.isEmpty()) {
        errMsg = root.value(QStringLiteral("error"))
                     .toObject()
                     .value(QStringLiteral("message"))
                     .toString()
                     .trimmed();
    }
    if (errCode != 0) {
        failWechatChannelsResolve(
            resolve,
            QStringLiteral("视频号直播间解析失败：%1")
                .arg(errMsg.isEmpty() ? QStringLiteral("接口返回错误。") : errMsg));
        return;
    }

    const QJsonObject liveInfo =
        root.value(QStringLiteral("data"))
            .toObject()
            .value(QStringLiteral("liveInfo"))
            .toObject();
    if (liveInfo.isEmpty()) {
        failWechatChannelsResolve(
            resolve,
            errMsg.isEmpty()
                ? QStringLiteral("视频号直播间解析失败：未获取到直播信息，可能未开播、"
                                 "已下播，或链接已失效。")
                : QStringLiteral("视频号直播间解析失败：%1（链接可能已失效）")
                      .arg(errMsg));
        return;
    }

    const WechatChannelsStream stream = wechatChannelsStreamFromInfo(liveInfo);
    if (stream.noPermission) {
        failWechatChannelsResolve(
            resolve,
            stream.noPermissionWording.isEmpty()
                ? QStringLiteral("视频号直播间解析失败：当前链接没有观看权限。")
                : QStringLiteral("视频号直播间解析失败：%1")
                      .arg(stream.noPermissionWording));
        return;
    }
    if (stream.ended) {
        failWechatChannelsResolve(
            resolve, QStringLiteral("视频号直播间解析失败：直播已结束。"));
        return;
    }
    if (stream.uri.isEmpty()) {
        failWechatChannelsResolve(
            resolve,
            stream.open
                ? QStringLiteral("视频号直播间解析失败：暂未找到可用直播流，"
                                 "可能主播尚未推流。")
                : QStringLiteral("视频号直播间解析失败：当前未开播或直播已结束。"));
        return;
    }

    resolve->streamUri = stream.uri;
    resolve->streamKind = stream.kind;
    resolve->authorName = stream.authorName;
    beginWechatChannelsStreamProbe(resolve);
}

void RecordingService::beginWechatChannelsStreamProbe(WechatChannelsResolve *resolve)
{
    if (!resolve) {
        return;
    }
    resolve->phase = WechatChannelsResolve::Phase::Probe;
    resolve->decided = false;

    QNetworkRequest request{QUrl(resolve->streamUri)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, browserUserAgent());
    request.setRawHeader("Accept", "*/*");
    request.setRawHeader("Range", "bytes=0-4095");
    request.setRawHeader("Referer", "https://channels.weixin.qq.com/");
    QNetworkAccessManager *network =
        resolve->probeDirectTried ? m_directNetwork : m_network;
    resolve->reply = network->get(request);

    resolve->timer = new QTimer(resolve->reply);
    resolve->timer->setSingleShot(true);
    connect(resolve->timer, &QTimer::timeout, this, [this, resolve] {
        finishWechatChannelsStreamProbe(resolve, true);
    });
    resolve->timer->start(kWechatChannelsProbeTimeoutMs);

    // 直播流不会自行结束，拿到响应头即可判断流是否可播放。
    connect(resolve->reply, &QNetworkReply::metaDataChanged, this,
            [this, resolve] {
                if (resolve->decided || !resolve->reply) {
                    return;
                }
                const int status =
                    resolve->reply
                        ->attribute(QNetworkRequest::HttpStatusCodeAttribute)
                        .toInt();
                if ((status >= 200 && status < 300) || status >= 400) {
                    finishWechatChannelsStreamProbe(resolve, false);
                }
            });
    connect(resolve->reply, &QNetworkReply::finished, this, [this, resolve] {
        finishWechatChannelsStreamProbe(resolve, false);
    });
}

void RecordingService::finishWechatChannelsStreamProbe(
    WechatChannelsResolve *resolve, bool timedOut)
{
    if (!resolve || resolve->decided
        || resolve->phase != WechatChannelsResolve::Phase::Probe) {
        return;
    }
    resolve->decided = true;

    QNetworkReply *reply = resolve->reply;
    resolve->reply = nullptr;
    int status = 0;
    bool networkError = false;
    QString networkErrorText;
    if (reply) {
        status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        networkError = reply->error() != QNetworkReply::NoError
            && reply->error() != QNetworkReply::OperationCanceledError;
        networkErrorText = reply->errorString();
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    if (resolve->timer) {
        resolve->timer->stop();
        resolve->timer->disconnect(this);
        resolve->timer->deleteLater();
        resolve->timer = nullptr;
    }

    const bool probeOk = !timedOut && status >= 200 && status < 300;
    if (!probeOk && !resolve->probeDirectTried) {
        resolve->probeDirectTried = true;
        qWarning().noquote()
            << QStringLiteral("视频号直播流经系统代理探测失败（%1），改为直连重试")
                   .arg(timedOut ? QStringLiteral("超时")
                                 : (status > 0 ? QStringLiteral("HTTP %1").arg(status)
                                               : QStringLiteral("网络错误")));
        beginWechatChannelsStreamProbe(resolve);
        return;
    }

    if (timedOut) {
        failWechatChannelsResolve(
            resolve, QStringLiteral("视频号直播录制失败：连接直播间流超时。"));
        return;
    }
    if (status == 403) {
        failWechatChannelsResolve(
            resolve,
            QStringLiteral("视频号直播录制失败：直播间流拒绝访问（HTTP 403，"
                           "可能已下播或链接已失效）。"));
        return;
    }
    if (status >= 400) {
        failWechatChannelsResolve(
            resolve,
            QStringLiteral("视频号直播录制失败：直播间流不可用（HTTP %1，"
                           "可能已下播）。")
                .arg(status));
        return;
    }
    if (status < 200 || status >= 300) {
        QString reason = networkErrorText;
        const int dash = reason.lastIndexOf(QStringLiteral(" - "));
        if (dash >= 0) {
            reason = reason.mid(dash + 3);
        }
        if (!networkError || reason.isEmpty()) {
            reason = QStringLiteral("无法连接直播间流。");
        }
        failWechatChannelsResolve(
            resolve, QStringLiteral("视频号直播录制失败：%1").arg(reason));
        return;
    }

    const QString pageUri = resolve->pageUri;
    const QString title = resolve->title;
    const QString streamUri = resolve->streamUri;
    const QString streamKind = resolve->streamKind;
    const QString authorName = resolve->authorName;
    const QString exportId = resolve->exportId;
    const qint64 pendingId = resolve->pendingId;
    m_wechatChannelsResolves.remove(resolve);
    delete resolve;

    qInfo().noquote() << QStringLiteral("视频号直播间 %1：已解析 %2 流，开始录制")
                             .arg(authorName, streamKind);
    const QString resolvedTitle = title.isEmpty()
        ? (authorName.isEmpty() ? QStringLiteral("视频号直播")
                                : QStringLiteral("视频号直播 %1").arg(authorName))
        : title;
    const StartResult result = startStreamRecording(
        pageUri, resolvedTitle, streamKind == QLatin1String("hls"), streamUri,
        pendingId);
    if (!result.ok) {
        if (!result.duplicate) {
            Telemetry::reportRuntimeError(
                QStringLiteral("recording"), result.error,
                QStringLiteral("pendingId=%1; title=%2; pageUri=%3; exportId=%4; streamKind=%5")
                    .arg(pendingId)
                    .arg(resolvedTitle)
                    .arg(pageUri)
                    .arg(exportId)
                    .arg(streamKind),
                QString::number(pendingId), QStringLiteral("start_stream"));
        }
        emit recordingFinished(-1, pendingId, false, result.error);
    }
}

void RecordingService::failWechatChannelsResolve(WechatChannelsResolve *resolve,
                                                 const QString &message)
{
    if (!resolve) {
        return;
    }
    resolve->decided = true;
    const qint64 pendingId = resolve->pendingId;
    m_wechatChannelsResolves.remove(resolve);

    if (resolve->timer) {
        resolve->timer->stop();
        resolve->timer->disconnect(this);
        resolve->timer->deleteLater();
        resolve->timer = nullptr;
    }
    if (resolve->reply) {
        resolve->reply->disconnect(this);
        resolve->reply->abort();
        resolve->reply->deleteLater();
        resolve->reply = nullptr;
    }
    const QString detail = QStringLiteral(
        "pendingId=%1; phase=%2; pageUri=%3; exportId=%4; shortUri=%5; streamKind=%6; title=%7")
        .arg(pendingId)
        .arg(resolve->phase == WechatChannelsResolve::Phase::Info
                 ? QStringLiteral("Info")
                 : QStringLiteral("Probe"))
        .arg(resolve->pageUri)
        .arg(resolve->exportId)
        .arg(resolve->shortUri)
        .arg(resolve->streamKind)
        .arg(resolve->title);
    delete resolve;

    qWarning().noquote() << message;
    Telemetry::reportRuntimeError(
        QStringLiteral("recording"), message, detail, QString::number(pendingId),
        QStringLiteral("resolve"));
    emit recordingFinished(-1, pendingId, false, message);
}

void RecordingService::abortPendingWechatChannelsResolves()
{
    const QList<WechatChannelsResolve *> resolves =
        m_wechatChannelsResolves.values();
    for (WechatChannelsResolve *resolve : resolves) {
        if (!resolve) {
            continue;
        }
        resolve->decided = true;
        m_wechatChannelsResolves.remove(resolve);
        if (resolve->timer) {
            resolve->timer->stop();
            resolve->timer->disconnect(this);
            resolve->timer->deleteLater();
            resolve->timer = nullptr;
        }
        if (resolve->reply) {
            resolve->reply->disconnect(this);
            resolve->reply->abort();
            resolve->reply->deleteLater();
            resolve->reply = nullptr;
        }
        delete resolve;
    }
}

void RecordingService::beginKuaishouResolve(const QString &pageUri,
                                            const QString &title,
                                            qint64 pendingId)
{
    auto *resolve = new KuaishouResolve;
    resolve->pageUri = pageUri;
    resolve->title = title;
    resolve->userId = kuaishouUserIdFromUrl(QUrl(pageUri));
    resolve->pendingId = pendingId;
    m_kuaishouResolves.insert(resolve);
    beginKuaishouPageRequest(resolve);
}

void RecordingService::beginKuaishouPageRequest(KuaishouResolve *resolve)
{
    if (!resolve) {
        return;
    }
    resolve->phase = KuaishouResolve::Phase::Page;
    resolve->decided = false;
    resolve->body.clear();

    QNetworkRequest request{QUrl(resolve->pageUri)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, browserUserAgent());
    request.setRawHeader(
        "Accept",
        "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8");
    request.setRawHeader("Accept-Language", "zh-CN,zh;q=0.9");
    request.setRawHeader("Referer", "https://live.kuaishou.com/");
    // 不复用旧连接，避免限流重试仍命中同一个被风控的出口节点。
    request.setRawHeader("Connection", "close");
    QNetworkAccessManager *network =
        resolve->pageDirectTried ? m_directNetwork : m_network;
    resolve->reply = network->get(request);

    resolve->timer = new QTimer(resolve->reply);
    resolve->timer->setSingleShot(true);
    connect(resolve->timer, &QTimer::timeout, this, [this, resolve] {
        finishKuaishouPage(resolve, true);
    });
    resolve->timer->start(kKuaishouPageTimeoutMs);

    connect(resolve->reply, &QNetworkReply::readyRead, this, [resolve] {
        if (!resolve->reply || resolve->decided) {
            return;
        }
        resolve->body.append(resolve->reply->readAll());
        if (resolve->body.size() >= kKuaishouPageLimitBytes) {
            resolve->body.truncate(kKuaishouPageLimitBytes);
            // 直播流信息通常出现在页面靠前位置，超出上限时直接按已收到的内容解析。
            resolve->reply->abort();
        }
    });
    connect(resolve->reply, &QNetworkReply::finished, this, [this, resolve] {
        finishKuaishouPage(resolve, false);
    });
}

void RecordingService::finishKuaishouPage(KuaishouResolve *resolve, bool timedOut)
{
    if (!resolve || resolve->decided
        || resolve->phase != KuaishouResolve::Phase::Page) {
        return;
    }
    resolve->decided = true;

    QNetworkReply *reply = resolve->reply;
    resolve->reply = nullptr;
    QByteArray body = resolve->body;
    resolve->body.clear();

    QString finalUri = resolve->pageUri;
    int status = 0;
    bool networkError = false;
    QString networkErrorText;
    if (reply) {
        body.append(reply->readAll());
        if (body.size() > kKuaishouPageLimitBytes) {
            body.truncate(kKuaishouPageLimitBytes);
        }
        status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->url().isValid()) {
            finalUri = reply->url().toString();
        }
        networkError = reply->error() != QNetworkReply::NoError
            && reply->error() != QNetworkReply::OperationCanceledError;
        networkErrorText = reply->errorString();
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    if (resolve->timer) {
        resolve->timer->stop();
        resolve->timer->disconnect(this);
        resolve->timer->deleteLater();
        resolve->timer = nullptr;
    }

    if (timedOut) {
        failKuaishouResolve(
            resolve, QStringLiteral("快手直播间解析失败：打开直播间页面超时。"));
        return;
    }
    if (status >= 400) {
        failKuaishouResolve(
            resolve,
            QStringLiteral("快手直播间解析失败：页面返回 HTTP %1（房间不存在或链接已失效）。")
                .arg(status));
        return;
    }
    if (networkError && body.isEmpty()) {
        QString reason = networkErrorText;
        // errorString 形如 "Error transferring <url> - <reason>"，去掉 URL。
        const int dash = reason.lastIndexOf(QStringLiteral(" - "));
        if (dash >= 0) {
            reason = reason.mid(dash + 3);
        }
        failKuaishouResolve(
            resolve,
            QStringLiteral("快手直播间解析失败：%1")
                .arg(reason.isEmpty() ? QStringLiteral("网络错误") : reason));
        return;
    }

    const QUrl finalUrl(finalUri);
    if (!isKuaishouLiveUrl(finalUrl)) {
        failKuaishouResolve(
            resolve,
            QStringLiteral("快手直播间解析失败：该链接不是有效的快手直播间地址。"));
        return;
    }
    if (resolve->userId.isEmpty()) {
        resolve->userId = kuaishouUserIdFromUrl(finalUrl);
    }

    const KuaishouStream stream = kuaishouStreamFromHtml(body);
    if (!stream.uri.isEmpty()) {
        resolve->streamUri = stream.uri;
        resolve->streamKind = stream.kind;
        resolve->authorName = stream.authorName;
        beginKuaishouStreamProbe(resolve);
        return;
    }

    if (stream.rateLimited()) {
        if (resolve->pageRetryCount < kKuaishouPageMaxRetries) {
            ++resolve->pageRetryCount;
            const bool switchToDirect = !resolve->pageDirectTried;
            if (switchToDirect) {
                resolve->pageDirectTried = true;
            }
            qWarning().noquote()
                << QStringLiteral("快手直播间 %1：页面返回限流（%2），%3 ms 后重试（第 %4 次%5）")
                       .arg(resolve->userId,
                            stream.errorTitle.isEmpty() ? QStringLiteral("请求过快")
                                                        : stream.errorTitle)
                       .arg(kKuaishouPageRetryDelayMs)
                       .arg(resolve->pageRetryCount)
                       .arg(switchToDirect ? QStringLiteral("，改用直连") : QString());
            auto *timer = new QTimer(this);
            resolve->retryTimer = timer;
            timer->setSingleShot(true);
            connect(timer, &QTimer::timeout, this, [this, resolve, timer] {
                if (resolve->retryTimer == timer) {
                    resolve->retryTimer = nullptr;
                }
                timer->deleteLater();
                if (!m_kuaishouResolves.contains(resolve)) {
                    return;
                }
                beginKuaishouPageRequest(resolve);
            });
            timer->start(kKuaishouPageRetryDelayMs);
            return;
        }
        failKuaishouResolve(
            resolve,
            QStringLiteral("快手直播间解析失败：%1（已自动重试 %2 次，请稍后再试）")
                .arg(stream.errorTitle.isEmpty() ? QStringLiteral("请求过快，请稍后重试")
                                                 : stream.errorTitle)
                .arg(resolve->pageRetryCount));
        return;
    }
    if (!stream.errorTitle.isEmpty()) {
        if (stream.errorType == 22) {
            failKuaishouResolve(
                resolve,
                QStringLiteral("快手直播间解析失败：未找到该快手用户或直播间已失效。"));
        } else {
            failKuaishouResolve(
                resolve,
                QStringLiteral("快手直播间解析失败：%1").arg(stream.errorTitle));
        }
        return;
    }
    if (stream.knownLiveState && !stream.live) {
        failKuaishouResolve(
            resolve, QStringLiteral("快手直播间解析失败：当前未开播或直播已结束。"));
    } else if (stream.knownLiveState && stream.live) {
        failKuaishouResolve(
            resolve,
            QStringLiteral("快手直播间解析失败：暂未找到可用直播流，可能主播尚未推流。"));
    } else {
        failKuaishouResolve(
            resolve,
            QStringLiteral("快手直播间解析失败：未找到直播流，可能未开播、已下播，"
                           "或该直播需要登录才能观看。"));
    }
}

void RecordingService::beginKuaishouStreamProbe(KuaishouResolve *resolve)
{
    if (!resolve) {
        return;
    }
    resolve->phase = KuaishouResolve::Phase::Probe;
    resolve->decided = false;
    resolve->body.clear();

    QNetworkRequest request{QUrl(resolve->streamUri)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, browserUserAgent());
    request.setRawHeader("Accept", "*/*");
    request.setRawHeader("Range", "bytes=0-4095");
    request.setRawHeader("Referer", "https://live.kuaishou.com/");
    QNetworkAccessManager *network =
        resolve->probeDirectTried ? m_directNetwork : m_network;
    resolve->reply = network->get(request);

    resolve->timer = new QTimer(resolve->reply);
    resolve->timer->setSingleShot(true);
    connect(resolve->timer, &QTimer::timeout, this, [this, resolve] {
        finishKuaishouStreamProbe(resolve, true);
    });
    resolve->timer->start(kKuaishouProbeTimeoutMs);

    // 直播流不会自行结束，拿到响应头即可判断流是否可播放。
    connect(resolve->reply, &QNetworkReply::metaDataChanged, this,
            [this, resolve] {
                if (resolve->decided || !resolve->reply) {
                    return;
                }
                const int status =
                    resolve->reply
                        ->attribute(QNetworkRequest::HttpStatusCodeAttribute)
                        .toInt();
                if ((status >= 200 && status < 300) || status >= 400) {
                    finishKuaishouStreamProbe(resolve, false);
                }
            });
    connect(resolve->reply, &QNetworkReply::finished, this, [this, resolve] {
        finishKuaishouStreamProbe(resolve, false);
    });
}

void RecordingService::finishKuaishouStreamProbe(KuaishouResolve *resolve,
                                                 bool timedOut)
{
    if (!resolve || resolve->decided
        || resolve->phase != KuaishouResolve::Phase::Probe) {
        return;
    }
    resolve->decided = true;

    QNetworkReply *reply = resolve->reply;
    resolve->reply = nullptr;
    int status = 0;
    bool networkError = false;
    QString networkErrorText;
    if (reply) {
        status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        networkError = reply->error() != QNetworkReply::NoError
            && reply->error() != QNetworkReply::OperationCanceledError;
        networkErrorText = reply->errorString();
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    if (resolve->timer) {
        resolve->timer->stop();
        resolve->timer->disconnect(this);
        resolve->timer->deleteLater();
        resolve->timer = nullptr;
    }

    const bool probeOk = !timedOut && status >= 200 && status < 300;
    if (!probeOk && !resolve->probeDirectTried) {
        resolve->probeDirectTried = true;
        qWarning().noquote()
            << QStringLiteral("快手直播流经系统代理探测失败（%1），改为直连重试")
                   .arg(timedOut ? QStringLiteral("超时")
                                 : (status > 0 ? QStringLiteral("HTTP %1").arg(status)
                                               : QStringLiteral("网络错误")));
        beginKuaishouStreamProbe(resolve);
        return;
    }

    if (timedOut) {
        failKuaishouResolve(
            resolve, QStringLiteral("快手直播录制失败：连接直播间流超时。"));
        return;
    }
    if (status == 403) {
        failKuaishouResolve(
            resolve,
            QStringLiteral("快手直播录制失败：直播间流拒绝访问（HTTP 403，"
                           "可能已下播或链接已失效）。"));
        return;
    }
    if (status >= 400) {
        failKuaishouResolve(
            resolve,
            QStringLiteral("快手直播录制失败：直播间流不可用（HTTP %1，可能已下播）。")
                .arg(status));
        return;
    }
    if (status < 200 || status >= 300) {
        QString reason = networkErrorText;
        const int dash = reason.lastIndexOf(QStringLiteral(" - "));
        if (dash >= 0) {
            reason = reason.mid(dash + 3);
        }
        if (!networkError || reason.isEmpty()) {
            reason = QStringLiteral("无法连接直播间流。");
        }
        failKuaishouResolve(resolve, QStringLiteral("快手直播录制失败：%1").arg(reason));
        return;
    }

    const QString pageUri = resolve->pageUri;
    const QString userId = resolve->userId;
    const QString title = resolve->title;
    const QString streamUri = resolve->streamUri;
    const QString streamKind = resolve->streamKind;
    const QString authorName = resolve->authorName;
    const qint64 pendingId = resolve->pendingId;
    m_kuaishouResolves.remove(resolve);
    delete resolve;

    qInfo().noquote() << QStringLiteral("快手直播间 %1：已解析 %2 流，开始录制")
                             .arg(userId, streamKind);
    const QString resolvedTitle = title.isEmpty()
        ? (authorName.isEmpty() ? QStringLiteral("快手直播 %1").arg(userId)
                                : QStringLiteral("快手直播 %1").arg(authorName))
        : title;
    const StartResult result = startStreamRecording(
        pageUri, resolvedTitle, streamKind == QLatin1String("hls"), streamUri,
        pendingId);
    if (!result.ok) {
        if (!result.duplicate) {
            Telemetry::reportRuntimeError(
                QStringLiteral("recording"), result.error,
                QStringLiteral("pendingId=%1; title=%2; pageUri=%3; userId=%4; streamKind=%5")
                    .arg(pendingId)
                    .arg(resolvedTitle)
                    .arg(pageUri)
                    .arg(userId)
                    .arg(streamKind),
                QString::number(pendingId), QStringLiteral("start_stream"));
        }
        emit recordingFinished(-1, pendingId, false, result.error);
    }
}

void RecordingService::failKuaishouResolve(KuaishouResolve *resolve,
                                           const QString &message)
{
    if (!resolve) {
        return;
    }
    resolve->decided = true;
    const qint64 pendingId = resolve->pendingId;
    m_kuaishouResolves.remove(resolve);

    if (resolve->timer) {
        resolve->timer->stop();
        resolve->timer->disconnect(this);
        resolve->timer->deleteLater();
        resolve->timer = nullptr;
    }
    if (resolve->retryTimer) {
        resolve->retryTimer->stop();
        resolve->retryTimer->disconnect(this);
        resolve->retryTimer->deleteLater();
        resolve->retryTimer = nullptr;
    }
    if (resolve->reply) {
        resolve->reply->disconnect(this);
        resolve->reply->abort();
        resolve->reply->deleteLater();
        resolve->reply = nullptr;
    }
    const QString detail = QStringLiteral(
        "pendingId=%1; phase=%2; pageUri=%3; userId=%4; streamKind=%5; title=%6; retries=%7")
        .arg(pendingId)
        .arg(resolve->phase == KuaishouResolve::Phase::Page ? QStringLiteral("Page")
                                                            : QStringLiteral("Probe"))
        .arg(resolve->pageUri)
        .arg(resolve->userId)
        .arg(resolve->streamKind)
        .arg(resolve->title)
        .arg(resolve->pageRetryCount);
    delete resolve;

    qWarning().noquote() << message;
    Telemetry::reportRuntimeError(
        QStringLiteral("recording"), message, detail, QString::number(pendingId),
        QStringLiteral("resolve"));
    emit recordingFinished(-1, pendingId, false, message);
}

void RecordingService::abortPendingKuaishouResolves()
{
    const QList<KuaishouResolve *> resolves = m_kuaishouResolves.values();
    for (KuaishouResolve *resolve : resolves) {
        if (!resolve) {
            continue;
        }
        resolve->decided = true;
        m_kuaishouResolves.remove(resolve);
        if (resolve->timer) {
            resolve->timer->stop();
            resolve->timer->disconnect(this);
            resolve->timer->deleteLater();
            resolve->timer = nullptr;
        }
        if (resolve->retryTimer) {
            resolve->retryTimer->stop();
            resolve->retryTimer->disconnect(this);
            resolve->retryTimer->deleteLater();
            resolve->retryTimer = nullptr;
        }
        if (resolve->reply) {
            resolve->reply->disconnect(this);
            resolve->reply->abort();
            resolve->reply->deleteLater();
            resolve->reply = nullptr;
        }
        delete resolve;
    }
}

void RecordingService::beginBilibiliResolve(const QString &pageUri,
                                            const QString &title,
                                            qint64 pendingId)
{
    auto *resolve = new BilibiliResolve;
    resolve->pageUri = pageUri;
    resolve->title = title;
    resolve->roomId = bilibiliRoomIdFromUrl(QUrl(pageUri));
    resolve->pendingId = pendingId;
    m_bilibiliResolves.insert(resolve);
    beginBilibiliInfoRequest(resolve);
}

void RecordingService::beginBilibiliInfoRequest(BilibiliResolve *resolve)
{
    if (!resolve) {
        return;
    }
    resolve->phase = BilibiliResolve::Phase::Info;
    resolve->decided = false;
    resolve->body.clear();

    // b23.tv 短链先跟随跳转拿到最终直播间地址，再请求房间信息接口。
    const bool resolvingShortLink = resolve->roomId.isEmpty();
    const QString requestUrl =
        resolvingShortLink ? resolve->pageUri : bilibiliRoomInfoUrl(resolve->roomId);
    QNetworkRequest request{QUrl(requestUrl)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, browserUserAgent());
    request.setRawHeader(
        "Accept",
        resolvingShortLink
            ? "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8"
            : "application/json, text/plain, */*");
    request.setRawHeader("Accept-Language", "zh-CN,zh;q=0.9");
    request.setRawHeader("Referer", "https://live.bilibili.com/");
    resolve->reply = m_network->get(request);

    resolve->timer = new QTimer(resolve->reply);
    resolve->timer->setSingleShot(true);
    connect(resolve->timer, &QTimer::timeout, this, [this, resolve] {
        finishBilibiliInfo(resolve, true);
    });
    resolve->timer->start(kBilibiliApiTimeoutMs);

    connect(resolve->reply, &QNetworkReply::finished, this, [this, resolve] {
        finishBilibiliInfo(resolve, false);
    });
}

void RecordingService::finishBilibiliInfo(BilibiliResolve *resolve, bool timedOut)
{
    if (!resolve || resolve->decided || resolve->phase != BilibiliResolve::Phase::Info) {
        return;
    }
    resolve->decided = true;

    QNetworkReply *reply = resolve->reply;
    resolve->reply = nullptr;
    QByteArray body;
    QString finalUri = resolve->pageUri;
    int status = 0;
    bool networkError = false;
    QString networkErrorText;
    if (reply) {
        body = reply->readAll();
        if (body.size() > kBilibiliBodyLimitBytes) {
            body.truncate(kBilibiliBodyLimitBytes);
        }
        status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->url().isValid()) {
            finalUri = reply->url().toString();
        }
        networkError = reply->error() != QNetworkReply::NoError
            && reply->error() != QNetworkReply::OperationCanceledError;
        networkErrorText = reply->errorString();
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    if (resolve->timer) {
        resolve->timer->stop();
        resolve->timer->disconnect(this);
        resolve->timer->deleteLater();
        resolve->timer = nullptr;
    }

    if (timedOut) {
        failBilibiliResolve(
            resolve, QStringLiteral("B站直播间解析失败：请求直播间信息超时。"));
        return;
    }
    if (status >= 400) {
        failBilibiliResolve(
            resolve,
            QStringLiteral("B站直播间解析失败：接口返回 HTTP %1（链接可能已失效）。")
                .arg(status));
        return;
    }
    if (networkError && body.isEmpty()) {
        QString reason = networkErrorText;
        // errorString 形如 "Error transferring <url> - <reason>"，去掉 URL。
        const int dash = reason.lastIndexOf(QStringLiteral(" - "));
        if (dash >= 0) {
            reason = reason.mid(dash + 3);
        }
        failBilibiliResolve(
            resolve,
            QStringLiteral("B站直播间解析失败：%1")
                .arg(reason.isEmpty() ? QStringLiteral("网络错误") : reason));
        return;
    }

    if (resolve->roomId.isEmpty()) {
        const QUrl finalUrl(finalUri);
        if (!isBilibiliLiveUrl(finalUrl)) {
            failBilibiliResolve(
                resolve,
                QStringLiteral("B站直播间解析失败：该链接不是有效的B站直播间地址。"));
            return;
        }
        resolve->roomId = bilibiliRoomIdFromUrl(finalUrl);
        beginBilibiliInfoRequest(resolve);
        return;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        failBilibiliResolve(
            resolve, QStringLiteral("B站直播间解析失败：直播间信息格式异常。"));
        return;
    }

    const QJsonObject root = document.object();
    const int code = root.value(QStringLiteral("code")).toInt();
    QString errMsg = root.value(QStringLiteral("msg")).toString().trimmed();
    if (errMsg.isEmpty()) {
        errMsg = root.value(QStringLiteral("message")).toString().trimmed();
    }
    if (code != 0) {
        failBilibiliResolve(
            resolve,
            QStringLiteral("B站直播间解析失败：%1")
                .arg(errMsg.isEmpty() ? QStringLiteral("接口返回错误。") : errMsg));
        return;
    }

    const QJsonObject data = root.value(QStringLiteral("data")).toObject();
    if (data.isEmpty()) {
        failBilibiliResolve(
            resolve,
            QStringLiteral("B站直播间解析失败：未获取到直播间信息，可能房间不存在或链接已失效。"));
        return;
    }

    const qint64 roomId = data.value(QStringLiteral("room_id")).toVariant().toLongLong();
    if (roomId > 0) {
        resolve->roomId = QString::number(roomId);
    }
    resolve->roomTitle = data.value(QStringLiteral("title")).toString().trimmed();

    const int liveStatus = data.value(QStringLiteral("live_status")).toInt();
    if (liveStatus != 1) {
        failBilibiliResolve(
            resolve, QStringLiteral("B站直播间解析失败：当前未开播或直播已结束。"));
        return;
    }
    beginBilibiliPlayInfoRequest(resolve);
}

void RecordingService::beginBilibiliPlayInfoRequest(BilibiliResolve *resolve)
{
    if (!resolve) {
        return;
    }
    resolve->phase = BilibiliResolve::Phase::PlayInfo;
    resolve->decided = false;
    resolve->body.clear();

    QNetworkRequest request{QUrl(bilibiliPlayInfoUrl(resolve->roomId))};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, browserUserAgent());
    request.setRawHeader("Accept", "application/json, text/plain, */*");
    request.setRawHeader("Accept-Language", "zh-CN,zh;q=0.9");
    request.setRawHeader("Referer", "https://live.bilibili.com/");
    resolve->reply = m_network->get(request);

    resolve->timer = new QTimer(resolve->reply);
    resolve->timer->setSingleShot(true);
    connect(resolve->timer, &QTimer::timeout, this, [this, resolve] {
        finishBilibiliPlayInfo(resolve, true);
    });
    resolve->timer->start(kBilibiliApiTimeoutMs);

    connect(resolve->reply, &QNetworkReply::finished, this, [this, resolve] {
        finishBilibiliPlayInfo(resolve, false);
    });
}

void RecordingService::finishBilibiliPlayInfo(BilibiliResolve *resolve, bool timedOut)
{
    if (!resolve || resolve->decided
        || resolve->phase != BilibiliResolve::Phase::PlayInfo) {
        return;
    }
    resolve->decided = true;

    QNetworkReply *reply = resolve->reply;
    resolve->reply = nullptr;
    QByteArray body;
    int status = 0;
    bool networkError = false;
    QString networkErrorText;
    if (reply) {
        body = reply->readAll();
        if (body.size() > kBilibiliBodyLimitBytes) {
            body.truncate(kBilibiliBodyLimitBytes);
        }
        status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        networkError = reply->error() != QNetworkReply::NoError
            && reply->error() != QNetworkReply::OperationCanceledError;
        networkErrorText = reply->errorString();
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    if (resolve->timer) {
        resolve->timer->stop();
        resolve->timer->disconnect(this);
        resolve->timer->deleteLater();
        resolve->timer = nullptr;
    }

    if (timedOut) {
        failBilibiliResolve(
            resolve, QStringLiteral("B站直播间解析失败：请求播放地址超时。"));
        return;
    }
    if (status >= 400) {
        failBilibiliResolve(
            resolve,
            QStringLiteral("B站直播间解析失败：接口返回 HTTP %1（链接可能已失效）。")
                .arg(status));
        return;
    }
    if (networkError && body.isEmpty()) {
        QString reason = networkErrorText;
        const int dash = reason.lastIndexOf(QStringLiteral(" - "));
        if (dash >= 0) {
            reason = reason.mid(dash + 3);
        }
        failBilibiliResolve(
            resolve,
            QStringLiteral("B站直播间解析失败：%1")
                .arg(reason.isEmpty() ? QStringLiteral("网络错误") : reason));
        return;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        failBilibiliResolve(
            resolve, QStringLiteral("B站直播间解析失败：播放地址格式异常。"));
        return;
    }

    const QJsonObject root = document.object();
    const int code = root.value(QStringLiteral("code")).toInt();
    QString errMsg = root.value(QStringLiteral("msg")).toString().trimmed();
    if (errMsg.isEmpty()) {
        errMsg = root.value(QStringLiteral("message")).toString().trimmed();
    }
    if (code != 0) {
        failBilibiliResolve(
            resolve,
            QStringLiteral("B站直播间解析失败：%1")
                .arg(errMsg.isEmpty() ? QStringLiteral("接口返回错误。") : errMsg));
        return;
    }

    const QJsonObject data = root.value(QStringLiteral("data")).toObject();
    if (data.isEmpty()) {
        failBilibiliResolve(
            resolve,
            QStringLiteral("B站直播间解析失败：未获取到播放地址，可能链接已失效。"));
        return;
    }

    const int liveStatus = data.value(QStringLiteral("live_status")).toInt();
    if (liveStatus != 1) {
        failBilibiliResolve(
            resolve, QStringLiteral("B站直播间解析失败：当前未开播或直播已结束。"));
        return;
    }

    const BilibiliStream stream = bilibiliStreamFromPlayInfo(data);
    if (stream.uri.isEmpty()) {
        failBilibiliResolve(
            resolve,
            QStringLiteral("B站直播间解析失败：暂未找到可用直播流，可能主播尚未推流。"));
        return;
    }

    resolve->streamUri = stream.uri;
    resolve->streamKind = stream.kind;
    beginBilibiliStreamProbe(resolve);
}

void RecordingService::beginBilibiliStreamProbe(BilibiliResolve *resolve)
{
    if (!resolve) {
        return;
    }
    resolve->phase = BilibiliResolve::Phase::Probe;
    resolve->decided = false;
    resolve->body.clear();

    QNetworkRequest request{QUrl(resolve->streamUri)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, browserUserAgent());
    request.setRawHeader("Accept", "*/*");
    request.setRawHeader("Range", "bytes=0-4095");
    request.setRawHeader("Referer", "https://live.bilibili.com/");
    QNetworkAccessManager *network =
        resolve->probeDirectTried ? m_directNetwork : m_network;
    resolve->reply = network->get(request);

    resolve->timer = new QTimer(resolve->reply);
    resolve->timer->setSingleShot(true);
    connect(resolve->timer, &QTimer::timeout, this, [this, resolve] {
        finishBilibiliStreamProbe(resolve, true);
    });
    resolve->timer->start(kBilibiliProbeTimeoutMs);

    // 直播流不会自行结束，拿到响应头即可判断流是否可播放。
    connect(resolve->reply, &QNetworkReply::metaDataChanged, this,
            [this, resolve] {
                if (resolve->decided || !resolve->reply) {
                    return;
                }
                const int status =
                    resolve->reply
                        ->attribute(QNetworkRequest::HttpStatusCodeAttribute)
                        .toInt();
                if ((status >= 200 && status < 300) || status >= 400) {
                    finishBilibiliStreamProbe(resolve, false);
                }
            });
    connect(resolve->reply, &QNetworkReply::finished, this, [this, resolve] {
        finishBilibiliStreamProbe(resolve, false);
    });
}

void RecordingService::finishBilibiliStreamProbe(BilibiliResolve *resolve,
                                                 bool timedOut)
{
    if (!resolve || resolve->decided
        || resolve->phase != BilibiliResolve::Phase::Probe) {
        return;
    }
    resolve->decided = true;

    QNetworkReply *reply = resolve->reply;
    resolve->reply = nullptr;
    int status = 0;
    bool networkError = false;
    QString networkErrorText;
    if (reply) {
        status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        networkError = reply->error() != QNetworkReply::NoError
            && reply->error() != QNetworkReply::OperationCanceledError;
        networkErrorText = reply->errorString();
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    if (resolve->timer) {
        resolve->timer->stop();
        resolve->timer->disconnect(this);
        resolve->timer->deleteLater();
        resolve->timer = nullptr;
    }

    const bool probeOk = !timedOut && status >= 200 && status < 300;
    if (!probeOk && !resolve->probeDirectTried) {
        resolve->probeDirectTried = true;
        qWarning().noquote()
            << QStringLiteral("B站直播流经系统代理探测失败（%1），改为直连重试")
                   .arg(timedOut ? QStringLiteral("超时")
                                 : (status > 0 ? QStringLiteral("HTTP %1").arg(status)
                                               : QStringLiteral("网络错误")));
        beginBilibiliStreamProbe(resolve);
        return;
    }

    if (timedOut) {
        failBilibiliResolve(
            resolve, QStringLiteral("B站直播录制失败：连接直播间流超时。"));
        return;
    }
    if (status == 403) {
        failBilibiliResolve(
            resolve,
            QStringLiteral("B站直播录制失败：直播间流拒绝访问（HTTP 403，"
                           "可能已下播或链接已失效）。"));
        return;
    }
    if (status >= 400) {
        failBilibiliResolve(
            resolve,
            QStringLiteral("B站直播录制失败：直播间流不可用（HTTP %1，可能已下播）。")
                .arg(status));
        return;
    }
    if (status < 200 || status >= 300) {
        QString reason = networkErrorText;
        const int dash = reason.lastIndexOf(QStringLiteral(" - "));
        if (dash >= 0) {
            reason = reason.mid(dash + 3);
        }
        if (!networkError || reason.isEmpty()) {
            reason = QStringLiteral("无法连接直播间流。");
        }
        failBilibiliResolve(resolve, QStringLiteral("B站直播录制失败：%1").arg(reason));
        return;
    }

    const QString pageUri = resolve->pageUri;
    const QString roomId = resolve->roomId;
    const QString title = resolve->title;
    const QString roomTitle = resolve->roomTitle;
    const QString streamUri = resolve->streamUri;
    const QString streamKind = resolve->streamKind;
    const qint64 pendingId = resolve->pendingId;
    m_bilibiliResolves.remove(resolve);
    delete resolve;

    qInfo().noquote() << QStringLiteral("B站直播间 %1：已解析 %2 流，开始录制")
                             .arg(roomId, streamKind);
    const QString resolvedTitle = title.isEmpty()
        ? (roomTitle.isEmpty() ? QStringLiteral("B站直播 %1").arg(roomId)
                               : QStringLiteral("B站直播 %1").arg(roomTitle))
        : title;
    // B站 CDN 会校验浏览器 User-Agent / Referer，默认 ffmpeg UA 会被拒绝（HTTP 403）。
    const StartResult result = startStreamRecording(
        pageUri, resolvedTitle, streamKind == QLatin1String("hls"), streamUri,
        pendingId, browserUserAgent(), QStringLiteral("https://live.bilibili.com/"));
    if (!result.ok) {
        if (!result.duplicate) {
            Telemetry::reportRuntimeError(
                QStringLiteral("recording"), result.error,
                QStringLiteral("pendingId=%1; title=%2; pageUri=%3; roomId=%4; streamKind=%5")
                    .arg(pendingId)
                    .arg(resolvedTitle)
                    .arg(pageUri)
                    .arg(roomId)
                    .arg(streamKind),
                QString::number(pendingId), QStringLiteral("start_stream"));
        }
        emit recordingFinished(-1, pendingId, false, result.error);
    }
}

void RecordingService::failBilibiliResolve(BilibiliResolve *resolve,
                                           const QString &message)
{
    if (!resolve) {
        return;
    }
    resolve->decided = true;
    const qint64 pendingId = resolve->pendingId;
    m_bilibiliResolves.remove(resolve);

    if (resolve->timer) {
        resolve->timer->stop();
        resolve->timer->disconnect(this);
        resolve->timer->deleteLater();
        resolve->timer = nullptr;
    }
    if (resolve->reply) {
        resolve->reply->disconnect(this);
        resolve->reply->abort();
        resolve->reply->deleteLater();
        resolve->reply = nullptr;
    }
    const QString phaseName = resolve->phase == BilibiliResolve::Phase::Info
        ? QStringLiteral("Info")
        : (resolve->phase == BilibiliResolve::Phase::PlayInfo
               ? QStringLiteral("PlayInfo")
               : QStringLiteral("Probe"));
    const QString detail = QStringLiteral(
        "pendingId=%1; phase=%2; pageUri=%3; roomId=%4; roomTitle=%5; streamKind=%6; title=%7")
        .arg(pendingId)
        .arg(phaseName)
        .arg(resolve->pageUri)
        .arg(resolve->roomId)
        .arg(resolve->roomTitle)
        .arg(resolve->streamKind)
        .arg(resolve->title);
    delete resolve;

    qWarning().noquote() << message;
    Telemetry::reportRuntimeError(
        QStringLiteral("recording"), message, detail, QString::number(pendingId),
        QStringLiteral("resolve"));
    emit recordingFinished(-1, pendingId, false, message);
}

void RecordingService::abortPendingBilibiliResolves()
{
    const QList<BilibiliResolve *> resolves = m_bilibiliResolves.values();
    for (BilibiliResolve *resolve : resolves) {
        if (!resolve) {
            continue;
        }
        resolve->decided = true;
        m_bilibiliResolves.remove(resolve);
        if (resolve->timer) {
            resolve->timer->stop();
            resolve->timer->disconnect(this);
            resolve->timer->deleteLater();
            resolve->timer = nullptr;
        }
        if (resolve->reply) {
            resolve->reply->disconnect(this);
            resolve->reply->abort();
            resolve->reply->deleteLater();
            resolve->reply = nullptr;
        }
        delete resolve;
    }
}

RecordingService::StartResult RecordingService::startStreamRecording(
    const QString &sourceUri, const QString &title, bool forceHls,
    const QString &inputUri, qint64 pendingId, const QString &userAgent,
    const QString &referer, const QString &requestedUri)
{
    StartResult result;
    if (!m_repository || !m_repository->isOpen()) {
        result.error = QStringLiteral("本地数据库不可用，无法开始录制。");
        return result;
    }
    if (!m_configStore) {
        result.error = QStringLiteral("配置未加载，无法开始录制。");
        return result;
    }

    // 解析/探测完成后可能收敛到与已有任务相同的规范地址（如抖音短链与
    // 直播间页地址），落库前再检查一次，避免创建第二个录制任务。
    qint64 duplicateSourceId = -1;
    qint64 duplicatePendingId = -1;
    if (hasActiveDuplicate(sourceUri, &duplicateSourceId, &duplicatePendingId)) {
        result.duplicate = true;
        result.sourceId = duplicateSourceId;
        result.pendingId = duplicatePendingId;
        result.error = QStringLiteral("该地址已在录制或下载中，请勿重复添加。");
        return result;
    }

    const AppConfig config = m_configStore->config();
    QString ffmpeg = config.recording.ffmpegPath.trimmed();
    if (!ffmpeg.isEmpty()) {
        const QFileInfo info(ffmpeg);
        if (!info.isFile() || !info.isExecutable()) {
            result.error = QStringLiteral("配置中的 ffmpeg 路径无效：%1").arg(ffmpeg);
            return result;
        }
        ffmpeg = info.absoluteFilePath();
    } else {
        ffmpeg = FfmpegLocator::ffmpegPath();
    }
    if (ffmpeg.isEmpty()) {
        result.error = QStringLiteral(
            "未找到 ffmpeg。请重新安装应用，或设置 LIVEMIX_FFMPEG_DIR 指向包含 ffmpeg 的目录。");
        return result;
    }

    const QString resolvedTitle = deriveTitle(sourceUri, title);
    QString outputDir;
    QString dirError;
    if (!prepareOutputDirectory(config.storage.recordingDir, resolvedTitle, &outputDir,
                                &dirError)) {
        result.error = dirError;
        return result;
    }

    const QString playlistPath = QDir(outputDir).filePath(QStringLiteral("index.m3u8"));
    const QString segmentPattern =
        QDir(outputDir).filePath(QStringLiteral("segment_%05d.ts"));
    const qint64 startedAtMs = QDateTime::currentMSecsSinceEpoch();

    QString dbError;
    const RecordingHandle handle = m_repository->createRecordingSource(
        resolvedTitle, sourceUri, playlistPath, startedAtMs, QStringLiteral("hls"),
        &dbError);
    if (handle.sourceId < 0 || handle.sessionId < 0) {
        QDir(outputDir).removeRecursively();
        result.error = dbError.isEmpty() ? QStringLiteral("无法创建录制记录。") : dbError;
        return result;
    }

    auto *job = new Job;
    job->mode = Job::Mode::Stream;
    job->sourceId = handle.sourceId;
    job->sessionId = handle.sessionId;
    job->sourceUri = sourceUri;
    job->requestedUri =
        requestedUri.trimmed().isEmpty() ? sourceUri : requestedUri.trimmed();
    job->title = resolvedTitle;
    job->outputDir = outputDir;
    job->outputPath = playlistPath;
    job->startedAtMs = startedAtMs;
    m_jobs.insert(job->sourceId, job);

    job->logFile = new QFile(QDir(outputDir).filePath(QStringLiteral("ffmpeg.log")));
    if (!job->logFile->open(QIODevice::WriteOnly | QIODevice::Append)) {
        qWarning() << "Unable to open ffmpeg log:" << job->logFile->errorString();
        delete job->logFile;
        job->logFile = nullptr;
    }

    // sourceUri 是写入视频库的原始页面地址；抖音等平台的真实流地址带签名，
    // 只用于 ffmpeg 输入，避免把会过期的地址暴露给用户。
    const QString effectiveInput =
        inputUri.trimmed().isEmpty() ? sourceUri : inputUri.trimmed();

    QStringList args;
    args << QStringLiteral("-hide_banner")
         << QStringLiteral("-y")
         << QStringLiteral("-loglevel") << QStringLiteral("warning")
         << QStringLiteral("-progress") << QStringLiteral("pipe:1")
         << QStringLiteral("-nostats");

    if (config.recording.reconnect && isHttpUrl(effectiveInput)) {
        args << QStringLiteral("-reconnect") << QStringLiteral("1")
             << QStringLiteral("-reconnect_streamed") << QStringLiteral("1")
             << QStringLiteral("-reconnect_delay_max")
             << QString::number(config.recording.reconnectDelayMaxSeconds);
    }

    if (forceHls) {
        args << QStringLiteral("-f") << QStringLiteral("hls");
    }
    if (!userAgent.isEmpty()) {
        args << QStringLiteral("-user_agent") << userAgent;
    }
    if (!referer.isEmpty()) {
        args << QStringLiteral("-referer") << referer;
    }
    args << QStringLiteral("-i") << effectiveInput
         << QStringLiteral("-c") << QStringLiteral("copy")
         << QStringLiteral("-f") << QStringLiteral("hls")
         << QStringLiteral("-hls_time") << QString::number(config.recording.segmentSeconds)
         << QStringLiteral("-hls_playlist_type") << QStringLiteral("event")
         << QStringLiteral("-hls_segment_filename") << segmentPattern
         << playlistPath;

    if (job->logFile) {
        job->logFile->write(QStringLiteral("ffmpeg: %1\nargs: %2\n\n")
                                .arg(ffmpeg, args.join(QLatin1Char(' ')))
                                .toUtf8());
        job->logFile->flush();
    }

    auto *process = new QProcess(this);
    job->process = process;
    process->setProgram(ffmpeg);
    process->setArguments(args);
    process->setProcessChannelMode(QProcess::SeparateChannels);
#ifdef Q_OS_WIN
    process->setCreateProcessArgumentsModifier(
        [](QProcess::CreateProcessArguments *arguments) {
            arguments->flags |= CREATE_NO_WINDOW;
        });
#endif

    const qint64 sourceId = job->sourceId;
    connect(process, &QProcess::readyReadStandardOutput, this, [this, sourceId] {
        if (Job *current = findJob(sourceId)) {
            handleStandardOutput(current);
        }
    });
    connect(process, &QProcess::readyReadStandardError, this, [this, sourceId] {
        if (Job *current = findJob(sourceId)) {
            handleStandardError(current);
        }
    });
    connect(process, &QProcess::errorOccurred, this,
            [this, sourceId](QProcess::ProcessError processError) {
                if (processError != QProcess::FailedToStart) {
                    return;
                }
                Job *current = findJob(sourceId);
                if (!current) {
                    return;
                }
                const QString message = current->process
                    ? QStringLiteral("无法启动 ffmpeg：%1").arg(current->process->errorString())
                    : QStringLiteral("无法启动 ffmpeg。");
                finalize(current, false, message);
            });
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, sourceId](int exitCode, QProcess::ExitStatus exitStatus) {
                if (Job *current = findJob(sourceId)) {
                    handleFinished(current, exitCode, exitStatus);
                }
            });

    emit sourceAdded(handle.sourceId, pendingId);
    process->start();

    result.ok = true;
    result.sourceId = handle.sourceId;
    result.sessionId = handle.sessionId;
    return result;
}

void RecordingService::startDownloadJob(const QString &sourceUri, const QString &title,
                                        qint64 pendingId)
{
    if (!m_repository || !m_repository->isOpen() || !m_configStore) {
        const QString message = QStringLiteral("本地数据库或配置不可用，无法下载。");
        Telemetry::reportRuntimeError(
            QStringLiteral("recording"), message,
            QStringLiteral("pendingId=%1; title=%2").arg(pendingId).arg(title),
            QString::number(pendingId), QStringLiteral("start_download"));
        emit recordingFinished(-1, pendingId, false, message);
        return;
    }

    const AppConfig config = m_configStore->config();
    const QString resolvedTitle = deriveTitle(sourceUri, title);
    QString outputDir;
    QString dirError;
    if (!prepareOutputDirectory(config.storage.recordingDir, resolvedTitle, &outputDir,
                                &dirError)) {
        Telemetry::reportRuntimeError(
            QStringLiteral("recording"), dirError,
            QStringLiteral("pendingId=%1; title=%2; recordingDir=%3")
                .arg(pendingId)
                .arg(resolvedTitle, config.storage.recordingDir),
            QString::number(pendingId), QStringLiteral("start_download"));
        emit recordingFinished(-1, pendingId, false, dirError);
        return;
    }

    const QString finalPath = QDir(outputDir).filePath(downloadFileName(sourceUri));
    const QString tempPath = finalPath + QStringLiteral(".part");
    const qint64 startedAtMs = QDateTime::currentMSecsSinceEpoch();

    QString dbError;
    const RecordingHandle handle = m_repository->createRecordingSource(
        resolvedTitle, sourceUri, finalPath, startedAtMs, QStringLiteral("mp4"),
        &dbError);
    if (handle.sourceId < 0 || handle.sessionId < 0) {
        QDir(outputDir).removeRecursively();
        const QString message = dbError.isEmpty()
            ? QStringLiteral("无法创建下载记录。")
            : dbError;
        Telemetry::reportRuntimeError(
            QStringLiteral("recording"), message,
            QStringLiteral("pendingId=%1; title=%2; outputUrl=%3")
                .arg(pendingId)
                .arg(resolvedTitle)
                .arg(QUrl(sourceUri).adjusted(QUrl::RemoveQuery | QUrl::RemoveUserInfo).toString()),
            QString::number(pendingId), QStringLiteral("start_download"));
        emit recordingFinished(-1, pendingId, false, message);
        return;
    }

    auto *job = new Job;
    job->mode = Job::Mode::Download;
    job->sourceId = handle.sourceId;
    job->sessionId = handle.sessionId;
    job->sourceUri = sourceUri;
    job->requestedUri = sourceUri;
    job->title = resolvedTitle;
    job->outputDir = outputDir;
    job->outputPath = finalPath;
    job->tempPath = tempPath;
    job->startedAtMs = startedAtMs;
    m_jobs.insert(job->sourceId, job);

    emit sourceAdded(job->sourceId, pendingId);

    job->downloadFile = new QFile(tempPath);
    if (!job->downloadFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        finalize(job, false,
                 QStringLiteral("下载失败：无法写入文件（%1）")
                     .arg(job->downloadFile->errorString()));
        return;
    }

    QNetworkRequest request{QUrl(sourceUri)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("LiveMixStudio/1.0"));
    request.setRawHeader("Accept", "*/*");
    job->reply = m_network->get(request);

    const qint64 sourceId = job->sourceId;
    job->idleTimer = new QTimer(this);
    job->idleTimer->setSingleShot(true);
    connect(job->idleTimer, &QTimer::timeout, this, [this, sourceId] {
        Job *current = findJob(sourceId);
        if (!current) {
            return;
        }
        current->downloadTimedOut = true;
        if (current->reply) {
            current->reply->abort();
        }
    });
    job->idleTimer->start(kDownloadIdleTimeoutMs);

    connect(job->reply, &QNetworkReply::readyRead, this, [this, sourceId] {
        if (Job *current = findJob(sourceId)) {
            handleDownloadReadyRead(current);
        }
    });
    connect(job->reply, &QNetworkReply::downloadProgress, this,
            [this, sourceId](qint64, qint64 total) {
                if (Job *current = findJob(sourceId)) {
                    current->totalBytes = total;
                }
            });
    connect(job->reply, &QNetworkReply::finished, this, [this, sourceId] {
        if (Job *current = findJob(sourceId)) {
            handleDownloadFinished(current);
        }
    });
}

void RecordingService::handleDownloadReadyRead(Job *job)
{
    if (!job || !job->reply || !job->downloadFile) {
        return;
    }
    if (job->idleTimer) {
        job->idleTimer->start(kDownloadIdleTimeoutMs);
    }

    const QByteArray chunk = job->reply->readAll();
    if (chunk.isEmpty()) {
        return;
    }
    if (job->downloadFile->write(chunk) != chunk.size()) {
        job->writeError = QStringLiteral("写入下载文件失败：%1")
                              .arg(job->downloadFile->errorString());
        job->reply->abort();
        return;
    }
    job->receivedBytes += chunk.size();

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - job->lastProgressMs >= kProgressIntervalMs) {
        job->lastProgressMs = now;
        emit downloadProgress(job->sourceId, job->receivedBytes, job->totalBytes);
    }
}

void RecordingService::handleDownloadFinished(Job *job)
{
    if (!job || job->finalized) {
        return;
    }
    if (job->idleTimer) {
        job->idleTimer->stop();
    }

    QNetworkReply *reply = job->reply;
    job->reply = nullptr;
    int status = 0;
    bool networkOk = false;
    QString networkError;
    if (reply) {
        status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        networkOk = reply->error() == QNetworkReply::NoError;
        networkError = reply->errorString();
        reply->disconnect(this);
        reply->deleteLater();
    }
    if (job->downloadFile) {
        job->downloadFile->flush();
        job->downloadFile->close();
    }

    emit downloadProgress(job->sourceId, job->receivedBytes, job->totalBytes);

    if (job->stopRequested) {
        finalize(job, false, QStringLiteral("下载已取消"));
        return;
    }
    if (job->downloadTimedOut) {
        finalize(job, false, QStringLiteral("下载失败：连接超时，请检查网络或链接。"));
        return;
    }
    if (!job->writeError.isEmpty()) {
        finalize(job, false, job->writeError);
        return;
    }
    if (!networkOk || status < 200 || status >= 300) {
        finalize(job, false,
                 QStringLiteral("下载失败：%1").arg(downloadErrorText(status, networkError)));
        return;
    }

    const QFileInfo fileInfo(job->tempPath);
    if (!fileInfo.exists() || fileInfo.size() <= 0) {
        finalize(job, false, QStringLiteral("下载失败：未收到有效文件内容。"));
        return;
    }
    if (job->totalBytes > 0 && fileInfo.size() != job->totalBytes) {
        finalize(job, false,
                 QStringLiteral("下载失败：文件不完整（%1 / %2 字节）。")
                     .arg(fileInfo.size())
                     .arg(job->totalBytes));
        return;
    }

    const ProbeInfo probe = MediaProbe::probe(job->tempPath);
    if (!probe.ok) {
        finalize(job, false,
                 QStringLiteral("下载完成但无法识别视频：%1").arg(probe.error));
        return;
    }
    job->probe = probe;

    const AudioProbeInfo audio = audioInfoFromProbe(probe);
    if (!audio.hasAudio) {
        finishDownloadFile(
            job, false,
            QStringLiteral("下载完成（源文件没有音频轨）"),
            QStringLiteral("源文件没有音频轨，无法进行语音转写。"));
        return;
    }
    if (audio.codec != QLatin1String("aac")) {
        beginAudioNormalization(job);
        return;
    }
    finishDownloadFile(job, false, QStringLiteral("下载完成"));
}

void RecordingService::beginAudioNormalization(Job *job)
{
    if (!job || job->finalized) {
        return;
    }

    const AppConfig config = m_configStore->config();
    QString ffmpeg = config.recording.ffmpegPath.trimmed();
    if (!ffmpeg.isEmpty()) {
        const QFileInfo info(ffmpeg);
        if (!info.isFile() || !info.isExecutable()) {
            ffmpeg.clear();
        } else {
            ffmpeg = info.absoluteFilePath();
        }
    }
    if (ffmpeg.isEmpty()) {
        ffmpeg = FfmpegLocator::ffmpegPath();
    }
    if (ffmpeg.isEmpty()) {
        finishDownloadFile(
            job, false, QStringLiteral("下载完成（音频格式转换失败）"),
            QStringLiteral("音频格式转换失败，部分播放器可能无声。"));
        return;
    }

    job->normalizedTempPath = job->outputPath + QStringLiteral(".normalizing.mp4");
    QFile::remove(job->normalizedTempPath);

    const QStringList args = {
        QStringLiteral("-y"),
        QStringLiteral("-nostdin"),
        QStringLiteral("-hide_banner"),
        QStringLiteral("-loglevel"),
        QStringLiteral("error"),
        QStringLiteral("-i"),
        job->tempPath,
        QStringLiteral("-map"),
        QStringLiteral("0:v:0"),
        QStringLiteral("-map"),
        QStringLiteral("0:a:0"),
        QStringLiteral("-c:v"),
        QStringLiteral("copy"),
        QStringLiteral("-c:a"),
        QStringLiteral("aac"),
        QStringLiteral("-b:a"),
        QStringLiteral("128k"),
        QStringLiteral("-movflags"),
        QStringLiteral("+faststart"),
        job->normalizedTempPath,
    };

    auto *process = new QProcess(this);
    job->normalizeProcess = process;
    process->setProgram(ffmpeg);
    process->setArguments(args);
#ifdef Q_OS_WIN
    process->setCreateProcessArgumentsModifier(
        [](QProcess::CreateProcessArguments *arguments) {
            arguments->flags |= CREATE_NO_WINDOW;
        });
#endif

    const qint64 sourceId = job->sourceId;
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, sourceId](int exitCode, QProcess::ExitStatus exitStatus) {
                Job *current = findJob(sourceId);
                if (!current || current->finalized) {
                    return;
                }
                QProcess *finishedProcess = current->normalizeProcess;
                current->normalizeProcess = nullptr;
                if (finishedProcess) {
                    finishedProcess->deleteLater();
                }
                if (current->stopRequested) {
                    QFile::remove(current->normalizedTempPath);
                    finalize(current, false, QStringLiteral("下载已取消"));
                    return;
                }
                const bool ok = exitStatus == QProcess::NormalExit && exitCode == 0
                    && QFileInfo(current->normalizedTempPath).size() > 0;
                if (ok) {
                    finishDownloadFile(current, true,
                                       QStringLiteral("下载完成（音频已转换为 AAC）"));
                } else {
                    qWarning() << "Audio normalization failed for" << current->tempPath;
                    Telemetry::reportDegraded(
                        QStringLiteral("recording"),
                        QStringLiteral("下载视频音频归一化失败"),
                        QStringLiteral("tempPath=%1; exitCode=%2; exitStatus=%3; "
                                       "normalizedPath=%4")
                            .arg(current->tempPath)
                            .arg(exitCode)
                            .arg(exitStatus == QProcess::NormalExit
                                     ? QStringLiteral("NormalExit")
                                     : QStringLiteral("CrashExit"))
                            .arg(current->normalizedTempPath),
                        QString::number(current->sourceId), QStringLiteral("normalize"));
                    QFile::remove(current->normalizedTempPath);
                    finishDownloadFile(
                        current, false, QStringLiteral("下载完成（音频格式转换失败）"),
                        QStringLiteral("音频格式转换失败，部分播放器可能无声。"));
                }
            });
    connect(process, &QProcess::errorOccurred, this,
            [this, sourceId](QProcess::ProcessError processError) {
                if (processError != QProcess::FailedToStart) {
                    return;
                }
                Job *current = findJob(sourceId);
                if (!current || current->finalized) {
                    return;
                }
                QProcess *failedProcess = current->normalizeProcess;
                current->normalizeProcess = nullptr;
                if (failedProcess) {
                    failedProcess->deleteLater();
                }
                QFile::remove(current->normalizedTempPath);
                finishDownloadFile(
                    current, false, QStringLiteral("下载完成（音频格式转换失败）"),
                    QStringLiteral("音频格式转换失败，部分播放器可能无声。"));
            });

    emit downloadProgress(job->sourceId, job->receivedBytes, job->totalBytes);
    emit downloadStatus(job->sourceId, QStringLiteral("DL · 转换音频…"));
    process->start();
}

void RecordingService::finishDownloadFile(Job *job, bool normalized,
                                          const QString &message,
                                          const QString &warning)
{
    if (!job || job->finalized) {
        return;
    }
    const QString sourcePath = normalized ? job->normalizedTempPath : job->tempPath;
    QFile::remove(job->outputPath);
    if (!QFile::rename(sourcePath, job->outputPath)) {
        finalize(job, false, QStringLiteral("保存下载文件失败：%1").arg(job->outputPath));
        return;
    }
    if (normalized) {
        QFile::remove(job->tempPath);
    }
    job->warning = warning;
    if (!warning.isEmpty()) {
        Telemetry::reportDegraded(
            QStringLiteral("recording"), warning,
            QStringLiteral("sourceId=%1; title=%2; tempPath=%3; normalized=%4")
                .arg(job->sourceId)
                .arg(job->title, job->tempPath,
                     normalized ? QStringLiteral("true") : QStringLiteral("false")),
            QString::number(job->sourceId), QStringLiteral("download_finish"));
    }
    finalize(job, true, message);
}

bool RecordingService::stopRecording(qint64 sourceId)
{
    Job *job = findJob(sourceId);
    if (!job) {
        return false;
    }
    if (job->stopRequested) {
        return true;
    }
    job->stopRequested = true;

    if (job->mode == Job::Mode::Download) {
        // abort()/kill() 可能同步触发 finished 回调并销毁 job，先取出指针。
        QNetworkReply *reply = job->reply;
        QProcess *normalizer = job->normalizeProcess;
        if (normalizer && normalizer->state() != QProcess::NotRunning) {
            normalizer->kill();
        }
        if (reply) {
            reply->abort();
        }
        return true;
    }

    if (job->process && job->process->state() != QProcess::NotRunning) {
        job->process->write("q\n");
    }

    const int timeoutMs = m_configStore
        ? qBound(1000, m_configStore->config().recording.stopTimeoutMs, 60000)
        : 8000;
    QTimer::singleShot(timeoutMs, this, [this, sourceId] {
        Job *current = findJob(sourceId);
        if (current && current->process
            && current->process->state() != QProcess::NotRunning) {
            current->process->kill();
        }
    });
    return true;
}

bool RecordingService::isRecording(qint64 sourceId) const
{
    return m_jobs.contains(sourceId);
}

void RecordingService::stopAllAndWait(int timeoutMs)
{
    abortPendingProbes();
    abortPendingDouyinResolves();
    abortPendingWechatChannelsResolves();
    abortPendingKuaishouResolves();
    abortPendingBilibiliResolves();

    const QList<qint64> ids = m_jobs.keys();
    for (qint64 id : ids) {
        stopRecording(id);
    }

    QElapsedTimer timer;
    timer.start();
    for (qint64 id : ids) {
        Job *job = findJob(id);
        if (!job) {
            continue;
        }
        if (job->mode == Job::Mode::Download) {
            if (job->normalizeProcess
                && job->normalizeProcess->state() != QProcess::NotRunning) {
                const int remaining = timeoutMs - static_cast<int>(timer.elapsed());
                if (remaining <= 0
                    || !job->normalizeProcess->waitForFinished(remaining)) {
                    job->normalizeProcess->kill();
                    job->normalizeProcess->waitForFinished(1000);
                }
            }
            if (Job *current = findJob(id)) {
                finalize(current, false, QStringLiteral("应用退出，下载已中断。"));
            }
            continue;
        }

        if (!job->process) {
            continue;
        }
        const int remaining = timeoutMs - static_cast<int>(timer.elapsed());
        if (job->process->state() != QProcess::NotRunning) {
            if (remaining <= 0 || !job->process->waitForFinished(remaining)) {
                job->process->kill();
                job->process->waitForFinished(1000);
            }
        }
        if (Job *current = findJob(id)) {
            const int exitCode = current->process ? current->process->exitCode() : -1;
            const QProcess::ExitStatus exitStatus =
                current->process ? current->process->exitStatus() : QProcess::CrashExit;
            handleFinished(current, exitCode, exitStatus);
        }
    }
}

void RecordingService::shutdown()
{
    stopAllAndWait();
}

RecordingService::Job *RecordingService::findJob(qint64 sourceId) const
{
    return m_jobs.value(sourceId, nullptr);
}

bool RecordingService::hasActiveDuplicate(const QString &sourceUri,
                                          qint64 *sourceId, qint64 *pendingId) const
{
    const QString target = sourceUri.trimmed();
    const auto matches = [&target](const QString &uri) {
        return !uri.isEmpty() && uri.trimmed() == target;
    };

    for (auto it = m_jobs.constBegin(); it != m_jobs.constEnd(); ++it) {
        const Job *job = it.value();
        if (!job) {
            continue;
        }
        if (matches(job->sourceUri) || matches(job->requestedUri)) {
            if (sourceId) {
                *sourceId = job->sourceId;
            }
            return true;
        }
    }

    for (const Probe *probe : m_probes) {
        if (probe && matches(probe->uri)) {
            if (pendingId) {
                *pendingId = probe->pendingId;
            }
            return true;
        }
    }
    for (const DouyinResolve *resolve : m_douyinResolves) {
        if (resolve && matches(resolve->pageUri)) {
            if (pendingId) {
                *pendingId = resolve->pendingId;
            }
            return true;
        }
    }
    for (const WechatChannelsResolve *resolve : m_wechatChannelsResolves) {
        if (resolve && matches(resolve->pageUri)) {
            if (pendingId) {
                *pendingId = resolve->pendingId;
            }
            return true;
        }
    }
    for (const KuaishouResolve *resolve : m_kuaishouResolves) {
        if (resolve && matches(resolve->pageUri)) {
            if (pendingId) {
                *pendingId = resolve->pendingId;
            }
            return true;
        }
    }
    for (const BilibiliResolve *resolve : m_bilibiliResolves) {
        if (resolve && matches(resolve->pageUri)) {
            if (pendingId) {
                *pendingId = resolve->pendingId;
            }
            return true;
        }
    }
    return false;
}

void RecordingService::handleStandardOutput(Job *job)
{
    if (!job || !job->process) {
        return;
    }
    job->stdoutBuffer.append(job->process->readAllStandardOutput());

    int newline = -1;
    while ((newline = job->stdoutBuffer.indexOf('\n')) >= 0) {
        QByteArray line = job->stdoutBuffer.left(newline).trimmed();
        job->stdoutBuffer.remove(0, newline + 1);
        if (line.isEmpty()) {
            continue;
        }

        const int equals = line.indexOf('=');
        if (equals <= 0) {
            continue;
        }
        const QByteArray key = line.left(equals);
        const QByteArray value = line.mid(equals + 1);

        if (key == "out_time_us" || key == "out_time_ms") {
            bool ok = false;
            const qint64 microseconds = value.toLongLong(&ok);
            if (!ok) {
                continue;
            }
            const qint64 milliseconds = microseconds / 1000;
            if (job->firstOutTimeMs < 0) {
                job->firstOutTimeMs = milliseconds;
            }
            job->lastOutTimeMs = milliseconds;
            job->lastDurationMs =
                qMax<qint64>(0, job->lastOutTimeMs - job->firstOutTimeMs);
        } else if (key == "progress") {
            emit recordingProgress(job->sourceId, job->lastDurationMs);
        }
    }
}

void RecordingService::handleStandardError(Job *job)
{
    if (!job || !job->process) {
        return;
    }
    const QByteArray payload = job->process->readAllStandardError();
    if (payload.isEmpty()) {
        return;
    }
    job->stderrTail.append(QString::fromLocal8Bit(payload));
    if (job->stderrTail.size() > kStderrTailLimit) {
        job->stderrTail = job->stderrTail.right(kStderrTailLimit);
    }
    if (job->logFile) {
        job->logFile->write(payload);
    }
}

void RecordingService::handleFinished(Job *job, int exitCode,
                                      QProcess::ExitStatus exitStatus)
{
    if (!job || job->finalized) {
        return;
    }

    handleStandardOutput(job);
    handleStandardError(job);
    job->lastExitCode = exitCode;
    job->lastCrashExit = exitStatus != QProcess::NormalExit;

    const QFileInfo playlistInfo(job->outputPath);
    const bool playlistValid = playlistInfo.isFile() && playlistInfo.size() > 0;

    bool success = false;
    QString message;
    if (exitStatus == QProcess::NormalExit && exitCode == 0 && playlistValid) {
        success = true;
        message = job->stopRequested ? QStringLiteral("录制已停止，文件已保存")
                                     : QStringLiteral("录制完成");
    } else if (job->stopRequested && playlistValid) {
        success = true;
        message = QStringLiteral("录制已停止，文件已保存");
    } else {
        QString reason = lastErrorLine(job->stderrTail);
        if (reason.isEmpty()) {
            reason = QStringLiteral("ffmpeg 退出码 %1").arg(exitCode);
        }
        message = QStringLiteral("录制失败：%1").arg(reason);
    }

    finalize(job, success, message);
}

void RecordingService::finalize(Job *job, bool success, const QString &message)
{
    if (!job || job->finalized) {
        return;
    }
    job->finalized = true;

    if (job->mode == Job::Mode::Stream) {
        if (job->process && job->process->state() != QProcess::NotRunning) {
            job->process->kill();
            job->process->waitForFinished(1000);
        }
        if (job->logFile) {
            job->logFile->flush();
            job->logFile->close();
            delete job->logFile;
            job->logFile = nullptr;
        }
    } else {
        if (job->idleTimer) {
            job->idleTimer->stop();
            job->idleTimer->deleteLater();
            job->idleTimer = nullptr;
        }
        if (job->reply) {
            job->reply->disconnect(this);
            job->reply->abort();
            job->reply->deleteLater();
            job->reply = nullptr;
        }
        if (job->downloadFile) {
            job->downloadFile->flush();
            job->downloadFile->close();
            delete job->downloadFile;
            job->downloadFile = nullptr;
        }
        if (QProcess *normalizer = job->normalizeProcess) {
            job->normalizeProcess = nullptr;
            // 先断开回调，避免 kill/wait 触发的 finished 再次进入 finalize。
            normalizer->disconnect(this);
            if (normalizer->state() != QProcess::NotRunning) {
                normalizer->kill();
                normalizer->waitForFinished(1000);
            }
            normalizer->deleteLater();
        }
        if (!success) {
            if (!job->tempPath.isEmpty()) {
                QFile::remove(job->tempPath);
            }
            if (!job->normalizedTempPath.isEmpty()) {
                QFile::remove(job->normalizedTempPath);
            }
            if (!job->outputPath.isEmpty()) {
                QFile::remove(job->outputPath);
            }
            QDir(job->outputDir).removeRecursively();
        }
    }

    const qint64 finishedAtMs = QDateTime::currentMSecsSinceEpoch();
    qint64 durationMs = 0;
    qint64 sizeBytes = 0;
    if (job->mode == Job::Mode::Stream) {
        durationMs = MediaUtils::hlsPlaylistDurationMs(job->outputPath);
        if (durationMs <= 0) {
            durationMs = job->lastDurationMs;
        }
        if (durationMs <= 0) {
            durationMs = qMax<qint64>(0, finishedAtMs - job->startedAtMs);
        }
        sizeBytes = MediaUtils::directorySize(job->outputDir);
    } else if (success) {
        durationMs = job->probe.durationMs;
        if (durationMs <= 0) {
            const ProbeInfo finalProbe = MediaProbe::probe(job->outputPath);
            if (finalProbe.ok) {
                durationMs = finalProbe.durationMs;
            }
        }
        sizeBytes = QFileInfo(job->outputPath).size();
    }

    QString finalMessage = message;
    QString dbError;
    if (!success && !finalMessage.contains(QStringLiteral("已取消"))
        && !finalMessage.contains(QStringLiteral("应用退出"))
        && !finalMessage.contains(QStringLiteral("下载已中断"))) {
        const QString detail = QStringLiteral(
            "mode=%1; sourceId=%2; sessionId=%3; title=%4; outputPath=%5; "
            "exitCode=%6; crashExit=%7; stderrTail=%8")
            .arg(job->mode == Job::Mode::Stream ? QStringLiteral("stream")
                                                : QStringLiteral("download"))
            .arg(job->sourceId)
            .arg(job->sessionId)
            .arg(job->title)
            .arg(job->outputPath)
            .arg(job->lastExitCode)
            .arg(job->lastCrashExit ? QStringLiteral("true") : QStringLiteral("false"))
            .arg(job->stderrTail.right(1500));
        Telemetry::reportRuntimeError(
            QStringLiteral("recording"), finalMessage, detail,
            QString::number(job->sourceId), QStringLiteral("record"));
    }
    const QString warning = success ? job->warning : QString();
    if (!m_repository->finishRecording(
            job->sourceId, job->sessionId,
            success ? SessionStatus::Completed : SessionStatus::Failed,
            success ? SourceStatus::Ready : SourceStatus::Failed,
            durationMs, sizeBytes, success ? warning : finalMessage, finishedAtMs,
            &dbError)) {
        if (dbError.isEmpty()) {
            dbError = QStringLiteral("数据库更新失败。");
        }
        finalMessage = finalMessage.isEmpty()
            ? dbError
            : finalMessage + QStringLiteral("（%1）").arg(dbError);
        qWarning() << "Failed to persist recording result:" << dbError;
        Telemetry::reportRuntimeError(
            QStringLiteral("persistence"), QStringLiteral("保存录制结果失败"),
            QStringLiteral("sourceId=%1; sessionId=%2; success=%3; error=%4")
                .arg(job->sourceId)
                .arg(job->sessionId)
                .arg(success ? QStringLiteral("true") : QStringLiteral("false"))
                .arg(dbError),
            QString::number(job->sourceId), QStringLiteral("finish_recording"));
    }

    const qint64 sourceId = job->sourceId;
    if (job->process) {
        job->process->disconnect(this);
        job->process->deleteLater();
        job->process = nullptr;
    }
    if (job->mode == Job::Mode::Download) {
        emit downloadProgress(sourceId, job->receivedBytes, job->totalBytes);
    }
    m_jobs.remove(sourceId);
    delete job;

    emit recordingFinished(sourceId, -1, success, finalMessage);
}

QString RecordingService::deriveTitle(const QString &uri, const QString &title)
{
    const QString explicitTitle = title.trimmed();
    if (!explicitTitle.isEmpty()) {
        return explicitTitle;
    }

    const QUrl url(uri);
    QString base;
    if (url.isLocalFile()) {
        base = QFileInfo(url.toLocalFile()).completeBaseName();
    } else {
        base = QFileInfo(url.path()).completeBaseName();
    }
    if (base.isEmpty()) {
        base = QStringLiteral("直播录制");
    }
    return QStringLiteral("%1 %2")
        .arg(QDateTime::currentDateTime().toString(QStringLiteral("MM-dd HH:mm")), base);
}

bool RecordingService::isHttpUrl(const QString &uri)
{
    const QString scheme = QUrl(uri).scheme().toLower();
    return scheme == QLatin1String("http") || scheme == QLatin1String("https");
}
