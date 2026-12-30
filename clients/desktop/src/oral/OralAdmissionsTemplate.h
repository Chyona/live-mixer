#pragma once

// 文件作用：智能口播「升学规划」模板的剪辑计划。
//
// 该模板与「清透讲解」完全独立：
// - 只用口播原片 + 素材服务 AK/SK 获取的 1 首 BGM / 11 个音效资源，不引用其它外部素材；
// - 依据 ASR 逐词时间线生成 18 段式节奏、标题/关键词花字、
//   逐句字幕、4 条音轨与 1 个圆形遮罩；
// - 计划以 JSON 写入 EditPlan::templateData，由 OralPipelineService 调
//   capcut-mate 落轨。所有时间单位为毫秒（提交接口时再换算成微秒）。

#include "OralTypes.h"

#include <QJsonObject>
#include <QString>
#include <QVector>

namespace Oral {
namespace Admissions {

QString templateId();
bool isTemplate(const QString &id);
QString templateName();

// 一条文本片段（字幕或花字）。role 仅用于模板内部排版与测试。
struct TextCue
{
    QString text;
    qint64 startMs = 0;
    qint64 durationMs = 0;
    // >=0 时优先使用精确微秒值（参考草稿的 1/60 秒时间点）。
    qint64 startUs = -1;
    qint64 durationUs = -1;
    QString role = QStringLiteral("subtitle");

    QString font;
    double fontSize = 12.0;
    QString color = QStringLiteral("#FFFFFF");
    double x = 0.0;
    double y = -0.390625;
    double rotation = 0.0;
    double scale = 1.0;
    bool bold = false;
    bool italic = false;
    bool shadow = true;
    double shadowAlpha = 0.35;
    double shadowDiffuse = 7.73;
    double shadowDistance = 5.0;
    double shadowAngle = -45.0;
    int alignment = 1;
    double lineSpacing = -1.0; // < 0 表示使用剪映默认值
    double lineMaxWidth = 1.0; // 每行最大宽度占画布比例（主动设置为整行）
    double fixedWidth = -1.0; // 参考草稿的固定文本框宽度（像素）；-1 为自动
    bool autoWrapping = true; // 固定宽度文本关闭自动换行
    bool glow = false;
    bool bubble = false;
    // 文字背景（片头红色标签「两大坑」使用白色底）。
    bool hasBackground = false;
    QString backgroundColor = QStringLiteral("#FFFFFF");
    double backgroundAlpha = 1.0;

    struct Animation
    {
        QString type; // in / out / loop
        QString name;
        qint64 durationUs = 0;
    };
    QVector<Animation> animations;
};

struct KeyframePoint
{
    qint64 offsetMs = 0; // 片段内相对偏移（规划用）
    qint64 offsetUs = -1; // >=0 时优先使用精确微秒值
    double value = 1.0;
};

struct KeyframeTrack
{
    QString property; // KFTypeScaleX / KFTypeScaleY
    QVector<KeyframePoint> points;
};

struct Mask
{
    bool enabled = false;
    QString name = QStringLiteral("圆形");
    double centerX = 0.0;
    double centerY = 0.0;
    double width = 0.0;
    double height = 0.0;
};

struct VideoSegment
{
    qint64 startMs = 0;
    qint64 durationMs = 0;
    // capcut-mate 以微秒落轨；参考草稿的 1/60 秒时间点需要精确微秒值。
    qint64 startUs = -1;
    qint64 durationUs = -1;
    // 升学规划的 V2 是 V1 的复制层；记录来源切片便于精确对齐。
    int sourceIndex = -1;
    double scaleX = 1.0;
    double scaleY = 1.0;
    double alpha = 1.0;
    double transformX = 0.0;
    double transformY = 0.0;
    double volume = 1.0;
    QVector<KeyframeTrack> keyframes;
    Mask mask;
};

// 参考草稿的装饰层：V2/V3 上的白色卡片与透明复合片段。
// capcut-mate 不支持复合片段/文字气泡子草稿，这里用透明视频占位，
// 保证切片数量、时间、缩放与关键帧结构一致；可见的「城市」标注由
// 关键词花字轨承担。
struct DecorSegment
{
    int track = 2; // 2 = V2, 3 = V3
    qint64 startUs = 0;
    qint64 durationUs = 0;
    double scale = 1.0;
    double transformX = 0.0;
    double transformY = 0.0;
    bool flipHorizontal = false;
    bool image = false; // true: 白色卡片；false: 视频占位（overlay 非空时用气泡贴图）
    // 非空时用内置气泡贴图复现复合片段（如「城市」「院校」气泡）。
    QString overlay;
    QString animation;
    qint64 animationUs = 0;
};

struct AudioSegment
{
    QString name;       // 展示名，如「风铃声」
    QString resourceId; // 素材服务全局资源 ID（AK/SK 取签名 URL）
    qint64 startMs = 0;
    qint64 durationMs = 0;
    qint64 startUs = -1;
    qint64 durationUs = -1;
    qint64 sourceStartUs = 0;
    qint64 sourceDurationUs = 0;
    double volume = 1.0;
    double speed = 1.0;
    int group = 0; // 0 BGM / 1 主音效轨 / 2 撞击光 / 3 综艺咚
};

struct Plan
{
    int canvasWidth = 1080;
    int canvasHeight = 1920;
    qint64 durationMs = 0;
    qint64 durationUs = -1; // >=0 时用于精确片尾/音频裁剪
    QVector<VideoSegment> v1;
    QVector<VideoSegment> v2;
    QVector<DecorSegment> decor;
    QVector<TextCue> texts;
    QVector<AudioSegment> audios;

    QJsonObject toJson() const;
    static Plan fromJson(const QJsonObject &object);
};

// 由 ASR 结果生成剪辑计划；内部规则与参考草稿 1:1 对齐。
Plan build(const SpeechAnalysis &speech);

} // namespace Admissions
} // namespace Oral
