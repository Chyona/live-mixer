#include "DigitalData.h"

#include <QDateTime>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonValue>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>

namespace DigitalData {
namespace {

QString formatUploadSize(qint64 bytes)
{
    if (bytes <= 0) {
        return QStringLiteral("8.4 MB");
    }
    if (bytes < 1024 * 1024) {
        return QStringLiteral("%1 KB").arg(qMax(1, static_cast<int>(
                                                  std::lround(bytes / 1024.0))));
    }
    return QStringLiteral("%1 MB")
        .arg(bytes / (1024.0 * 1024.0), 0, 'f', 1);
}

const QVector<AvatarLook> &avatarLooks()
{
    static const QVector<AvatarLook> looks = {
        AvatarLook::Luna, AvatarLook::Kai, AvatarLook::Mei};
    return looks;
}

const QStringList &scriptSeeds()
{
    static const QStringList seeds = {
        QStringLiteral("夏天通勤选防晒，先别急着看品牌，先看这三点。\n"
                       "第一，质地要清爽，油皮上脸才不闷。\n"
                       "第二，成膜要快，三秒成膜才不耽误出门。\n"
                       "第三，不泛白、不搓泥，后续跟妆才服帖。\n"
                       "这支防晒三点都做到了，SPF50+ 也够一整天通勤。"),
        QStringLiteral("油皮通勤防晒，真正要解决的是闷和搓泥。\n"
                       "这支是水感质地，推开三秒成膜，完全不黏手。\n"
                       "上脸是自然哑光感，后续跟妆也不会打架。\n"
                       "SPF50+ PA++++，从地铁到工位都够用。\n"
                       "怕闷痘的油皮，可以从这一支开始试。")};
    return seeds;
}

QString promptScript(const QString &title, int variant)
{
    if (variant % 2 == 0) {
        return QStringLiteral("%1，今天用一分钟讲清楚。\n"
                              "先看质地，清爽不黏的才适合油皮通勤。\n"
                              "再看成膜速度，三秒成膜才不会黏住口罩。\n"
                              "最后看跟妆表现，不泛白、不搓泥才算合格。\n"
                              "这三点都满足，夏天通勤就稳了。")
            .arg(title);
    }
    return QStringLiteral("关于「%1」，结论先放在前面。\n"
                          "通勤防晒最重要的是肤感和成膜速度。\n"
                          "水感质地推开三秒成膜，后续跟妆不打架。\n"
                          "SPF50+ PA++++，早晚通勤完全够用。\n"
                          "按这个标准选，基本不会踩雷。")
        .arg(title);
}

QString cleanTitle(const QString &prompt)
{
    QString clean = prompt;
    clean.replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" "));
    clean.remove(QRegularExpression(QStringLiteral("[。！？!?\\s]+$")));
    clean = clean.trimmed();
    return clean.left(30);
}

QStringList copySentences(const QString &copy)
{
    QStringList sentences;
    QString normalized = copy;
    normalized.replace(QRegularExpression(QStringLiteral("\\r")), QString());
    const QStringList lines = normalized.split(
        QRegularExpression(QStringLiteral("\\n+")), Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        const QStringList parts =
            line.split(QRegularExpression(QStringLiteral("(?<=[。！？!?])")),
                       Qt::SkipEmptyParts);
        for (const QString &part : parts) {
            const QString trimmed = part.trimmed();
            if (!trimmed.isEmpty()) {
                sentences.append(trimmed);
            }
        }
    }
    return sentences;
}

bool looksLikeOriginalCopy(const QString &prompt)
{
    const QString trimmed = prompt.trimmed();
    QString withoutTrailing = trimmed;
    withoutTrailing.remove(QRegularExpression(QStringLiteral("[。！？!?\\s]+$")));
    const bool hasMultipleSentences =
        withoutTrailing.contains(QRegularExpression(QStringLiteral("[。！？!?\\n]")));
    const bool endsWithPeriod = trimmed.endsWith(QStringLiteral("。"))
        || trimmed.endsWith(QStringLiteral("."));
    return trimmed.size() > 40 || hasMultipleSentences || endsWithPeriod;
}

QString generateFromCopy(const QString &copy, int variant)
{
    static const QStringList ctas = {
        QStringLiteral("以上就是今天的分享，希望对你有帮助。"),
        QStringLiteral("记住这几个要点，选防晒就不会踩坑。")};
    QStringList sentences = copySentences(copy);
    if (sentences.size() > 8) {
        sentences = sentences.mid(0, 8);
    }
    sentences.append(ctas.at(qAbs(variant) % ctas.size()));
    return sentences.join(QLatin1Char('\n'));
}

struct ResultCopy {
    QString projectName;
    QString title;
    QString description;
    QStringList tags;
};

ResultCopy resultCopy(const QString &script, const DigitalTemplate &tmpl)
{
    const QStringList lines = scriptLines(script);
    QString first = lines.value(0, tmpl.headline);
    first.remove(QRegularExpression(QStringLiteral("[。！？!?]$")));
    const QString topic = first.split(QRegularExpression(QStringLiteral("[，,：:；;]")))
                              .value(0)
                              .trimmed()
                              .left(12);
    ResultCopy copy;
    copy.projectName =
        (topic.isEmpty() ? tmpl.name : topic) + QStringLiteral(" · 数字人口播");
    copy.title = first;
    if (lines.size() > 1) {
        copy.description = lines.mid(1, 2).join(QString());
    }
    if (copy.description.isEmpty()) {
        copy.description = tmpl.description;
    }
    copy.tags = {QStringLiteral("#数字人口播"), QStringLiteral("#") + tmpl.name};
    for (const QString &tag : tmpl.tags.mid(0, 2)) {
        copy.tags.append(QStringLiteral("#") + tag);
    }
    return copy;
}

} // namespace

QString formatElapsed(qint64 milliseconds)
{
    return StudioData::formatElapsed(milliseconds);
}

QString formatEta(int seconds)
{
    return StudioData::formatEta(seconds);
}

QString formatMediaSize(qint64 bytes)
{
    return formatUploadSize(bytes);
}

QString shortCaption(const QString &text, int maxLength)
{
    return StudioData::shortOralCaption(text, maxLength);
}

/* ------------------------------------------------------------------ */
/* 数字人形象                                                           */
/* ------------------------------------------------------------------ */

const QVector<DigitalAvatar> &presetAvatars()
{
    // 预置数字人配置内置在客户端：id 是素材服务的全局 resource_id，
    // 名称与性别用于界面展示；视频地址在首次使用时通过 AK/SK 解析并下载。
    static const QVector<DigitalAvatar> avatars = [] {
        QVector<DigitalAvatar> list;
        auto add = [](const char *id, const char *name, const char *gender,
                      const char *accent, AvatarLook look) {
            DigitalAvatar avatar;
            avatar.id = QString::fromLatin1(id);
            avatar.name = QString::fromUtf8(name);
            avatar.gender = QString::fromUtf8(gender);
            avatar.preset = true;
            avatar.look = look;
            avatar.accent = QColor(QString::fromLatin1(accent));
            avatar.sample = false;
            return avatar;
        };
        list.append(add("2130573229411012608", "林语棠", "女", "#FFB27A",
                        AvatarLook::Luna));
        list.append(add("2130571469661409280", "苏婉清", "女", "#F0A6CA",
                        AvatarLook::Mei));
        list.append(add("2130566198578909184", "周秉钧", "男", "#7FB3E8",
                        AvatarLook::Kai));
        return list;
    }();
    return avatars;
}

DigitalAvatar demoAvatar()
{
    // 示例项目只用于界面演示：真实预置数字人不能被当作示例形象使用。
    DigitalAvatar avatar = presetAvatars().first();
    avatar.sample = true;
    return avatar;
}

DigitalAvatar getAvatar(const QString &id)
{
    for (const DigitalAvatar &avatar : presetAvatars()) {
        if (avatar.id == id) {
            return avatar;
        }
    }
    return demoAvatar();
}

bool isDigitalVideoFile(const QString &filePath)
{
    static const QStringList extensions = {
        QStringLiteral("mp4"), QStringLiteral("mov"), QStringLiteral("m4v"),
        QStringLiteral("webm"), QStringLiteral("avi"), QStringLiteral("mkv")};
    const QFileInfo info(filePath);
    return info.isFile() && extensions.contains(info.suffix().toLower());
}

DigitalAvatar avatarFromFile(const QString &filePath, qint64 sizeBytes, int index)
{
    static const QStringList accents = {
        QStringLiteral("#FFB27A"), QStringLiteral("#7FB3E8"),
        QStringLiteral("#F0A6CA"), QStringLiteral("#E8C98A"),
        QStringLiteral("#6FD3C7"), QStringLiteral("#C4B5FD"),
        QStringLiteral("#9DB2FF"), QStringLiteral("#FFD37A")};
    const QFileInfo info(filePath);
    DigitalAvatar avatar;
    avatar.id = QStringLiteral("avatar-%1-%2")
                    .arg(QDateTime::currentMSecsSinceEpoch())
                    .arg(index);
    avatar.name = info.completeBaseName().trimmed().left(16);
    if (avatar.name.isEmpty()) {
        avatar.name = QStringLiteral("我的视频形象");
    }
    avatar.preset = false;
    avatar.look = avatarLooks().at(qAbs(index) % avatarLooks().size());
    avatar.accent = QColor(accents.at(qAbs(index) % accents.size()));
    avatar.resolution = QStringLiteral("1920×1080");
    avatar.size = formatUploadSize(sizeBytes);
    avatar.duration = QStringLiteral("00:15");
    avatar.sample = false;
    avatar.filePath = info.absoluteFilePath();
    return avatar;
}

QString avatarLookKey(AvatarLook look)
{
    switch (look) {
    case AvatarLook::Kai:
        return QStringLiteral("kai");
    case AvatarLook::Mei:
        return QStringLiteral("mei");
    case AvatarLook::Luna:
    default:
        return QStringLiteral("luna");
    }
}

AvatarLook avatarLookFromKey(const QString &key)
{
    if (key == QLatin1String("kai")) {
        return AvatarLook::Kai;
    }
    if (key == QLatin1String("mei")) {
        return AvatarLook::Mei;
    }
    return AvatarLook::Luna;
}

/* ------------------------------------------------------------------ */
/* 包装模板                                                             */
/* ------------------------------------------------------------------ */

const QVector<DigitalTemplate> &templates()
{
    static const QVector<DigitalTemplate> list = [] {
        QVector<DigitalTemplate> result;
        DigitalTemplate knowledge;
        knowledge.id = QStringLiteral("knowledge");
        knowledge.name = QStringLiteral("知识付费");
        knowledge.tagline = QStringLiteral("章节讲解 · 要点板书");
        knowledge.description =
            QStringLiteral("适合课程、干货与知识分享，章节标题与要点板书让信息层级更清楚。");
        knowledge.tags = {QStringLiteral("课程"), QStringLiteral("讲解"),
                          QStringLiteral("板书")};
        knowledge.accent = QColor(QStringLiteral("#8B9DFF"));
        knowledge.gradientStart = QColor(QStringLiteral("#111A2E"));
        knowledge.gradientEnd = QColor(QStringLiteral("#1D2A4D"));
        knowledge.layout = TemplateLayout::Knowledge;
        knowledge.headline = QStringLiteral("3 个通勤防晒技巧");
        knowledge.caption = QStringLiteral("轻、透、稳，一支就够了");
        knowledge.keywords = {QStringLiteral("通勤"), QStringLiteral("防晒"),
                              QStringLiteral("成膜"), QStringLiteral("不搓泥"),
                              QStringLiteral("SPF50+")};
        knowledge.bgm = QStringLiteral("轻快讲解");
        result.append(knowledge);

        DigitalTemplate business;
        business.id = QStringLiteral("business");
        business.name = QStringLiteral("商业认知");
        business.tagline = QStringLiteral("沉稳商务 · 观点金句");
        business.description =
            QStringLiteral("适合商业分析、认知分享与个人 IP，金句卡片与沉稳配色更有分量。");
        business.tags = {QStringLiteral("商业"), QStringLiteral("观点"),
                         QStringLiteral("商务")};
        business.accent = QColor(QStringLiteral("#E8C98A"));
        business.gradientStart = QColor(QStringLiteral("#241D13"));
        business.gradientEnd = QColor(QStringLiteral("#3B2E1C"));
        business.layout = TemplateLayout::Business;
        business.headline = QStringLiteral("THE EVERYDAY EDGE");
        business.caption = QStringLiteral("把复杂的事，讲得简单");
        business.keywords = {QStringLiteral("认知"), QStringLiteral("效率"),
                             QStringLiteral("决策"), QStringLiteral("长期"),
                             QStringLiteral("价值")};
        business.bgm = QStringLiteral("沉稳商务");
        result.append(business);

        DigitalTemplate finance;
        finance.id = QStringLiteral("finance");
        finance.name = QStringLiteral("财经金融");
        finance.tagline = QStringLiteral("行情数据 · 专业理性");
        finance.description =
            QStringLiteral("适合财经解读、行业分析与数据口播，数据条与行情元素增强专业感。");
        finance.tags = {QStringLiteral("财经"), QStringLiteral("数据"),
                        QStringLiteral("专业")};
        finance.accent = QColor(QStringLiteral("#3ECF8E"));
        finance.gradientStart = QColor(QStringLiteral("#0B1A16"));
        finance.gradientEnd = QColor(QStringLiteral("#10271F"));
        finance.layout = TemplateLayout::Finance;
        finance.headline = QStringLiteral("今日财经速览");
        finance.caption = QStringLiteral("数据背后的趋势判断");
        finance.keywords = {QStringLiteral("增长"), QStringLiteral("风险"),
                            QStringLiteral("收益"), QStringLiteral("周期"),
                            QStringLiteral("市场")};
        finance.bgm = QStringLiteral("财经脉搏");
        result.append(finance);
        return result;
    }();
    return list;
}

DigitalTemplate getTemplate(const QString &id)
{
    for (const DigitalTemplate &tmpl : templates()) {
        if (tmpl.id == id) {
            return tmpl;
        }
    }
    return templates().first();
}

/* ------------------------------------------------------------------ */
/* 音色                                                                 */
/* ------------------------------------------------------------------ */

QString defaultVoiceId()
{
    return QStringLiteral("zh_female_vv_uranus_bigtts");
}

DigitalVoice voiceFromMixcut(const StudioData::MixcutVoice &voice)
{
    DigitalVoice result;
    result.id = voice.id;
    result.name = voice.name;
    result.label = voice.label;
    result.gender = voice.gender;
    result.language = voice.language;
    result.scene = voice.scene;
    result.tags = voice.tags;
    result.description = voice.description;
    result.gradientFrom = voice.gradientFrom;
    result.gradientTo = voice.gradientTo;
    result.accent = voice.accent;
    result.recommended = voice.recommended;
    result.sampleSrc = voice.sampleSrc;
    return result;
}

const QVector<DigitalVoice> &presetVoices()
{
    static const QVector<DigitalVoice> voices = [] {
        QVector<DigitalVoice> list;
        for (const StudioData::MixcutVoice &voice : StudioData::mixcutVoices()) {
            list.append(voiceFromMixcut(voice));
        }
        return list;
    }();
    return voices;
}

DigitalVoice getVoice(const QString &id, const QVector<DigitalVoice> &clonedVoices)
{
    for (const DigitalVoice &voice : clonedVoices) {
        if (voice.id == id) {
            return voice;
        }
    }
    for (const DigitalVoice &voice : presetVoices()) {
        if (voice.id == id) {
            return voice;
        }
    }
    return presetVoices().first();
}

StudioData::MixcutVoice toMixcutVoice(const DigitalVoice &voice)
{
    StudioData::MixcutVoice result;
    result.id = voice.id;
    result.name = voice.name;
    result.label = voice.label;
    result.gender = voice.gender;
    result.language = voice.language;
    result.scene = voice.scene;
    result.tags = voice.tags;
    result.description = voice.description;
    result.gradientFrom = voice.gradientFrom;
    result.gradientTo = voice.gradientTo;
    result.accent = voice.accent;
    result.recommended = voice.recommended;
    result.sampleSrc = voice.sampleSrc;
    return result;
}

DigitalVoice makeClonedVoice(const QString &name, const QString &samplePath,
                             const QString &sampleLabel, int index,
                             const QString &voiceId, const QString &cloneModel)
{
    static const QVector<QPair<QColor, QColor>> palettes = {
        {QColor(QStringLiteral("#4C3A7A")), QColor(QStringLiteral("#A78BFA"))},
        {QColor(QStringLiteral("#0E5A64")), QColor(QStringLiteral("#55D6E0"))},
        {QColor(QStringLiteral("#7A3B4E")), QColor(QStringLiteral("#F2849E"))},
        {QColor(QStringLiteral("#2F5B43")), QColor(QStringLiteral("#7FD8A8"))}};
    const QPair<QColor, QColor> palette = palettes.at(qAbs(index) % palettes.size());
    DigitalVoice voice;
    voice.id = voiceId.trimmed().isEmpty()
        ? QStringLiteral("clone-%1").arg(QDateTime::currentMSecsSinceEpoch())
        : voiceId.trimmed();
    voice.name = name;
    voice.label = QStringLiteral("我的克隆音色");
    voice.language = QStringLiteral("中文");
    voice.scene = QStringLiteral("我的音色");
    voice.tags = {QStringLiteral("克隆")};
    voice.description = QStringLiteral("基于「%1」克隆的专属音色").arg(sampleLabel);
    voice.gradientFrom = palette.first;
    voice.gradientTo = palette.second;
    voice.accent = palette.second;
    voice.sampleSrc = samplePath;
    voice.cloned = true;
    voice.cloneSource = sampleLabel;
    voice.cloneModel = cloneModel.trimmed();
    return voice;
}

QJsonObject voiceToJson(const DigitalVoice &voice)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), voice.id);
    object.insert(QStringLiteral("name"), voice.name);
    object.insert(QStringLiteral("label"), voice.label);
    object.insert(QStringLiteral("gender"), voice.gender);
    object.insert(QStringLiteral("language"), voice.language);
    object.insert(QStringLiteral("scene"), voice.scene);
    object.insert(QStringLiteral("description"), voice.description);
    object.insert(QStringLiteral("sampleSrc"), voice.sampleSrc);
    object.insert(QStringLiteral("cloneSource"), voice.cloneSource);
    object.insert(QStringLiteral("cloneModel"), voice.cloneModel);
    object.insert(QStringLiteral("gradientFrom"), voice.gradientFrom.name());
    object.insert(QStringLiteral("gradientTo"), voice.gradientTo.name());
    object.insert(QStringLiteral("accent"), voice.accent.name());
    return object;
}

DigitalVoice voiceFromJson(const QJsonObject &object)
{
    DigitalVoice voice;
    voice.id = object.value(QStringLiteral("id")).toString();
    voice.name = object.value(QStringLiteral("name")).toString();
    voice.label = object.value(QStringLiteral("label")).toString();
    voice.gender = object.value(QStringLiteral("gender")).toString();
    voice.language = object.value(QStringLiteral("language")).toString();
    voice.scene = object.value(QStringLiteral("scene")).toString();
    voice.description =
        object.value(QStringLiteral("description")).toString();
    voice.sampleSrc = object.value(QStringLiteral("sampleSrc")).toString();
    voice.cloneSource =
        object.value(QStringLiteral("cloneSource")).toString();
    voice.cloneModel = object.value(QStringLiteral("cloneModel")).toString();
    const QColor from(object.value(QStringLiteral("gradientFrom")).toString());
    const QColor to(object.value(QStringLiteral("gradientTo")).toString());
    const QColor accent(object.value(QStringLiteral("accent")).toString());
    voice.gradientFrom = from.isValid()
        ? from
        : QColor(QStringLiteral("#4C3A7A"));
    voice.gradientTo =
        to.isValid() ? to : QColor(QStringLiteral("#A78BFA"));
    voice.accent = accent.isValid() ? accent : voice.gradientTo;
    voice.cloned = true;
    voice.tags = {QStringLiteral("克隆")};
    return voice;
}

bool isVoiceSampleFile(const QString &filePath)
{
    static const QStringList extensions = {
        QStringLiteral("mp3"), QStringLiteral("wav"), QStringLiteral("m4a"),
        QStringLiteral("aac"), QStringLiteral("flac"), QStringLiteral("ogg"),
        QStringLiteral("mp4"), QStringLiteral("mov"), QStringLiteral("m4v"),
        QStringLiteral("webm")};
    const QFileInfo info(filePath);
    return info.isFile() && extensions.contains(info.suffix().toLower());
}

/* ------------------------------------------------------------------ */
/* 项目与文案                                                           */
/* ------------------------------------------------------------------ */

DigitalProject defaultProject()
{
    return DigitalProject();
}

QString generateScript(const QString &prompt, int variant)
{
    const QString clean = prompt.trimmed();
    if (clean.isEmpty()) {
        return scriptSeeds().at(qAbs(variant) % scriptSeeds().size());
    }
    if (looksLikeOriginalCopy(clean)) {
        return generateFromCopy(clean, variant);
    }
    QString title = cleanTitle(clean);
    if (title.isEmpty()) {
        title = clean.left(24);
    }
    return promptScript(title, qAbs(variant));
}

QStringList scriptLines(const QString &script)
{
    QStringList lines;
    for (const QString &line : script.split(QLatin1Char('\n'))) {
        const QString trimmed = line.trimmed();
        if (!trimmed.isEmpty()) {
            lines.append(trimmed);
        }
    }
    return lines;
}

QStringList keywords(const QString &script, const DigitalTemplate &tmpl)
{
    static const QStringList vocabulary = {
        QStringLiteral("通勤"), QStringLiteral("防晒"), QStringLiteral("成膜"),
        QStringLiteral("不搓泥"), QStringLiteral("泛白"), QStringLiteral("油皮"),
        QStringLiteral("闷痘"), QStringLiteral("SPF50+"), QStringLiteral("质地"),
        QStringLiteral("跟妆")};
    QStringList pool = tmpl.keywords;
    pool.append(vocabulary);
    QStringList matches;
    for (const QString &keyword : pool) {
        if (script.contains(keyword) && !matches.contains(keyword)) {
            matches.append(keyword);
        }
    }
    if (matches.isEmpty()) {
        matches = tmpl.keywords;
    }
    return matches.mid(0, 6);
}

QString ratioDimensions(const QString &ratio)
{
    return ratio == QLatin1String("16:9") ? QStringLiteral("1920×1080")
                                          : QStringLiteral("1080×1920");
}

QString digitalFileSize(int seconds, const QString &ratio)
{
    const double megabytesPerSecond =
        ratio == QLatin1String("16:9") ? 1.95 : 1.5;
    return QStringLiteral("%1 MB")
        .arg(seconds * megabytesPerSecond, 0, 'f', 1);
}

/* ------------------------------------------------------------------ */
/* 配音语速                                                             */
/* ------------------------------------------------------------------ */

double clampVoiceSpeed(double speed)
{
    if (!std::isfinite(speed)) {
        return kVoiceSpeedDefaultTenths / 10.0;
    }
    const int tenths = qBound(kVoiceSpeedMinTenths, qRound(speed * 10.0),
                              kVoiceSpeedMaxTenths);
    return tenths / 10.0;
}

QString voiceSpeedLabel(double speed)
{
    return QStringLiteral("%1×").arg(clampVoiceSpeed(speed), 0, 'f', 1);
}

QString voiceSpeedHint(double speed)
{
    const double rate = clampVoiceSpeed(speed);
    if (rate <= 0.8) {
        return QStringLiteral("语气更舒缓，适合讲解");
    }
    if (rate >= 1.4) {
        return QStringLiteral("节奏更快，适合快节奏口播");
    }
    if (rate < 1.0) {
        return QStringLiteral("稍慢，吐字更清楚");
    }
    if (rate > 1.0) {
        return QStringLiteral("稍快，节奏更紧凑");
    }
    return QStringLiteral("默认语速，自然清晰");
}

StudioData::MixcutScriptStats scriptStats(const QString &script, double speed)
{
    StudioData::MixcutScriptStats stats =
        StudioData::mixcutScriptStats(script);
    const double rate = clampVoiceSpeed(speed);
    if (qFuzzyCompare(rate, 1.0)) {
        return stats;
    }
    stats.seconds = qMax(1, qRound(stats.seconds / rate));
    stats.durationLabel = StudioData::formatElapsed(stats.seconds * 1000);
    return stats;
}

/* ------------------------------------------------------------------ */
/* 生成过程                                                             */
/* ------------------------------------------------------------------ */

DigitalRun initialRun(const DigitalProject &project, int runId)
{
    DigitalRun run;
    run.runId = runId;
    run.stage = Stage::Parse;
    run.durationLabel = scriptStats(project.script, project.voiceSpeed).durationLabel;

    const QVector<QPair<Stage, QString>> stages = {
        {Stage::Parse, QStringLiteral("解析文案")},
        {Stage::Voice, QStringLiteral("合成语音")},
        {Stage::Drive, QStringLiteral("驱动数字人")},
        {Stage::Render, QStringLiteral("渲染成片")}};
    for (const QPair<Stage, QString> &item : stages) {
        StageState stage;
        stage.key = item.first;
        stage.label = item.second;
        stage.detail = QStringLiteral("等待开始");
        run.stages.append(stage);
    }
    return run;
}

/* ------------------------------------------------------------------ */
/* 成片结果                                                             */
/* ------------------------------------------------------------------ */

DigitalResult makeResult(const DigitalProject &project, qint64 generatedAt)
{
    const DigitalAvatar avatar =
        project.hasAvatar ? project.avatar : demoAvatar();
    const DigitalVoice voice = getVoice(project.voiceId, project.clonedVoices);
    QString script = project.script.trimmed();
    if (script.isEmpty()) {
        script = generateScript(project.prompt, 0);
    }
    const StudioData::MixcutScriptStats stats =
        scriptStats(script, project.voiceSpeed);
    const DigitalTemplate tmpl = getTemplate(project.templateId);
    const ResultCopy derived = resultCopy(script, tmpl);
    const QString title = project.scriptTitle.trimmed().isEmpty()
        ? derived.title
        : project.scriptTitle.trimmed();
    const QString description = project.scriptDescription.trimmed().isEmpty()
        ? derived.description
        : project.scriptDescription.trimmed();
    QStringList tags = project.scriptTags;
    for (QString &tag : tags) {
        tag = tag.trimmed();
        if (!tag.isEmpty() && !tag.startsWith(QLatin1Char('#'))) {
            tag.prepend(QLatin1Char('#'));
        }
    }
    tags.removeAll(QString());
    if (tags.isEmpty()) {
        tags = derived.tags;
    }
    const QString projectName =
        (shortCaption(title, 16).isEmpty() ? tmpl.name : shortCaption(title, 16))
        + QStringLiteral(" · 数字人口播");
    const int subtitleCount = qMax(6, qRound(stats.chars / 9.0));

    DigitalResult result;
    result.id = QStringLiteral("digital-%1").arg(generatedAt);
    result.projectName = projectName;
    result.title = title;
    result.description = description;
    result.tags = tags;
    result.avatarId = avatar.id;
    result.avatarName = avatar.name;
    result.avatarLook = avatar.look;
    result.avatarPreset = avatar.preset;
    result.avatarAccent = avatar.accent;
    result.avatarResolution = avatar.resolution;
    result.avatarDuration = avatar.duration;
    result.avatarSize = avatar.size;
    result.avatarFilePath = avatar.filePath;
    result.voiceId = project.voiceId;
    result.voiceName = voice.name;
    result.voiceLabel = voice.label;
    result.voiceCloned = voice.cloned;
    result.voiceSpeed = clampVoiceSpeed(project.voiceSpeed);
    result.templateId = tmpl.id;
    result.ratio = project.ratio;
    result.durationLabel = stats.durationLabel;
    result.fileSize = digitalFileSize(stats.seconds, project.ratio);
    result.generatedAt = generatedAt;
    result.sourceLabel =
        QStringLiteral("视频形象 · %1").arg(avatar.name);
    result.scriptPrompt = project.prompt;
    result.script = script;
    result.subtitleCount = subtitleCount;
    result.mouthSync = QStringLiteral("已对齐");
    result.draftGenerated = false;
    result.voiceModel = voice.cloned ? voice.cloneModel : QStringLiteral("seed-tts-2.0");
    result.highlights = {
        {QStringLiteral("数字人形象"),
         QStringLiteral("%1 · 视频驱动").arg(avatar.name)},
        {QStringLiteral("配音音色"),
         QStringLiteral("%1 · %2%3")
             .arg(voice.name,
                  voice.cloned ? QStringLiteral("我的声音") : voice.label,
                  qFuzzyCompare(clampVoiceSpeed(project.voiceSpeed), 1.0)
                      ? QString()
                      : QStringLiteral(" · 语速 %1")
                            .arg(voiceSpeedLabel(project.voiceSpeed)))},
        {QStringLiteral("包装模板"), tmpl.name},
        {QStringLiteral("口型同步"), QStringLiteral("已对齐")},
        {QStringLiteral("智能字幕"),
         QStringLiteral("%1 条 · 关键词高亮").arg(subtitleCount)},
        {QStringLiteral("BGM"), tmpl.bgm},
    };
    return result;
}

/* ------------------------------------------------------------------ */
/* 历史记录序列化                                                       */
/* ------------------------------------------------------------------ */

QJsonObject resultToJson(const DigitalResult &result)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), result.id);
    object.insert(QStringLiteral("projectName"), result.projectName);
    object.insert(QStringLiteral("title"), result.title);
    object.insert(QStringLiteral("description"), result.description);
    QJsonArray tags;
    for (const QString &tag : result.tags) {
        tags.append(tag);
    }
    object.insert(QStringLiteral("tags"), tags);
    object.insert(QStringLiteral("avatarId"), result.avatarId);
    object.insert(QStringLiteral("avatarName"), result.avatarName);
    object.insert(QStringLiteral("avatarLook"), avatarLookKey(result.avatarLook));
    object.insert(QStringLiteral("avatarPreset"), result.avatarPreset);
    object.insert(QStringLiteral("avatarAccent"),
                  result.avatarAccent.name(QColor::HexArgb));
    object.insert(QStringLiteral("avatarResolution"), result.avatarResolution);
    object.insert(QStringLiteral("avatarDuration"), result.avatarDuration);
    object.insert(QStringLiteral("avatarSize"), result.avatarSize);
    object.insert(QStringLiteral("avatarFilePath"), result.avatarFilePath);
    object.insert(QStringLiteral("voiceId"), result.voiceId);
    object.insert(QStringLiteral("voiceName"), result.voiceName);
    object.insert(QStringLiteral("voiceLabel"), result.voiceLabel);
    object.insert(QStringLiteral("voiceCloned"), result.voiceCloned);
    object.insert(QStringLiteral("voiceSpeed"), result.voiceSpeed);
    object.insert(QStringLiteral("templateId"), result.templateId);
    object.insert(QStringLiteral("ratio"), result.ratio);
    object.insert(QStringLiteral("durationLabel"), result.durationLabel);
    object.insert(QStringLiteral("fileSize"), result.fileSize);
    object.insert(QStringLiteral("generatedAt"),
                  static_cast<double>(result.generatedAt));
    object.insert(QStringLiteral("sourceLabel"), result.sourceLabel);
    object.insert(QStringLiteral("scriptPrompt"), result.scriptPrompt);
    object.insert(QStringLiteral("script"), result.script);
    object.insert(QStringLiteral("subtitleCount"), result.subtitleCount);
    object.insert(QStringLiteral("mouthSync"), result.mouthSync);
    object.insert(QStringLiteral("draftGenerated"), result.draftGenerated);
    object.insert(QStringLiteral("filePath"), result.filePath);
    object.insert(QStringLiteral("draftPath"), result.draftPath);
    object.insert(QStringLiteral("previewPath"), result.previewPath);
    object.insert(QStringLiteral("videoUrl"), result.videoUrl);
    object.insert(QStringLiteral("bgmName"), result.bgmName);
    object.insert(QStringLiteral("voiceModel"), result.voiceModel);
    QJsonArray highlights;
    for (const QPair<QString, QString> &item : result.highlights) {
        QJsonObject entry;
        entry.insert(QStringLiteral("label"), item.first);
        entry.insert(QStringLiteral("value"), item.second);
        highlights.append(entry);
    }
    object.insert(QStringLiteral("highlights"), highlights);
    return object;
}

DigitalResult resultFromJson(const QJsonObject &object)
{
    DigitalResult result;
    result.id = object.value(QStringLiteral("id")).toString();
    result.projectName = object.value(QStringLiteral("projectName")).toString();
    result.title = object.value(QStringLiteral("title")).toString();
    result.description = object.value(QStringLiteral("description")).toString();
    for (const QJsonValue &tag : object.value(QStringLiteral("tags")).toArray()) {
        result.tags.append(tag.toString());
    }
    result.avatarId = object.value(QStringLiteral("avatarId")).toString();
    result.avatarName = object.value(QStringLiteral("avatarName")).toString();
    result.avatarLook =
        avatarLookFromKey(object.value(QStringLiteral("avatarLook")).toString());
    result.avatarPreset = object.value(QStringLiteral("avatarPreset")).toBool(true);
    const QString accentKey =
        object.value(QStringLiteral("avatarAccent")).toString();
    if (!accentKey.isEmpty()) {
        result.avatarAccent = QColor(accentKey);
    }
    result.avatarResolution =
        object.value(QStringLiteral("avatarResolution")).toString();
    result.avatarDuration =
        object.value(QStringLiteral("avatarDuration")).toString();
    result.avatarSize = object.value(QStringLiteral("avatarSize")).toString();
    result.avatarFilePath =
        object.value(QStringLiteral("avatarFilePath")).toString();
    result.voiceId = object.value(QStringLiteral("voiceId")).toString();
    result.voiceName = object.value(QStringLiteral("voiceName")).toString();
    result.voiceLabel = object.value(QStringLiteral("voiceLabel")).toString();
    result.voiceCloned = object.value(QStringLiteral("voiceCloned")).toBool();
    result.voiceSpeed = clampVoiceSpeed(
        object.value(QStringLiteral("voiceSpeed")).toDouble(1.0));
    result.templateId = object.value(QStringLiteral("templateId")).toString();
    result.ratio = object.value(QStringLiteral("ratio")).toString();
    result.durationLabel =
        object.value(QStringLiteral("durationLabel")).toString();
    result.fileSize = object.value(QStringLiteral("fileSize")).toString();
    result.generatedAt = static_cast<qint64>(
        object.value(QStringLiteral("generatedAt")).toDouble());
    result.sourceLabel = object.value(QStringLiteral("sourceLabel")).toString();
    result.scriptPrompt = object.value(QStringLiteral("scriptPrompt")).toString();
    result.script = object.value(QStringLiteral("script")).toString();
    result.subtitleCount =
        object.value(QStringLiteral("subtitleCount")).toInt();
    result.mouthSync = object.value(QStringLiteral("mouthSync")).toString();
    result.draftGenerated =
        object.value(QStringLiteral("draftGenerated")).toBool(true);
    result.filePath = object.value(QStringLiteral("filePath")).toString();
    result.draftPath = object.value(QStringLiteral("draftPath")).toString();
    result.previewPath = object.value(QStringLiteral("previewPath")).toString();
    result.videoUrl = object.value(QStringLiteral("videoUrl")).toString();
    result.bgmName = object.value(QStringLiteral("bgmName")).toString();
    result.voiceModel = object.value(QStringLiteral("voiceModel")).toString();
    for (const QJsonValue &value :
         object.value(QStringLiteral("highlights")).toArray()) {
        const QJsonObject entry = value.toObject();
        result.highlights.append(
            {entry.value(QStringLiteral("label")).toString(),
             entry.value(QStringLiteral("value")).toString()});
    }
    return result;
}

} // namespace DigitalData
