#pragma once

// 数字人口播专用的剪映小助手客户端。
// 上传、建草稿、云渲染与草稿下载复用通用 CapCutMateClient；视频轨与
// 富文本字幕（关键词高亮、阴影、模板位置）在这里单独实现，避免影响
// 直播切片 / 智能口播 / 智能混剪的既有行为。

#include "../api/CapCutMateClient.h"

#include <QString>
#include <QVector>

class HttpClient;

namespace Digital {

struct CaptionCue
{
    qint64 startUs = 0;
    qint64 endUs = 0;
    QString text;
    // 多个关键词用 | 分隔；为空时不加关键词高亮。
    QString keyword;
    QString keywordColor;
    QString keywordBorderColor;
    QString keywordFont;
    int keywordFontSize = 0;
    int fontSize = 0;
    QString inAnimation;
    qint64 inAnimationDurationUs = 0;
};

struct CaptionStyle
{
    QString font;
    int fontSize = 12;
    QString textColor = QStringLiteral("#FFFFFF");
    QString borderColor;
    double borderAlpha = 1.0;
    double borderWidth = 30.0;
    int alignment = 1;
    double transformX = 0.0;
    double transformY = 0.0;
    bool hasShadow = true;
    double shadowAlpha = 0.35;
    double shadowDiffuse = 7.73;
    double shadowDistance = 5.0;
    double shadowAngle = -45.0;
    double lineMaxWidth = 1.0;
};

class CapCutClient
{
public:
    explicit CapCutClient(HttpClient *http);

    bool uploadFile(const QString &filePath, const QString &apiKey, QString *url,
                    QString *error);

    bool createDraft(int width, int height, QString *draftUrl,
                     QString *draftId, QString *error);

    bool addVideo(const QString &draftUrl, const QString &videoUrl,
                  qint64 startUs, qint64 endUs, double volume, QString *error);

    bool addCaptions(const QString &draftUrl,
                     const QVector<CaptionCue> &captions,
                     const CaptionStyle &style, QString *error);

    bool addAudios(const QString &draftUrl,
                   const QVector<CapCutAudioInfo> &audios, QString *error);

    bool genVideo(const QString &draftUrl, const QString &apiKey,
                  QString *error);

    bool genVideoStatus(const QString &draftUrl, CapCutVideoStatus *status,
                        QString *error);

    bool downloadDraft(const QString &draftId, const QString &draftTitle,
                       const QString &targetRoot, QString *localPath,
                       QString *error);

private:
    HttpClient *m_http = nullptr;
    CapCutMateClient m_base;
};

} // namespace Digital
