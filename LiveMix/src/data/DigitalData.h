#pragma once

// 数字人口播的界面示例数据与数据模型。
// 数字人形象、口播文案、语音合成、口型驱动与渲染过程均按设计稿模拟，
// 供界面展示、生成过程与历史记录使用。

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
QString shortCaption(const QString &text, int maxLength = 20);

/* ------------------------------------------------------------------ */
/* 数字人形象                                                           */
/* ------------------------------------------------------------------ */

enum class AvatarLook { Luna, Kai, Mei };

struct DigitalAvatar {
    QString id;
    QString name;
    bool preset = false;
    AvatarLook look = AvatarLook::Luna;
    QString resolution;
    QString size;
    QString duration;
    bool sample = false;
    // 用户上传的正脸视频路径；示例形象为空。
    QString filePath;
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
    // 用户从人声样本克隆的音色；仅保存在当前会话。
    bool cloned = false;
    QString cloneSource;
};

QString defaultVoiceId();
const QVector<DigitalVoice> &presetVoices();
DigitalVoice getVoice(const QString &id, const QVector<DigitalVoice> &clonedVoices);
DigitalVoice voiceFromMixcut(const StudioData::MixcutVoice &voice);
// 共享音色球控件仍使用混剪音色结构；克隆音色在这里转换成同构数据。
StudioData::MixcutVoice toMixcutVoice(const DigitalVoice &voice);
DigitalVoice makeClonedVoice(const QString &name, const QString &samplePath,
                             const QString &sampleLabel, int index);
bool isVoiceSampleFile(const QString &filePath);

/* ------------------------------------------------------------------ */
/* 项目与文案                                                           */
/* ------------------------------------------------------------------ */

enum class Analysis { Idle, Generating, Ready };

struct DigitalProject {
    bool hasAvatar = false;
    DigitalAvatar avatar;
    QString voiceId = defaultVoiceId();
    QVector<DigitalVoice> clonedVoices;
    QString prompt;
    QString templateId = QStringLiteral("knowledge");
    Analysis analysis = Analysis::Idle;
    QString script;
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

qint64 runTotalMs();
DigitalRun computeRun(const DigitalProject &project, qint64 elapsedMs, int runId);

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
    QString avatarResolution;
    QString avatarDuration;
    QString avatarSize;
    QString avatarFilePath;
    QString voiceId;
    QString voiceName;
    QString voiceLabel;
    bool voiceCloned = false;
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
    QVector<QPair<QString, QString>> highlights;
};

DigitalResult makeResult(const DigitalProject &project, qint64 generatedAt);
QVector<DigitalResult> recentResults();

QJsonObject resultToJson(const DigitalResult &result);
DigitalResult resultFromJson(const QJsonObject &object);

} // namespace DigitalData

Q_DECLARE_METATYPE(DigitalData::DigitalRun)
Q_DECLARE_METATYPE(DigitalData::DigitalResult)
