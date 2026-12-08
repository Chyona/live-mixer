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

struct StageLogSeed {
    qint64 at = 0;
    QString text;
    StudioData::Tone tone = StudioData::Tone::Info;
};

struct StageSeed {
    Stage key = Stage::Parse;
    QString label;
    qint64 durationMs = 0;
    QString doneDetail;
    QVector<StageLogSeed> logs;
};

struct RunContext {
    DigitalAvatar avatar;
    DigitalVoice voice;
    StudioData::MixcutScriptStats stats;
    DigitalTemplate tmpl;
    QStringList keywords;
    QStringList captions;
    int subtitleCount = 0;
    int frames = 0;
    QString dimensions;
    QString bgm;
    qint64 totalMs = 0;
};

QVector<StageSeed> buildStageSeeds(const RunContext &ctx)
{
    QVector<StageSeed> seeds;
    StageSeed parse;
    parse.key = Stage::Parse;
    parse.label = QStringLiteral("解析文案");
    parse.durationMs = 3000;
    parse.doneDetail = QStringLiteral("%1 句 · %2 字")
                           .arg(ctx.stats.sentences)
                           .arg(ctx.stats.chars);
    parse.logs = {
        {300, QStringLiteral("读取 AI 口播文案，共 %1 字").arg(ctx.stats.chars),
         StudioData::Tone::Info},
        {1200,
         QStringLiteral("按语义切成 %1 句，标注重音与停顿")
             .arg(ctx.stats.sentences),
         StudioData::Tone::Ai},
        {2300,
         QStringLiteral("提取关键词：%1")
             .arg(ctx.keywords.mid(0, 4).join(QStringLiteral("、"))),
         StudioData::Tone::Ai},
    };
    seeds.append(parse);

    StageSeed voice;
    voice.key = Stage::Voice;
    voice.label = QStringLiteral("合成语音");
    voice.durationMs = 4200;
    voice.doneDetail = QStringLiteral("%1 · %2").arg(ctx.voice.name,
                                                     ctx.stats.durationLabel);
    voice.logs = {
        {300,
         QStringLiteral("加载%1「%2」，按句合成配音")
             .arg(ctx.voice.cloned ? QStringLiteral("克隆音色")
                                   : QStringLiteral("音色"),
                  ctx.voice.name),
         StudioData::Tone::Info},
        {1500, QStringLiteral("重音、停顿与语气已按文案自动标注"),
         StudioData::Tone::Ai},
        {3200,
         QStringLiteral("配音与时间轴对齐完成 · %1").arg(ctx.stats.durationLabel),
         StudioData::Tone::Ok},
    };
    seeds.append(voice);

    StageSeed drive;
    drive.key = Stage::Drive;
    drive.label = QStringLiteral("驱动数字人");
    drive.durationMs = 5200;
    drive.doneDetail = QStringLiteral("口型同步 98.6% · 表情自然");
    drive.logs = {
        {300,
         QStringLiteral("载入数字人形象「%1」· 视频驱动").arg(ctx.avatar.name),
         StudioData::Tone::Info},
        {1400, QStringLiteral("逐帧驱动口型，与语音音素实时对齐"),
         StudioData::Tone::Ai},
        {2900, QStringLiteral("同步生成眨眼、点头与自然微表情"),
         StudioData::Tone::Ai},
        {4400, QStringLiteral("口型同步率 98.6%，画面稳定"),
         StudioData::Tone::Ok},
    };
    seeds.append(drive);

    StageSeed render;
    render.key = Stage::Render;
    render.label = QStringLiteral("渲染成片");
    render.durationMs = 4800;
    render.doneDetail = QStringLiteral("%1 · 30fps").arg(ctx.dimensions);
    render.logs = {
        {400,
         QStringLiteral("应用包装模板「%1」· %2")
             .arg(ctx.tmpl.name, ctx.tmpl.tagline),
         StudioData::Tone::Ai},
        {900,
         QStringLiteral("开始云渲染 %1 · 30fps").arg(ctx.dimensions),
         StudioData::Tone::Info},
        {1700,
         QStringLiteral("合成字幕与 BGM，已渲染 %1/%2 帧")
             .arg(qRound(ctx.frames * 0.32))
             .arg(ctx.frames),
         StudioData::Tone::Info},
        {3200,
         QStringLiteral("混音完成，已渲染 %1/%2 帧")
             .arg(qRound(ctx.frames * 0.7))
             .arg(ctx.frames),
         StudioData::Tone::Info},
        {4400, QStringLiteral("成片已生成，自动下载到本地"),
         StudioData::Tone::Ok},
    };
    seeds.append(render);

    return seeds;
}

RunContext makeRunContext(const DigitalProject &project)
{
    RunContext ctx;
    ctx.avatar = project.hasAvatar ? project.avatar : demoAvatar();
    ctx.stats = StudioData::mixcutScriptStats(project.script);
    ctx.voice = getVoice(project.voiceId, project.clonedVoices);
    ctx.tmpl = getTemplate(project.templateId);
    ctx.keywords = keywords(project.script, ctx.tmpl);
    ctx.captions = scriptLines(project.script);
    if (ctx.captions.isEmpty()) {
        ctx.captions = {ctx.stats.lines.value(0)};
    }
    ctx.subtitleCount = qMax(6, qRound(ctx.stats.chars / 9.0));
    ctx.frames = ctx.stats.seconds * 30;
    ctx.dimensions = ratioDimensions(project.ratio);
    ctx.bgm = ctx.tmpl.bgm;
    for (const StageSeed &seed : buildStageSeeds(ctx)) {
        ctx.totalMs += seed.durationMs;
    }
    return ctx;
}

double stageProgress(qint64 clamped, qint64 start, qint64 end)
{
    if (clamped >= end) {
        return 1.0;
    }
    if (clamped <= start) {
        return 0.0;
    }
    return static_cast<double>(clamped - start) / qMax<qint64>(1, end - start);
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

QString shortCaption(const QString &text, int maxLength)
{
    return StudioData::shortOralCaption(text, maxLength);
}

/* ------------------------------------------------------------------ */
/* 数字人形象                                                           */
/* ------------------------------------------------------------------ */

const QVector<DigitalAvatar> &presetAvatars()
{
    static const QVector<DigitalAvatar> avatars = [] {
        QVector<DigitalAvatar> list;
        auto add = [](const char *id, const char *name, AvatarLook look,
                      const char *duration) {
            DigitalAvatar avatar;
            avatar.id = QString::fromLatin1(id);
            avatar.name = QString::fromUtf8(name);
            avatar.preset = true;
            avatar.look = look;
            avatar.resolution = QStringLiteral("1080×1920");
            avatar.duration = QString::fromLatin1(duration);
            avatar.sample = true;
            return avatar;
        };
        list.append(add("avatar-luna", "Luna", AvatarLook::Luna, "00:12"));
        list.append(add("avatar-kai", "Kai", AvatarLook::Kai, "00:15"));
        list.append(add("avatar-mei", "小美", AvatarLook::Mei, "00:10"));
        return list;
    }();
    return avatars;
}

DigitalAvatar demoAvatar()
{
    return presetAvatars().first();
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
                             const QString &sampleLabel, int index)
{
    static const QVector<QPair<QColor, QColor>> palettes = {
        {QColor(QStringLiteral("#4C3A7A")), QColor(QStringLiteral("#A78BFA"))},
        {QColor(QStringLiteral("#0E5A64")), QColor(QStringLiteral("#55D6E0"))},
        {QColor(QStringLiteral("#7A3B4E")), QColor(QStringLiteral("#F2849E"))},
        {QColor(QStringLiteral("#2F5B43")), QColor(QStringLiteral("#7FD8A8"))}};
    const QPair<QColor, QColor> palette = palettes.at(qAbs(index) % palettes.size());
    DigitalVoice voice;
    voice.id = QStringLiteral("clone-%1").arg(QDateTime::currentMSecsSinceEpoch());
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
/* 生成过程                                                             */
/* ------------------------------------------------------------------ */

qint64 runTotalMs()
{
    // 解析 3s + 合成 4.2s + 驱动 5.2s + 渲染 4.8s。
    return 3'000 + 4'200 + 5'200 + 4'800;
}

DigitalRun computeRun(const DigitalProject &project, qint64 elapsedMs, int runId)
{
    const RunContext ctx = makeRunContext(project);
    const QVector<StageSeed> seeds = buildStageSeeds(ctx);
    const qint64 totalMs = ctx.totalMs > 0 ? ctx.totalMs : runTotalMs();
    const qint64 clamped = qBound<qint64>(0, elapsedMs, totalMs);
    const bool done = clamped >= totalMs;

    DigitalRun run;
    run.runId = runId;
    run.done = done;
    run.elapsedMs = clamped;
    run.totalMs = totalMs;
    run.progress =
        totalMs > 0 ? (static_cast<double>(clamped) / totalMs) * 100.0 : 0.0;
    run.etaSeconds =
        done ? 0 : static_cast<int>(std::ceil((totalMs - clamped) / 1000.0));
    run.stage = Stage::Render;
    run.durationLabel = ctx.stats.durationLabel;
    run.totalFrames = ctx.frames;

    qint64 offset = 0;
    QHash<Stage, qint64> starts;
    QHash<Stage, qint64> ends;
    for (const StageSeed &seed : seeds) {
        const qint64 start = offset;
        const qint64 end = start + seed.durationMs;
        starts.insert(seed.key, start);
        ends.insert(seed.key, end);
        offset = end;

        StageState stage;
        stage.key = seed.key;
        stage.label = seed.label;
        if (clamped >= end) {
            stage.status = StudioData::StageStatus::Done;
        } else if (clamped >= start) {
            stage.status = StudioData::StageStatus::Running;
        } else {
            stage.status = StudioData::StageStatus::Waiting;
        }
        stage.progress = clamped >= end
            ? 100.0
            : (clamped <= start
                   ? 0.0
                   : (static_cast<double>(clamped - start) / seed.durationMs)
                       * 100.0);

        QStringList stageLogTexts;
        for (int index = 0; index < seed.logs.size(); ++index) {
            const StageLogSeed &log = seed.logs.at(index);
            if (clamped < start + log.at) {
                continue;
            }
            LogEntry entry;
            entry.id = QStringLiteral("%1-%2")
                           .arg(static_cast<int>(seed.key))
                           .arg(index);
            entry.stage = seed.key;
            entry.atMs = start + log.at;
            entry.text = log.text;
            entry.tone = log.tone;
            run.logs.append(entry);
            stageLogTexts.append(log.text);
        }

        if (stage.status == StudioData::StageStatus::Running) {
            run.stage = seed.key;
        }
        if (stage.status == StudioData::StageStatus::Done) {
            stage.detail = seed.doneDetail;
        } else if (stage.status == StudioData::StageStatus::Running) {
            stage.detail = stageLogTexts.isEmpty() ? QStringLiteral("正在准备…")
                                                   : stageLogTexts.last();
        } else {
            stage.detail = QStringLiteral("等待上一步完成");
        }
        run.stages.append(stage);
    }

    const qint64 parseEnd = ends.value(Stage::Parse, 0);
    const qint64 voiceStart = starts.value(Stage::Voice, parseEnd);
    const qint64 voiceEnd = ends.value(Stage::Voice, voiceStart);
    const qint64 driveStart = starts.value(Stage::Drive, voiceEnd);
    const qint64 driveEnd = ends.value(Stage::Drive, driveStart);
    const qint64 renderStart = starts.value(Stage::Render, 0);
    const qint64 renderEnd = ends.value(Stage::Render, renderStart);

    const QStringList captions =
        ctx.captions.isEmpty() ? QStringList{ctx.stats.lines.value(0)}
                               : ctx.captions;
    const int captionIndex = qBound(
        0,
        static_cast<int>(std::floor(stageProgress(clamped, parseEnd, totalMs)
                                    * captions.size())),
        captions.size() - 1);
    if (clamped < 2600) {
        run.previewCaption = QStringLiteral("AI 正在拆解文案与语音节奏…");
    } else {
        run.previewCaption = captions.value(captionIndex);
    }
    const int keywordCount =
        qMin(ctx.keywords.size(),
             qRound(stageProgress(clamped, 0, parseEnd) * ctx.keywords.size()));
    run.previewKeywords = ctx.keywords.mid(0, keywordCount);
    run.voiceProgress = stageProgress(clamped, voiceStart, voiceEnd) * 100.0;
    run.mouthSyncProgress =
        stageProgress(clamped, driveStart, driveEnd) * 100.0;
    run.subtitleCount = qRound(
        stageProgress(clamped, renderStart, renderEnd) * ctx.subtitleCount);
    run.renderedFrames = qRound(
        stageProgress(clamped, renderStart, renderEnd) * ctx.frames);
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
        StudioData::mixcutScriptStats(script);
    const DigitalTemplate tmpl = getTemplate(project.templateId);
    const ResultCopy copy = resultCopy(script, tmpl);
    const int subtitleCount = qMax(6, qRound(stats.chars / 9.0));

    DigitalResult result;
    result.id = QStringLiteral("digital-%1").arg(generatedAt);
    result.projectName = copy.projectName;
    result.title = copy.title;
    result.description = copy.description;
    result.tags = copy.tags;
    result.avatarId = avatar.id;
    result.avatarName = avatar.name;
    result.avatarLook = avatar.look;
    result.avatarPreset = avatar.preset;
    result.avatarResolution = avatar.resolution;
    result.avatarDuration = avatar.duration;
    result.avatarSize = avatar.size;
    result.avatarFilePath = avatar.filePath;
    result.voiceId = project.voiceId;
    result.voiceName = voice.name;
    result.voiceLabel = voice.label;
    result.voiceCloned = voice.cloned;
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
    result.mouthSync = QStringLiteral("98.6%");
    result.draftGenerated = true;
    result.highlights = {
        {QStringLiteral("数字人形象"),
         QStringLiteral("%1 · 视频驱动").arg(avatar.name)},
        {QStringLiteral("配音音色"),
         QStringLiteral("%1 · %2")
             .arg(voice.name,
                  voice.cloned ? QStringLiteral("克隆音色") : voice.label)},
        {QStringLiteral("包装模板"), tmpl.name},
        {QStringLiteral("口型同步"), QStringLiteral("98.6%")},
        {QStringLiteral("智能字幕"),
         QStringLiteral("%1 条 · 关键词高亮").arg(subtitleCount)},
        {QStringLiteral("BGM"), tmpl.bgm},
    };
    return result;
}

QVector<DigitalResult> recentResults()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const qint64 hour = 60 * 60 * 1000;
    const qint64 day = 24 * hour;

    struct Seed {
        const char *templateId;
        int avatarIndex;
        const char *voiceId;
        const char *ratio;
        qint64 offsetMs;
        const char *prompt;
        const char *projectName;
        const char *title;
        const char *description;
        const char *tags;
    };
    const Seed seeds[] = {
        {"knowledge", 0, "zh_female_vv_uranus_bigtts", "9:16", 2 * hour,
         "夏天通勤防晒怎么选", nullptr, nullptr, nullptr, nullptr},
        {"business", 1, "zh_male_cixingjieshuonan_uranus_bigtts", "16:9",
         26 * hour, "油皮防晒闷痘原理", "早八护肤科普 · 数字人口播",
         "早八人 5 分钟护肤，数字人讲清每一步",
         "洁面、精华、防晒三步走，赶地铁也不慌。",
         "#数字人口播 #早八护肤 #通勤日常 #护肤科普"},
        {"finance", 2, "zh_female_shuangkuaisisi_uranus_bigtts", "9:16",
         3 * day, "通勤防晒好物推荐", "新品开箱种草 · 数字人口播",
         "开箱这支防晒，数字人替你先试用",
         "包装、质地、上脸肤感，一次讲清楚。",
         "#数字人口播 #开箱 #防晒推荐 #通勤好物"},
        {"knowledge", 0, "zh_female_wenroumama_uranus_bigtts", "16:9",
         6 * day, "敏感肌换季护肤顺序", "敏感肌护理 · 数字人口播",
         "换季敏感泛红？数字人讲清维稳三步",
         "精简护肤、修护屏障，敏感期别再叠加功效。",
         "#数字人口播 #敏感肌 #换季护肤 #屏障修护"},
        {"business", 1, "zh_male_shenyeboke_uranus_bigtts", "9:16",
         12 * day, "周末出行化妆包分享", "周末好物分享 · 数字人口播",
         "周末短途出行，化妆包只带这 5 样",
         "轻装出门，补涂和补妆都靠它们。",
         "#数字人口播 #周末出游 #化妆包 #好物分享"},
    };

    QVector<DigitalResult> results;
    for (const Seed &seed : seeds) {
        DigitalProject project;
        project.hasAvatar = true;
        project.avatar = presetAvatars().at(seed.avatarIndex);
        project.voiceId = QString::fromLatin1(seed.voiceId);
        project.prompt = QString::fromUtf8(seed.prompt);
        project.templateId = QString::fromLatin1(seed.templateId);
        project.analysis = Analysis::Ready;
        project.script = generateScript(project.prompt, 0);
        project.ratio = QString::fromLatin1(seed.ratio);
        DigitalResult result = makeResult(project, now - seed.offsetMs);
        if (seed.projectName) {
            result.projectName = QString::fromUtf8(seed.projectName);
            result.title = QString::fromUtf8(seed.title);
            result.description = QString::fromUtf8(seed.description);
            result.tags = QString::fromUtf8(seed.tags).split(QLatin1Char(' '));
        }
        results.append(result);
    }
    return results;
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
    object.insert(QStringLiteral("avatarResolution"), result.avatarResolution);
    object.insert(QStringLiteral("avatarDuration"), result.avatarDuration);
    object.insert(QStringLiteral("avatarSize"), result.avatarSize);
    object.insert(QStringLiteral("avatarFilePath"), result.avatarFilePath);
    object.insert(QStringLiteral("voiceId"), result.voiceId);
    object.insert(QStringLiteral("voiceName"), result.voiceName);
    object.insert(QStringLiteral("voiceLabel"), result.voiceLabel);
    object.insert(QStringLiteral("voiceCloned"), result.voiceCloned);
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
