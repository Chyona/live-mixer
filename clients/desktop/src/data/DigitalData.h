#pragma once

// 数字人口播的数据模型与界面数据。
// 真实生成流程由 Digital::PipelineService 在独立线程完成：AI 写稿、语音合成、
// 视频对口型和 capcut-mate 包装渲染；预置数字人配置内置在 presetAvatars()，
// 其视频由 Digital::AvatarCache 在首次使用时下载并缓存到本地。

#include "StudioData.h"

#include <QColor>
#include <QJsonObject>
#include <QMetaType>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

namespace DigitalData {

QString formatElapsed(qint64 milliseconds);
QString formatEta(int seconds);
QString formatMediaSize(qint64 bytes);
QString shortCaption(const QString &text, int maxLength = 20);

/* ------------------------------------------------------------------ */
/* 数字人形象                                                           */
/* ------------------------------------------------------------------ */

enum class AvatarLook { Luna, Kai, Mei };

struct DigitalAvatar {
    QString id;
    QString name;
    // 形象性别（女 / 男）：用于形象库筛选与姓名后的性别标识。
    QString gender;
    bool preset = false;
    AvatarLook look = AvatarLook::Luna;
    // 形象标识色：我的形象与预置形象统一以彩色人形图标展示。
    QColor accent = QColor(QStringLiteral("#FFB27A"));
    QString resolution;
    QString size;
    QString duration;
    bool sample = false;
    // 用户上传的正脸视频路径，或预置数字人首次使用后下载到本地的缓存路径。
    QString filePath;
    // 预置数字人本地缓存的首帧缩略图；未下载或截帧失败时为空。
    QString thumbnailPath;
};

const QVector<DigitalAvatar> &presetAvatars();
DigitalAvatar demoAvatar();
DigitalAvatar getAvatar(const QString &id);
bool isDigitalVideoFile(const QString &filePath);
DigitalAvatar avatarFromFile(const QString &filePath, qint64 sizeBytes, int index);
QString avatarLookKey(AvatarLook look);
AvatarLook avatarLookFromKey(const QString &key);

/* ------------------------------------------------------------------ */
/* 包装模板                                                             */
/* ------------------------------------------------------------------ */

enum class TemplateLayout { Knowledge, Business, Finance };

struct DigitalTemplate {
    QString id;
    QString name;
    QString tagline;
    QString description;
    QStringList tags;
    QColor accent;
    QColor gradientStart;
    QColor gradientEnd;
    TemplateLayout layout = TemplateLayout::Knowledge;
    QString headline;
    QString caption;
    QStringList keywords;
    QString bgm;
};

const QVector<DigitalTemplate> &templates();
DigitalTemplate getTemplate(const QString &id);

/* ------------------------------------------------------------------ */
/* 音色                                                                 */
/* ------------------------------------------------------------------ */

struct DigitalVoice {
    QString id;
    QString name;
    QString label;
    QString gender;
    QString language;
    QString scene;
    QStringList tags;
    QString description;
    QColor gradientFrom;
    QColor gradientTo;
    QColor accent;
    bool recommended = false;
    QString sampleSrc;
    // 用户从人声样本克隆的音色；保存在本地配置，生成时按 cloneModel 合成。
    bool cloned = false;
    QString cloneSource;
    // 复刻音色对应的合成模型（如 cosyvoice-v3.5-flash）；预置音色为空。
    QString cloneModel;
};

QString defaultVoiceId();
const QVector<DigitalVoice> &presetVoices();
DigitalVoice getVoice(const QString &id, const QVector<DigitalVoice> &clonedVoices);
DigitalVoice voiceFromMixcut(const StudioData::MixcutVoice &voice);
// 共享音色球控件仍使用混剪音色结构；克隆音色在这里转换成同构数据。
StudioData::MixcutVoice toMixcutVoice(const DigitalVoice &voice);
DigitalVoice makeClonedVoice(const QString &name, const QString &samplePath,
                             const QString &sampleLabel, int index,
                             const QString &voiceId = QString(),
                             const QString &cloneModel = QString());
QJsonObject voiceToJson(const DigitalVoice &voice);
DigitalVoice voiceFromJson(const QJsonObject &object);
bool isVoiceSampleFile(const QString &filePath);

/* ------------------------------------------------------------------ */
/* 项目与文案                                                           */
/* ------------------------------------------------------------------ */

enum class Analysis { Idle, Generating, Ready };

struct DigitalProject {
    bool hasAvatar = false;
    DigitalAvatar avatar;
    QString voiceId = defaultVoiceId();
    // 配音语速：0.5×–2.0×，按 0.1 步进；随项目保存，新建项目沿用上次语速。
    double voiceSpeed = 1.0;
    QVector<DigitalVoice> clonedVoices;
    QString prompt;
    QString templateId = QStringLiteral("knowledge");
    Analysis analysis = Analysis::Idle;
    QString script;
    // AI 写稿一并生成的发布标题、描述与话题；为空时由脚本内容推导。
    QString scriptTitle;
    QString scriptDescription;
    QStringList scriptTags;
    // 输入在 AI 写稿后被修改，旧稿件不可用于成片。
    bool scriptStale = false;
    QString ratio = QStringLiteral("9:16");
};

DigitalProject defaultProject();
QString generateScript(const QString &prompt, int variant);
QStringList scriptLines(const QString &script);
QStringList keywords(const QString &script, const DigitalTemplate &tmpl);
QString ratioDimensions(const QString &ratio);
QString digitalFileSize(int seconds, const QString &ratio);

/* ------------------------------------------------------------------ */
/* 配音语速                                                             */
/* ------------------------------------------------------------------ */

constexpr int kVoiceSpeedMinTenths = 5;
constexpr int kVoiceSpeedMaxTenths = 20;
constexpr int kVoiceSpeedDefaultTenths = 10;

// 语速按 0.5×–2.0×、0.1 步进收敛；界面与流水线共用同一套取值规则。
double clampVoiceSpeed(double speed);
QString voiceSpeedLabel(double speed);
QString voiceSpeedHint(double speed);
// 按语速换算口播时长估算；默认语速直接复用原文统计结果。
StudioData::MixcutScriptStats scriptStats(const QString &script,
                                         double speed = 1.0);

/* ------------------------------------------------------------------ */
/* 生成过程                                                             */
/* ------------------------------------------------------------------ */

enum class Stage { Parse, Voice, Drive, Render };

struct StageState {
    Stage key = Stage::Parse;
    QString label;
    StudioData::StageStatus status = StudioData::StageStatus::Waiting;
    double progress = 0.0;
    QString detail;
};

struct LogEntry {
    QString id;
    Stage stage = Stage::Parse;
    qint64 atMs = 0;
    QString text;
    StudioData::Tone tone = StudioData::Tone::Info;
};

struct DigitalRun {
    int runId = 0;
    bool done = false;
    qint64 elapsedMs = 0;
    qint64 totalMs = 0;
    double progress = 0.0;
    int etaSeconds = 0;
    Stage stage = Stage::Parse;
    QVector<StageState> stages;
    QVector<LogEntry> logs;
    QString previewCaption;
    QStringList previewKeywords;
    double voiceProgress = 0.0;
    double mouthSyncProgress = 0.0;
    int subtitleCount = 0;
    int renderedFrames = 0;
    int totalFrames = 0;
    QString durationLabel;
};

// 生成开始时的四阶段空快照；真实进度由 Digital::PipelineService 推送。
DigitalRun initialRun(const DigitalProject &project, int runId);

/* ------------------------------------------------------------------ */
/* 成片结果                                                             */
/* ------------------------------------------------------------------ */

struct DigitalResult {
    QString id;
    QString projectName;
    QString title;
    QString description;
    QStringList tags;
    QString avatarId;
    QString avatarName;
    AvatarLook avatarLook = AvatarLook::Luna;
    bool avatarPreset = true;
    QColor avatarAccent = QColor(QStringLiteral("#FFB27A"));
    QString avatarResolution;
    QString avatarDuration;
    QString avatarSize;
    QString avatarFilePath;
    QString voiceId;
    QString voiceName;
    QString voiceLabel;
    bool voiceCloned = false;
    // 本次成片使用的配音语速；重新编辑时恢复。
    double voiceSpeed = 1.0;
    QString templateId;
    QString ratio;
    QString durationLabel;
    QString fileSize;
    qint64 generatedAt = 0;
    QString sourceLabel;
    QString scriptPrompt;
    QString script;
    int subtitleCount = 0;
    QString mouthSync;
    bool draftGenerated = true;
    // 真实成片、剪映草稿与结果预览图；示例记录为空。
    QString filePath;
    QString draftPath;
    QString previewPath;
    QString videoUrl;
    QString bgmName;
    QString voiceModel;
    QVector<QPair<QString, QString>> highlights;
};

DigitalResult makeResult(const DigitalProject &project, qint64 generatedAt);

QJsonObject resultToJson(const DigitalResult &result);
DigitalResult resultFromJson(const QJsonObject &object);

} // namespace DigitalData

Q_DECLARE_METATYPE(DigitalData::DigitalRun)
Q_DECLARE_METATYPE(DigitalData::DigitalResult)
