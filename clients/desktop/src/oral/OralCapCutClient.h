#pragma once

// 文件作用：智能口播专用的剪映小助手（capcut-mate）客户端。
// 与直播切片的 CapCutMateClient 完全独立，只暴露口播需要的接口：
// 上传、创建草稿、视频/图片/字幕/音频/关键帧、云渲染、草稿下载。
// 所有时间参数在这里统一使用微秒，调用方（OralPipelineService）负责毫秒换算。

#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

class HttpClient;

namespace Oral {

struct CapCutDraft
{
    QString url; // create_draft 返回的 draft_url，后续写接口必须原样携带
    QString id;
};

struct CapCutVideo
{
    QString url;
    int width = 0;
    int height = 0;
    qint64 startUs = 0;
    qint64 endUs = 0;
    double volume = 1.0;
    QString transition; // 可选；同一轨道相邻片段之间生效
    qint64 transitionDurationUs = 0;
};

struct CapCutImage
{
    QString url;
    int width = 0;
    int height = 0;
    qint64 startUs = 0;
    qint64 endUs = 0;
    QString inAnimation;
    QString outAnimation;
    qint64 inAnimationDurationUs = 0;
    qint64 outAnimationDurationUs = 0;
    QString transition;
    qint64 transitionDurationUs = 0;
};

struct CapCutCaption
{
    qint64 startUs = 0;
    qint64 endUs = 0;
    QString text;
    QString keyword;       // 多个关键词用 | 分隔
    QString keywordColor;  // 关键词颜色
    int keywordFontSize = 0; // 0 表示使用正文字号
    int fontSize = 0;      // 0 表示使用接口级字号
    QString inAnimation;
    QString outAnimation;
    qint64 inAnimationDurationUs = 0;
    qint64 outAnimationDurationUs = 0;
};

// 升学规划模板使用的富文本字幕：位置/字体由调用级参数控制，
// 逐条可覆盖字号、入出场/循环动画、气泡；发光为调用级开关。
struct CapCutRichCaption
{
    qint64 startUs = 0;
    qint64 endUs = 0;
    QString text;
    int fontSize = 12;
    QString inAnimation;
    QString outAnimation;
    QString loopAnimation;
    qint64 inAnimationDurationUs = 0;
    qint64 outAnimationDurationUs = 0;
    qint64 loopAnimationDurationUs = 0;
    QString bubble; // 可选的逐条气泡："effect_id:resource_id" 或名称
    double fixedWidth = -1.0; // >0 时写入文本固定宽度（像素）
    int autoWrapping = -1;    // -1 不传；0/1 显式设置自动换行
};

struct CapCutCaptionStyle
{
    // 默认使用「抖音美好体」；置空则回落到剪映草稿的默认字体。
    QString font = QStringLiteral("抖音美好体");
    int fontSize = 12;
    QString textColor = QStringLiteral("#FFFFFF");
    QString borderColor;
    double borderAlpha = 1.0;
    double borderWidth = 30.0;
    int alignment = 1;
    double transformX = 0.0;
    double transformY = 0.0;
    bool bold = false;
    bool italic = false;
    double scale = 1.0;
    bool hasShadow = true; // 字幕文本阴影默认开启
    double shadowAlpha = 0.35;
    double shadowDiffuse = 7.73;
    double shadowDistance = 5.0;
    double shadowAngle = -45.0;
    double lineSpacing = -1.0; // < 0 表示不显式传入
    double lineMaxWidth = 1.0;
    bool hasBackground = false;
    QString backgroundColor = QStringLiteral("#000000");
    double backgroundAlpha = 0.5;
    double backgroundRoundRadius = 0.12;
    double backgroundHeight = 0.18;
    double backgroundWidth = 0.18;
};

struct CapCutAudio
{
    QString url;
    qint64 startUs = 0;
    qint64 endUs = 0;
    qint64 durationUs = -1;
    double volume = 0.1;
};

struct CapCutKeyframe
{
    QString segmentId;
    QString property; // KFTypeAlpha / KFTypeScaleX ...
    qint64 offsetUs = 0; // 片段内绝对偏移
    double value = 1.0;
};

struct CapCutVideoStatus
{
    QString status; // pending / processing / completed / failed
    int progress = 0;
    QString videoUrl;
    QString errorMessage;
};

class CapCutClient
{
public:
    using DownloadProgress = std::function<void(int, const QString &)>;

    explicit CapCutClient(HttpClient *http);

    // 上传本地文件到对象存储，返回可被 add_* 使用的临时 URL。
    bool uploadFile(const QString &filePath, const QString &apiKey, QString *url,
                    QString *error);

    bool createDraft(int width, int height, CapCutDraft *draft, QString *error);

    // 创建一条新的视频轨；同一批片段共用请求级缩放/位置。
    bool addVideos(const CapCutDraft &draft, const QVector<CapCutVideo> &videos,
                   double scaleX, double scaleY, double alpha, int transformX,
                   int transformY, QStringList *segmentIds, QString *error);

    // 创建一条新的图片轨；每张图片可单独设置入/出场动画。
    bool addImages(const CapCutDraft &draft, const QVector<CapCutImage> &images,
                   double scale, int transformX, int transformY,
                   QStringList *segmentIds, QString *error);

    // 创建一条新的字幕轨；样式为接口级，单条字幕可覆盖字号与动画。
    bool addCaptions(const CapCutDraft &draft,
                     const QVector<CapCutCaption> &captions,
                     const CapCutCaptionStyle &style, QString *error);

    // 升学规划模板：逐条字幕可带字号/动画/气泡，整轨支持发光。
    // segmentIds 返回写入后的片段 ID，用于补充旋转/缩放关键帧。
    bool addRichCaptions(const CapCutDraft &draft,
                         const QVector<CapCutRichCaption> &captions,
                         const CapCutCaptionStyle &style,
                         const QString &glow, QStringList *segmentIds,
                         QString *error);

    // 给指定片段添加遮罩（升学规划的圆形画中画）。
    bool addMasks(const CapCutDraft &draft, const QStringList &segmentIds,
                  const QString &name, int x, int y, int width, int height,
                  int feather, bool invert, QString *error);

    // 创建音频轨；BGM 与音效分别调用，先音效后 BGM 可以保证混音顺序。
    bool addAudios(const CapCutDraft &draft, const QVector<CapCutAudio> &audios,
                   QString *error);

    bool addKeyframes(const CapCutDraft &draft,
                      const QVector<CapCutKeyframe> &keyframes, QString *error);

    bool genVideo(const CapCutDraft &draft, const QString &apiKey, QString *error);
    bool genVideoStatus(const CapCutDraft &draft, CapCutVideoStatus *status,
                        QString *error);

    bool fetchDraftFiles(const QString &draftId, QStringList *fileUrls,
                         QString *error);

    // 下载完整草稿并本地化素材路径；先写隐藏暂存目录，成功后原子改名，
    // 剪映无需重启即可收录。progress 回调用于结果页「导出到剪映」按钮。
    bool downloadDraft(const QString &draftId, const QString &draftTitle,
                       const QString &targetRoot, QString *localPath,
                       QString *error, const DownloadProgress &progress = {});

    static QString draftIdFromUrl(const QString &draftUrl);
    static bool writeDraftReadmeFile(const QString &draftDir);

private:
    HttpClient *m_http = nullptr;
};

} // namespace Oral
