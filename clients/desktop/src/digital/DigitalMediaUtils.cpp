// 数字人口播本地媒体预处理实现。

#include "DigitalMediaUtils.h"

#include "../media/FfmpegLocator.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>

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

bool runFfmpeg(const QStringList &arguments, int timeoutMs, QString *error)
{
    const QString ffmpeg = FfmpegLocator::ffmpegPath();
    if (ffmpeg.isEmpty()) {
        if (error) {
            *error = QStringLiteral("未找到 ffmpeg，请重新安装应用。");
        }
        return false;
    }
    QProcess process;
    process.setProgram(ffmpeg);
    process.setArguments(arguments);
#ifdef Q_OS_WIN
    process.setCreateProcessArgumentsModifier(
        [](QProcess::CreateProcessArguments *args) {
            args->flags |= CREATE_NO_WINDOW;
        });
#endif
    process.start();
    if (!process.waitForStarted(5000)) {
        if (error) {
            *error = QStringLiteral("无法启动 ffmpeg：%1").arg(process.errorString());
        }
        return false;
    }
    if (!process.waitForFinished(timeoutMs)) {
        process.kill();
        process.waitForFinished(1000);
        if (error) {
            *error = QStringLiteral("ffmpeg 执行超时。");
        }
        return false;
    }
    if (process.exitStatus() != QProcess::NormalExit
        || process.exitCode() != 0) {
        const QString detail =
            QString::fromLocal8Bit(process.readAllStandardError()).trimmed();
        if (error) {
            *error = detail.isEmpty()
                ? QStringLiteral("ffmpeg 执行失败。")
                : detail.right(600);
        }
        return false;
    }
    return true;
}

bool ensureParentDir(const QString &path)
{
    const QFileInfo info(path);
    return QDir().mkpath(info.absolutePath());
}

} // namespace

namespace Digital {
namespace MediaUtils {

bool normalizeAvatarVideo(const QString &inputPath, const QString &outputPath,
                          int width, int height, int maxSeconds,
                          QString *error)
{
    if (!QFileInfo::exists(inputPath)) {
        if (error) {
            *error = QStringLiteral("人像视频文件不存在。");
        }
        return false;
    }
    if (!ensureParentDir(outputPath)) {
        if (error) {
            *error = QStringLiteral("无法创建视频临时目录。");
        }
        return false;
    }
    QFile::remove(outputPath);

    const int canvasWidth = qMax(2, width);
    const int canvasHeight = qMax(2, height);
    const QString filter =
        QStringLiteral("scale=%1:%2:force_original_aspect_ratio=increase,"
                       "crop=%1:%2,setsar=1,fps=30")
            .arg(canvasWidth)
            .arg(canvasHeight);
    QStringList args = {QStringLiteral("-y"),
                        QStringLiteral("-i"),
                        inputPath};
    if (maxSeconds > 0) {
        args << QStringLiteral("-t") << QString::number(maxSeconds);
    }
    args << QStringLiteral("-vf") << filter
         << QStringLiteral("-an")
         << QStringLiteral("-c:v") << QStringLiteral("libx264")
         << QStringLiteral("-preset") << QStringLiteral("veryfast")
         << QStringLiteral("-crf") << QStringLiteral("20")
         << QStringLiteral("-pix_fmt") << QStringLiteral("yuv420p")
         << QStringLiteral("-movflags") << QStringLiteral("+faststart")
         << outputPath;
    if (!runFfmpeg(args, 10 * 60 * 1000, error)) {
        return false;
    }
    if (!QFileInfo::exists(outputPath)
        || QFileInfo(outputPath).size() <= 0) {
        if (error) {
            *error = QStringLiteral("人像视频预处理没有生成有效文件。");
        }
        return false;
    }
    return true;
}

bool prepareVoiceSample(const QString &inputPath, const QString &outputPath,
                        int maxSeconds, QString *error)
{
    if (!QFileInfo::exists(inputPath)) {
        if (error) {
            *error = QStringLiteral("人声样本文件不存在。");
        }
        return false;
    }
    if (!ensureParentDir(outputPath)) {
        if (error) {
            *error = QStringLiteral("无法创建音色临时目录。");
        }
        return false;
    }
    QFile::remove(outputPath);

    QStringList args = {QStringLiteral("-y"),
                        QStringLiteral("-i"),
                        inputPath};
    if (maxSeconds > 0) {
        args << QStringLiteral("-t") << QString::number(maxSeconds);
    }
    args << QStringLiteral("-vn")
         << QStringLiteral("-ac") << QStringLiteral("1")
         << QStringLiteral("-ar") << QStringLiteral("24000")
         << QStringLiteral("-c:a") << QStringLiteral("libmp3lame")
         << QStringLiteral("-b:a") << QStringLiteral("96k")
         << outputPath;
    if (!runFfmpeg(args, 5 * 60 * 1000, error)) {
        return false;
    }
    if (!QFileInfo::exists(outputPath) || QFileInfo(outputPath).size() <= 0) {
        if (error) {
            *error = QStringLiteral("人声样本转码未生成有效文件：%1").arg(outputPath);
        }
        return false;
    }
    return true;
}

bool concatAudio(const QStringList &parts, const QString &outputPath,
                 QString *error)
{
    if (parts.isEmpty()) {
        if (error) {
            *error = QStringLiteral("没有可拼接的配音片段。");
        }
        return false;
    }
    if (!ensureParentDir(outputPath)) {
        if (error) {
            *error = QStringLiteral("无法创建配音目录。");
        }
        return false;
    }
    QFile::remove(outputPath);
    if (parts.size() == 1) {
        if (QFile::copy(parts.first(), outputPath)) {
            return true;
        }
        if (error) {
            *error = QStringLiteral("无法写入配音文件。");
        }
        return false;
    }

    QStringList args = {QStringLiteral("-y")};
    for (const QString &part : parts) {
        args << QStringLiteral("-i") << part;
    }
    QString filter;
    for (int index = 0; index < parts.size(); ++index) {
        filter += QStringLiteral("[%1:a]").arg(index);
    }
    filter += QStringLiteral("concat=n=%1:v=0:a=1[out]").arg(parts.size());
    args << QStringLiteral("-filter_complex") << filter
         << QStringLiteral("-map") << QStringLiteral("[out]")
         << QStringLiteral("-c:a") << QStringLiteral("libmp3lame")
         << QStringLiteral("-b:a") << QStringLiteral("96k")
         << outputPath;
    if (!runFfmpeg(args, 10 * 60 * 1000, error)) {
        return false;
    }
    if (!QFileInfo::exists(outputPath) || QFileInfo(outputPath).size() <= 0) {
        if (error) {
            *error = QStringLiteral("配音拼接未生成有效文件：%1").arg(outputPath);
        }
        return false;
    }
    return true;
}

} // namespace MediaUtils
} // namespace Digital
