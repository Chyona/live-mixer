#pragma once

// 数字人口播的本地媒体预处理：
// 1. 把上传的正脸视频统一成目标画幅 / 30fps / H.264，满足视频对口型接口
//    对时长、边长与帧率的要求；
// 2. 复刻音色前把任意人声样本转成 MP3，并截到接口允许的时长；
// 3. 长文案分段合成配音后拼接为一条 MP3。

#include <QString>
#include <QStringList>

namespace Digital {
namespace MediaUtils {

// width×height 为目标画幅，采用 cover 裁切；maxSeconds > 0 时只取前 N 秒。
bool normalizeAvatarVideo(const QString &inputPath, const QString &outputPath,
                          int width, int height, int maxSeconds,
                          QString *error);

// 提取/转码为单声道 MP3；maxSeconds > 0 时截断。
bool prepareVoiceSample(const QString &inputPath, const QString &outputPath,
                        int maxSeconds, QString *error);

bool concatAudio(const QStringList &parts, const QString &outputPath,
                 QString *error);

} // namespace MediaUtils
} // namespace Digital
