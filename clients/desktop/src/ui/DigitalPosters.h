#pragma once

// 数字人口播的抽象人物画面与成片海报。
// 设计稿中的 SVG 人物与三套包装模板在 Qt 端用 QPainter 重绘，
// 保留一致的构图、配色、文案层级与进度表现。

#include "../data/DigitalData.h"

#include <QColor>
#include <QImage>
#include <QRectF>
#include <QString>
#include <QWidget>

class QPainter;

namespace Studio {

struct DigitalPosterSpec {
    QString templateId = QStringLiteral("knowledge");
    DigitalData::AvatarLook look = DigitalData::AvatarLook::Luna;
    QString title;
    QString caption;
    QString highlight;
    QString avatarName;
    QString voiceName;
    QString ratio = QStringLiteral("9:16");
    QString timecode = QStringLiteral("00:00");
    QString badge = QStringLiteral("数字人口播");
    // -1 表示不绘制进度条。
    int progress = -1;
    bool showPlay = false;
    bool dimmed = false;
    // 真实成片首帧；为空时绘制设计稿的数字人插画。
    QImage frameImage;
    // 0 = sm（首页、最近记录、模板缩略图），1 = md（过程与结果）。
    int size = 1;
};

void paintDigitalPoster(QPainter &painter, const QRectF &rect,
                        const DigitalPosterSpec &spec);
// 数字人半身像（300×400 构图，按 cover 裁切）。
void paintDigitalAvatar(QPainter &painter, const QRectF &rect,
                        DigitalData::AvatarLook look, bool dim = false);
// 数字人形象卡的宽幅演播室画面（640×360 构图）。
void paintDigitalStudioScene(QPainter &painter, const QRectF &rect,
                             DigitalData::AvatarLook look);
// 按 cover 方式绘制图片：保持比例并居中裁切到 rect。
void paintImageCover(QPainter &painter, const QRectF &rect,
                     const QImage &image);

class DigitalPosterWidget : public QWidget
{
public:
    explicit DigitalPosterWidget(QWidget *parent = nullptr);

    void setSpec(const DigitalPosterSpec &spec);
    void setProgress(int progress);
    void setDimmed(bool dimmed);
    void setShowPlay(bool showPlay);
    DigitalPosterSpec &spec() { return m_spec; }
    const DigitalPosterSpec &spec() const { return m_spec; }

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    DigitalPosterSpec m_spec;
};

class DigitalAvatarView : public QWidget
{
public:
    explicit DigitalAvatarView(QWidget *parent = nullptr);

    void setLook(DigitalData::AvatarLook look);
    void setDimmed(bool dimmed);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    DigitalData::AvatarLook m_look = DigitalData::AvatarLook::Luna;
    bool m_dimmed = false;
};

class DigitalStudioSceneView : public QWidget
{
public:
    explicit DigitalStudioSceneView(QWidget *parent = nullptr);

    void setLook(DigitalData::AvatarLook look);
    // 预置数字人下载后的首帧；为空时绘制设计稿插画。
    void setFrameImage(const QImage &image);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    DigitalData::AvatarLook m_look = DigitalData::AvatarLook::Luna;
    QImage m_frameImage;
};

} // namespace Studio
