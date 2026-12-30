#pragma once

// 预置数字人的本地视频缓存。
//
// 预置数字人只内置 resource_id / 名称 / 性别；视频地址在首次使用时通过
// 素材服务 OpenAPI（AK/SK 签名）解析，然后下载到 AppDataLocation 下的
// digital/avatars 目录。后续选择或重新生成时直接复用本地文件，避免重复
// 下载消耗流量；下载完成后同时截取首帧作为形象缩略图。

#include "../data/DigitalData.h"

#include <QString>

#include <functional>

class HttpClient;

namespace Digital {
namespace AvatarCache {

// 本地缓存目录：AppDataLocation/digital/avatars。
QString directory();

// 预置数字人视频与首帧缩略图的缓存路径；avatarId 非法时返回空。
QString videoPath(const QString &avatarId);
QString thumbnailPath(const QString &avatarId);

// 本地已有可用的预置数字人视频。
bool hasVideo(const QString &avatarId);

// 本地已有缓存时，把视频路径、时长、分辨率、体积与缩略图补到 avatar。
// 未下载时保持 avatar 原样。
void applyLocalState(DigitalData::DigitalAvatar *avatar);

// 确保预置数字人视频已在本地：
// 1. 命中缓存直接返回；
// 2. 否则按 resource_id 向素材服务换取签名地址并下载；
// 3. 下载完成后读取时长/分辨率、写入元数据并截取首帧缩略图。
// onProgress / shouldAbort 在调用线程执行，可直接用于工作线程。
bool ensureVideo(HttpClient *http, const DigitalData::DigitalAvatar &avatar,
                 QString *localPath, QString *error,
                 const std::function<void(qint64, qint64)> &onProgress = {},
                 const std::function<bool()> &shouldAbort = {});

} // namespace AvatarCache
} // namespace Digital
