#pragma once

// 数字人口播专用的 BGM 素材客户端。
// 素材服务地址与签名凭证为应用内置常量；这里独立实现签名，避免与
// 直播切片 / 智能口播 / 智能混剪的素材客户端相互影响。

#include <QString>

class HttpClient;

namespace Digital {

struct BgmTrack
{
    QString name;
    QString url;
    qint64 durationMs = 0;
};

class AssetsClient
{
public:
    explicit AssetsClient(HttpClient *http);

    // 随机取一首背景音乐（GET /openapi/assets/v1/bgm/random?limit=1）。
    bool randomBgm(BgmTrack *track, QString *error);

    // 按全局资源 ID 取带签名的下载地址
    // （GET /openapi/assets/v1/resources/:resource_id）。
    bool resourceUrl(const QString &resourceId, QString *url, QString *error);

private:
    HttpClient *m_http = nullptr;
};

} // namespace Digital
