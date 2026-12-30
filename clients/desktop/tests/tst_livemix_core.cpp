// LiveMix 客户端纯逻辑单元测试（Qt Test）。
// 直接编译 clients/desktop/src 中的纯逻辑实现文件；不修改客户端源码。

#include <QtTest>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QTemporaryDir>

#include "core/MediaUtils.h"
#include "data/ClipTypes.h"
#include "data/LlmModels.h"
#include "mixcut/MixcutEditPlanBuilder.h"
#include "mixcut/MixcutTypes.h"
#include "oral/OralTrimPlan.h"
#include "oral/OralTypes.h"
#include "services/CaptionTiming.h"
#include "services/SrtExport.h"

namespace {

AsrUtterance makeAsrUtterance(const QString &text, qint64 startMs, qint64 endMs,
                              const QVector<AsrWord> &words = {})
{
    AsrUtterance utterance;
    utterance.text = text;
    utterance.startMs = startMs;
    utterance.endMs = endMs;
    utterance.words = words;
    return utterance;
}

Oral::Utterance makeOralUtterance(const QString &text, qint64 startMs, qint64 endMs,
                                  const QVector<Oral::Word> &words)
{
    Oral::Utterance utterance;
    utterance.text = text;
    utterance.startMs = startMs;
    utterance.endMs = endMs;
    utterance.words = words;
    return utterance;
}

Mixcut::MaterialLibrary makeLibrary()
{
    Mixcut::MaterialLibrary library;

    Mixcut::MaterialAsset video;
    video.id = QStringLiteral("asset-video");
    video.name = QStringLiteral("video.mp4");
    video.kind = Mixcut::MaterialKind::Video;
    video.width = 1080;
    video.height = 1920;
    video.durationMs = 20000;

    Mixcut::MaterialClip videoClip;
    videoClip.id = QStringLiteral("clip-video");
    videoClip.assetId = video.id;
    videoClip.assetName = video.name;
    videoClip.path = video.name;
    videoClip.kind = Mixcut::MaterialKind::Video;
    videoClip.sourceInMs = 0;
    videoClip.sourceOutMs = 20000;
    videoClip.durationMs = 20000;
    videoClip.width = 1080;
    videoClip.height = 1920;
    videoClip.quality = 85;
    videoClip.role = Mixcut::MaterialRole::Scene;
    videoClip.tags = {QStringLiteral("家庭"), QStringLiteral("理财")};
    video.clips.append(videoClip);
    library.assets.append(video);

    Mixcut::MaterialAsset image;
    image.id = QStringLiteral("asset-image");
    image.name = QStringLiteral("image.png");
    image.kind = Mixcut::MaterialKind::Image;
    image.width = 1080;
    image.height = 1920;

    Mixcut::MaterialClip imageClip;
    imageClip.id = QStringLiteral("clip-image");
    imageClip.assetId = image.id;
    imageClip.assetName = image.name;
    imageClip.path = image.name;
    imageClip.kind = Mixcut::MaterialKind::Image;
    imageClip.durationMs = 8000;
    imageClip.width = 1080;
    imageClip.height = 1920;
    imageClip.quality = 70;
    imageClip.role = Mixcut::MaterialRole::Product;
    imageClip.tags = {QStringLiteral("产品")};
    image.clips.append(imageClip);
    library.assets.append(image);

    return library;
}

} // namespace

class TestLiveMixCore : public QObject
{
    Q_OBJECT

private slots:
    void asrVerboseJsonParsesSegmentsWordsAndMetadata();
    void asrVerboseJsonFallsBackToWholeText();
    void asrTranscriptCacheRoundTrip();
    void clipTaskStepNames();
    void sourceActiveTasksSummarizeBySource();
    void clipTaskOptionsSnapshotRoundTrip();
    void llmModelsCatalogAndResolve();

    void captionBalancedSplit();
    void captionWordTiming();
    void captionKeepsNumbersAndWords();

    void srtExportFullTranscript();

    void oralTrimRemovesFillersAndSilence();
    void oralTrimRejectsExcessiveFillers();
    void oralTrimSafetyFallbacks();

    void mixcutShotCountAndPresetNames();
    void mixcutSubtitlesAreBounded();
    void mixcutMainShotsCoverTimeline();
    void mixcutOverlaysStayInBounds();

    void mediaUtilsFormattingAndPaths();
    void mediaUtilsHlsDuration();
    void mediaUtilsSanitize();
};

void TestLiveMixCore::asrVerboseJsonParsesSegmentsWordsAndMetadata()
{
    const QJsonObject json = QJsonDocument::fromJson(R"({
        "text": " 你好世界。第二句。 ",
        "duration": 2.5,
        "segments": [
            {
                "text": "你好世界。",
                "start": 0.0,
                "end": 1.5,
                "confidence": 0.9,
                "speaker": "spk1",
                "words": [
                    {"word": "你", "start": 0.0, "end": 0.5},
                    {"text": "好", "start": 0.5, "end": 1.5}
                ]
            },
            {
                "text": "第二句。",
                "start": 1.5,
                "end": 2.5,
                "speaker_id": 2,
                "confidence": "0.85"
            },
            {
                "text": "第三句。",
                "start": 2.5,
                "end": 3.0,
                "additions": {"speaker": "3"}
            },
            {"text": "", "start": 0.0, "end": 1.0},
            {"text": "无效时间", "start": 3.0, "end": 2.0}
        ]
    })").object();

    const AsrTranscript transcript = AsrTranscript::fromOpenAiVerboseJson(json);
    QVERIFY(!transcript.isEmpty());
    QCOMPARE(transcript.text, QStringLiteral("你好世界。第二句。"));
    QCOMPARE(transcript.utterances.size(), 3);

    const AsrUtterance &first = transcript.utterances.at(0);
    QCOMPARE(first.text, QStringLiteral("你好世界。"));
    QCOMPARE(first.startMs, qint64(0));
    QCOMPARE(first.endMs, qint64(1500));
    QCOMPARE(first.speaker, QStringLiteral("spk1"));
    QCOMPARE(first.confidence, 90.0);
    QCOMPARE(first.words.size(), 2);
    QCOMPARE(first.words.at(0).text, QStringLiteral("你"));
    QCOMPARE(first.words.at(0).startMs, qint64(0));
    QCOMPARE(first.words.at(0).endMs, qint64(500));
    // 逐词字段兼容 word / text 两种写法。
    QCOMPARE(first.words.at(1).text, QStringLiteral("好"));
    QCOMPARE(first.words.at(1).endMs, qint64(1500));

    const AsrUtterance &second = transcript.utterances.at(1);
    QCOMPARE(second.speaker, QStringLiteral("2"));
    QCOMPARE(second.confidence, 85.0);
    QVERIFY(second.words.isEmpty());

    // 火山原始结构把说话人放在 additions.speaker。
    const AsrUtterance &third = transcript.utterances.at(2);
    QCOMPARE(third.text, QStringLiteral("第三句。"));
    QCOMPARE(third.speaker, QStringLiteral("3"));
    QCOMPARE(third.confidence, -1.0);

    QCOMPARE(transcript.durationMs(), qint64(3000));
    QCOMPARE(transcript.speakerCount(), 3);
    QCOMPARE(transcript.averageConfidence(), 87.5);

    // 少数返回把说话人包成对象，也提取编号 / 标签。
    const QJsonObject objectSpeaker = QJsonDocument::fromJson(R"({
        "text": "对象说话人。",
        "segments": [{
            "text": "对象说话人。",
            "start": 0.0,
            "end": 1.0,
            "speaker": {"id": "4"}
        }]
    })").object();
    const AsrTranscript objectTranscript =
        AsrTranscript::fromOpenAiVerboseJson(objectSpeaker);
    QCOMPARE(objectTranscript.utterances.size(), 1);
    QCOMPARE(objectTranscript.utterances.first().speaker, QStringLiteral("4"));
}

void TestLiveMixCore::asrVerboseJsonFallsBackToWholeText()
{
    const QJsonObject json = QJsonDocument::fromJson(R"({
        "text": "没有分句时退化为整段文本",
        "duration": 3.5
    })").object();
    const AsrTranscript transcript = AsrTranscript::fromOpenAiVerboseJson(json);
    QCOMPARE(transcript.utterances.size(), 1);
    QCOMPARE(transcript.utterances.first().text,
             QStringLiteral("没有分句时退化为整段文本"));
    QCOMPARE(transcript.utterances.first().startMs, qint64(0));
    QCOMPARE(transcript.utterances.first().endMs, qint64(3500));
    QCOMPARE(transcript.averageConfidence(), -1.0);
    QCOMPARE(transcript.speakerCount(), 0);

    const AsrTranscript empty = AsrTranscript::fromOpenAiVerboseJson(QJsonObject());
    QVERIFY(empty.isEmpty());
    QCOMPARE(empty.durationMs(), qint64(0));
}

void TestLiveMixCore::asrTranscriptCacheRoundTrip()
{
    AsrTranscript transcript;
    transcript.text = QStringLiteral("第一句。第二句。");
    AsrUtterance utterance = makeAsrUtterance(
        QStringLiteral("第一句。"), 100, 900,
        {{QStringLiteral("第"), 100, 300}, {QStringLiteral("一"), 300, 900}});
    utterance.speaker = QStringLiteral("speaker_1");
    utterance.confidence = 88.5;
    transcript.utterances.append(utterance);
    transcript.utterances.append(makeAsrUtterance(QStringLiteral("第二句。"), 900, 1600));

    const QJsonObject cached = transcript.toJson();
    QString error;
    const AsrTranscript restored = AsrTranscript::fromJson(cached, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(restored.text, transcript.text);
    QCOMPARE(restored.utterances.size(), 2);
    QCOMPARE(restored.utterances.at(0).startMs, qint64(100));
    QCOMPARE(restored.utterances.at(0).endMs, qint64(900));
    QCOMPARE(restored.utterances.at(0).speaker, QStringLiteral("speaker_1"));
    QCOMPARE(restored.utterances.at(0).confidence, 88.5);
    QCOMPARE(restored.utterances.at(0).words.size(), 2);
    QCOMPARE(restored.utterances.at(0).words.at(1).endMs, qint64(900));
    QCOMPARE(restored.durationMs(), qint64(1600));
    QCOMPARE(restored.toJson(), cached);

    // 旧缓存没有 start_ms/end_ms 时，用逐词时间线推导句子起止。
    const QJsonObject legacy = QJsonDocument::fromJson(R"({
        "utterances": [{
            "text": "旧缓存",
            "words": [
                {"text": "旧", "start_time": 200, "end_time": 500},
                {"text": "缓存", "start_time": 600, "end_time": 900}
            ]
        }]
    })").object();
    const AsrTranscript fromLegacy = AsrTranscript::fromJson(legacy);
    QCOMPARE(fromLegacy.utterances.size(), 1);
    QCOMPARE(fromLegacy.utterances.first().startMs, qint64(200));
    QCOMPARE(fromLegacy.utterances.first().endMs, qint64(900));

    QString emptyError;
    const AsrTranscript empty = AsrTranscript::fromJson(QJsonObject(), &emptyError);
    QVERIFY(empty.isEmpty());
    QVERIFY(!emptyError.isEmpty());
}

void TestLiveMixCore::clipTaskStepNames()
{
    QCOMPARE(clipTaskStepName(0), QStringLiteral("ASR 转写"));
    QCOMPARE(clipTaskStepName(1), QStringLiteral("AI 选片"));
    QCOMPARE(clipTaskStepName(2), QStringLiteral("生成草稿"));
    QCOMPARE(clipTaskStepName(99), QStringLiteral("处理中"));
}

void TestLiveMixCore::sourceActiveTasksSummarizeBySource()
{
    auto makeTask = [](qint64 id, qint64 sourceId, ClipTaskStatus status,
                       qint64 createdAtMs) {
        ClipTask task;
        task.id = id;
        task.sourceId = sourceId;
        task.status = status;
        task.createdAtMs = createdAtMs;
        task.message = QStringLiteral("msg-%1").arg(id);
        return task;
    };

    QVector<ClipTask> tasks;
    // A：运行中的任务优先于更早入队的排队任务，并统计同源其它活跃任务数。
    tasks.append(makeTask(10, 1, ClipTaskStatus::Running, 999));
    tasks.append(makeTask(11, 1, ClipTaskStatus::Queued, 200));
    tasks.append(makeTask(12, 1, ClipTaskStatus::Queued, 300));
    // B：单个排队任务。
    tasks.append(makeTask(20, 2, ClipTaskStatus::Queued, 100));
    // C：已结束任务不进入活跃视图。
    tasks.append(makeTask(30, 3, ClipTaskStatus::Completed, 10));
    tasks.append(makeTask(31, 3, ClipTaskStatus::Failed, 20));
    // D：同源多个排队任务，展示最早入队的一个并标记额外数量。
    tasks.append(makeTask(40, 4, ClipTaskStatus::Queued, 50));
    tasks.append(makeTask(41, 4, ClipTaskStatus::Queued, 400));

    const QVector<SourceActiveTask> active = activeTasksBySource(tasks);
    QCOMPARE(active.size(), 3);

    const auto findSource = [&active](qint64 sourceId) {
        for (const SourceActiveTask &view : active) {
            if (view.sourceId == sourceId) {
                return view;
            }
        }
        return SourceActiveTask();
    };

    const SourceActiveTask a = findSource(1);
    QVERIFY(a.isValid());
    QCOMPARE(a.taskId, qint64(10));
    QCOMPARE(a.status, ClipTaskStatus::Running);
    QCOMPARE(a.queuedPosition, 0);
    QCOMPARE(a.extraActiveCount, 2);
    QCOMPARE(a.message, QStringLiteral("msg-10"));

    // 排队位次按全局入队顺序编号：D(50)=1、B(100)=2、A(200)=3、A(300)=4、D(400)=5。
    const SourceActiveTask b = findSource(2);
    QVERIFY(b.isValid());
    QCOMPARE(b.taskId, qint64(20));
    QCOMPARE(b.status, ClipTaskStatus::Queued);
    QCOMPARE(b.queuedPosition, 2);
    QCOMPARE(b.extraActiveCount, 0);

    const SourceActiveTask d = findSource(4);
    QVERIFY(d.isValid());
    QCOMPARE(d.taskId, qint64(40));
    QCOMPARE(d.status, ClipTaskStatus::Queued);
    QCOMPARE(d.queuedPosition, 1);
    QCOMPARE(d.extraActiveCount, 1);

    QVERIFY(!findSource(3).isValid());
    QVERIFY(activeTasksBySource({}).isEmpty());
}

void TestLiveMixCore::clipTaskOptionsSnapshotRoundTrip()
{
    // 默认值快照：序列化后解析应完全还原。
    const ClipTaskOptions defaults;
    const QJsonObject defaultJson = clipTaskOptionsToJson(defaults);
    QCOMPARE(defaultJson.value(QStringLiteral("promptText")).toString(), QString());
    QCOMPARE(defaultJson.value(QStringLiteral("promptLabel")).toString(), QString());
    QCOMPARE(defaultJson.value(QStringLiteral("targetClipCount")).toInt(-99), -1);
    QCOMPARE(defaultJson.value(QStringLiteral("llmModel")).toString(), QString());
    QCOMPARE(defaultJson.value(QStringLiteral("speedAuto")).toBool(), true);
    QCOMPARE(defaultJson.value(QStringLiteral("fixedSpeed")).toDouble(), 1.0);
    QCOMPARE(defaultJson.value(QStringLiteral("bilingualSubtitles")).toBool(), false);
    QCOMPARE(defaultJson.value(QStringLiteral("transitions")).toBool(), true);
    QCOMPARE(defaultJson.value(QStringLiteral("effects")).toBool(), true);
    QCOMPARE(defaultJson.value(QStringLiteral("filters")).toBool(), true);
    QCOMPARE(defaultJson.value(QStringLiteral("stickers")).toBool(), true);
    QCOMPARE(defaultJson.value(QStringLiteral("bgm")).toBool(), true);
    QCOMPARE(defaultJson.value(QStringLiteral("sfx")).toBool(), true);
    QCOMPARE(defaultJson.value(QStringLiteral("dedup")).toBool(), true);
    bool ok = false;
    const ClipTaskOptions parsedDefaults =
        clipTaskOptionsFromString(clipTaskOptionsToString(defaults), &ok);
    QVERIFY(ok);
    QCOMPARE(parsedDefaults.promptText, defaults.promptText);
    QCOMPARE(parsedDefaults.promptLabel, defaults.promptLabel);
    QCOMPARE(parsedDefaults.targetClipCount, defaults.targetClipCount);
    QCOMPARE(parsedDefaults.llmModel, defaults.llmModel);
    QCOMPARE(parsedDefaults.speedAuto, defaults.speedAuto);
    QCOMPARE(parsedDefaults.fixedSpeed, defaults.fixedSpeed);
    QCOMPARE(parsedDefaults.bilingualSubtitles, defaults.bilingualSubtitles);
    QCOMPARE(parsedDefaults.transitions, defaults.transitions);
    QCOMPARE(parsedDefaults.effects, defaults.effects);
    QCOMPARE(parsedDefaults.filters, defaults.filters);
    QCOMPARE(parsedDefaults.stickers, defaults.stickers);
    QCOMPARE(parsedDefaults.bgm, defaults.bgm);
    QCOMPARE(parsedDefaults.sfx, defaults.sfx);
    QCOMPARE(parsedDefaults.dedup, defaults.dedup);

    // 非默认值逐字段往返。
    ClipTaskOptions options;
    options.promptText = QStringLiteral("请挑选卖点清晰的片段");
    options.promptLabel = QStringLiteral("自定义提示词");
    options.targetClipCount = 7;
    options.llmModel = QStringLiteral("deepseek-chat");
    options.speedAuto = false;
    options.fixedSpeed = 1.35;
    options.bilingualSubtitles = true;
    options.transitions = false;
    options.effects = false;
    options.filters = false;
    options.stickers = false;
    options.bgm = false;
    options.sfx = false;
    options.dedup = false;
    const QJsonObject json = clipTaskOptionsToJson(options);
    QCOMPARE(json.value(QStringLiteral("promptText")).toString(),
             options.promptText);
    QCOMPARE(json.value(QStringLiteral("promptLabel")).toString(),
             options.promptLabel);
    QCOMPARE(json.value(QStringLiteral("targetClipCount")).toInt(), 7);
    QCOMPARE(json.value(QStringLiteral("llmModel")).toString(),
             options.llmModel);
    QVERIFY(!json.contains(QStringLiteral("apiKey")));
    const ClipTaskOptions roundTrip = clipTaskOptionsFromJson(json);
    QCOMPARE(roundTrip.promptText, options.promptText);
    QCOMPARE(roundTrip.promptLabel, options.promptLabel);
    QCOMPARE(roundTrip.targetClipCount, 7);
    QCOMPARE(roundTrip.llmModel, options.llmModel);
    QCOMPARE(roundTrip.speedAuto, false);
    QCOMPARE(roundTrip.fixedSpeed, 1.35);
    QCOMPARE(roundTrip.bilingualSubtitles, true);
    QCOMPARE(roundTrip.transitions, false);
    QCOMPARE(roundTrip.effects, false);
    QCOMPARE(roundTrip.filters, false);
    QCOMPARE(roundTrip.stickers, false);
    QCOMPARE(roundTrip.bgm, false);
    QCOMPARE(roundTrip.sfx, false);
    QCOMPARE(roundTrip.dedup, false);

    // 缺失字段按默认值补齐，错误类型忽略。
    QJsonObject partial;
    partial.insert(QStringLiteral("promptLabel"), QStringLiteral("仅标签"));
    partial.insert(QStringLiteral("targetClipCount"), QStringLiteral("bad"));
    partial.insert(QStringLiteral("speedAuto"), QStringLiteral("no"));
    partial.insert(QStringLiteral("unknown"), 123);
    const ClipTaskOptions partialParsed = clipTaskOptionsFromJson(partial);
    QCOMPARE(partialParsed.promptLabel, QStringLiteral("仅标签"));
    QVERIFY(partialParsed.promptText.isEmpty());
    QCOMPARE(partialParsed.targetClipCount, -1);
    QCOMPARE(partialParsed.speedAuto, true);
    QCOMPARE(partialParsed.fixedSpeed, 1.0);
    QVERIFY(partialParsed.effects);

    // 空字符串 / 非 JSON / 非对象 JSON 均判为失败并返回默认值。
    ok = true;
    const ClipTaskOptions emptyParsed = clipTaskOptionsFromString(QString(), &ok);
    QVERIFY(!ok);
    QVERIFY(emptyParsed.promptText.isEmpty());
    QCOMPARE(emptyParsed.targetClipCount, -1);
    ok = true;
    clipTaskOptionsFromString(QStringLiteral("not-json"), &ok);
    QVERIFY(!ok);
    ok = true;
    clipTaskOptionsFromString(QStringLiteral("[1,2,3]"), &ok);
    QVERIFY(!ok);
    QVERIFY(clipTaskOptionsFromString(QStringLiteral("{}"), &ok).targetClipCount == -1);
    QVERIFY(ok);
}

void TestLiveMixCore::llmModelsCatalogAndResolve()
{
    const QVector<LlmModels::ModelInfo> models = LlmModels::supported();
    QCOMPARE(models.size(), 20);
    QSet<QString> ids;
    for (const LlmModels::ModelInfo &model : models) {
        QVERIFY(!model.id.isEmpty());
        QVERIFY(!model.name.isEmpty());
        QVERIFY(!model.provider.isEmpty());
        QVERIFY(!model.priceInput.isEmpty());
        QVERIFY(!model.priceOutput.isEmpty());
        QVERIFY(!ids.contains(model.id));
        ids.insert(model.id);
        QVERIFY(LlmModels::find(model.id) != nullptr);
        QVERIFY(!LlmModels::searchText(model).isEmpty());
    }
    // 文档中的代表性模型与厂商别名都应可被检索到。
    QVERIFY(ids.contains(QStringLiteral("gpt-6-luna")));
    QVERIFY(ids.contains(QStringLiteral("qwen3.8-flash")));
    QVERIFY(ids.contains(QStringLiteral("deepseek-flash")));
    QVERIFY(ids.contains(QStringLiteral("doubao-seed-evolving")));
    QVERIFY(ids.contains(QStringLiteral("gemini-3.1-flash-lite")));
    QVERIFY(LlmModels::find(QStringLiteral("not-a-model")) == nullptr);
    QVERIFY(LlmModels::find(QString()) == nullptr);

    const LlmModels::ModelInfo *deepseek = LlmModels::find(QStringLiteral("deepseek-flash"));
    QVERIFY(deepseek != nullptr);
    const QString deepseekSearch = LlmModels::searchText(*deepseek);
    QVERIFY(deepseekSearch.contains(QStringLiteral("deepseek-flash")));
    QVERIFY(deepseekSearch.contains(QStringLiteral("深度求索")));
    QVERIFY(deepseekSearch.contains(QStringLiteral("轻快")));
    const LlmModels::ModelInfo *qwen = LlmModels::find(QStringLiteral("qwen3.8-flash"));
    QVERIFY(qwen != nullptr);
    QVERIFY(LlmModels::searchText(*qwen).contains(QStringLiteral("通义")));

    // 自动（空字符串）与当前实现默认模型保持一致。
    QCOMPARE(LlmModels::defaultModelId(), QStringLiteral("qwen3.8-flash"));
    QCOMPARE(LlmModels::resolve(QString()), QStringLiteral("qwen3.8-flash"));
    QCOMPARE(LlmModels::resolve(QStringLiteral("   ")), QStringLiteral("qwen3.8-flash"));
    QCOMPARE(LlmModels::resolve(QStringLiteral(" deepseek-flash ")),
             QStringLiteral("deepseek-flash"));
}

void TestLiveMixCore::captionBalancedSplit()
{
    // 33 个汉字按 15 字上限均衡拆成 11/11/11，而不是 15/15/3。
    const QString text = QStringLiteral(
        "一二三四五六七八九十一二三四五六七八九十一二三四五六七八九十一二三");
    QCOMPARE(text.size(), 33);
    AsrUtterance utterance = makeAsrUtterance(text, 0, 3300);
    const QVector<TimedCaption> captions =
        CaptionTiming::splitUtterance(utterance, 15);
    QCOMPARE(captions.size(), 3);
    QCOMPARE(captions.at(0).text.size(), 11);
    QCOMPARE(captions.at(1).text.size(), 11);
    QCOMPARE(captions.at(2).text.size(), 11);
    QCOMPARE(captions.at(0).text + captions.at(1).text + captions.at(2).text, text);

    // 没有词级时间线时按字数比例分摊，且首尾严格落在句级区间内。
    QCOMPARE(captions.first().startMs, qint64(0));
    QCOMPARE(captions.last().endMs, qint64(3300));
    for (int i = 1; i < captions.size(); ++i) {
        QVERIFY(captions.at(i).startMs >= captions.at(i - 1).endMs);
    }
}

void TestLiveMixCore::captionWordTiming()
{
    AsrUtterance utterance = makeAsrUtterance(
        QStringLiteral("你好世界"), 0, 400,
        {
            {QStringLiteral("你"), 0, 100},
            {QStringLiteral("好"), 100, 200},
            {QStringLiteral("世"), 200, 300},
            {QStringLiteral("界"), 300, 400},
        });
    const QVector<TimedCaption> captions =
        CaptionTiming::splitUtterance(utterance, 2);
    QCOMPARE(captions.size(), 2);
    QCOMPARE(captions.at(0).text, QStringLiteral("你好"));
    QCOMPARE(captions.at(0).startMs, qint64(0));
    QCOMPARE(captions.at(0).endMs, qint64(200));
    QCOMPARE(captions.at(1).text, QStringLiteral("世界"));
    QCOMPARE(captions.at(1).startMs, qint64(200));
    QCOMPARE(captions.at(1).endMs, qint64(400));

    // 逐词时间线对不上文本时必须安全退回按比例分摊，而不是产生错位或空结果。
    AsrUtterance mismatch = makeAsrUtterance(
        QStringLiteral("你好世界"), 1000, 3000,
        {{QStringLiteral("完"), 0, 1000}});
    const QVector<TimedCaption> fallback =
        CaptionTiming::splitUtterance(mismatch, 2);
    QCOMPARE(fallback.size(), 2);
    QCOMPARE(fallback.first().startMs, qint64(1000));
    QCOMPARE(fallback.last().endMs, qint64(3000));
    QCOMPARE(fallback.first().text + fallback.last().text,
             QStringLiteral("你好世界"));
}

void TestLiveMixCore::captionKeepsNumbersAndWords()
{
    AsrUtterance numberUtterance = makeAsrUtterance(
        QStringLiteral("最低只要100%正品原价29.3元hello"), 0, 3000);
    const QVector<TimedCaption> pieces =
        CaptionTiming::splitUtterance(numberUtterance, 8);
    QString joined;
    bool has100 = false;
    bool has293 = false;
    bool hasHello = false;
    for (const TimedCaption &caption : pieces) {
        joined += caption.text;
        QVERIFY(!caption.text.isEmpty());
        has100 = has100 || caption.text.contains(QStringLiteral("100"));
        has293 = has293 || caption.text.contains(QStringLiteral("29.3"));
        hasHello = hasHello || caption.text.contains(QStringLiteral("hello"));
    }
    // Unicode 标点（含 %）会被清理，但数字/英文单词必须完整落在同一条字幕里。
    QVERIFY(has100);
    QVERIFY(has293);
    QVERIFY(hasHello);
    QVERIFY(!joined.contains(QLatin1Char('%')));
    QCOMPARE(joined.remove(QLatin1Char(' ')),
             QStringLiteral("最低只要100正品原价29.3元hello"));

    AsrUtterance sentenceUtterance = makeAsrUtterance(
        QStringLiteral("价格是29.3元，100%正品。"), 0, 4000);
    const QVector<TimedCaption> sentences =
        CaptionTiming::splitUtterance(sentenceUtterance, 15);
    QCOMPARE(sentences.size(), 2);
    QCOMPARE(sentences.at(0).text, QStringLiteral("价格是29.3元"));
    QCOMPARE(sentences.at(1).text, QStringLiteral("100正品"));
}

void TestLiveMixCore::srtExportFullTranscript()
{
    QCOMPARE(SrtExport::formatTimestamp(0), QStringLiteral("00:00:00,000"));
    QCOMPARE(SrtExport::formatTimestamp(-5), QStringLiteral("00:00:00,000"));
    QCOMPARE(SrtExport::formatTimestamp(3723004), QStringLiteral("01:02:03,004"));
    QCOMPARE(SrtExport::formatTimestamp(360000000), QStringLiteral("100:00:00,000"));
    QVERIFY(SrtExport::buildFullTranscript(AsrTranscript()).isEmpty());

    AsrTranscript transcript;
    AsrUtterance first = makeAsrUtterance(QStringLiteral("欢迎来到直播间。"), 0, 2500);
    AsrUtterance blank = makeAsrUtterance(QStringLiteral("   "), 2500, 3000);
    // 乱序、缺结束时间与多行文本都应被整理为合法 SRT。
    AsrUtterance third = makeAsrUtterance(QStringLiteral("第三句\r\n第二行"), 6000, 0);
    AsrUtterance second = makeAsrUtterance(QStringLiteral("今天讲羽绒服。"), 3000, 5000);
    transcript.utterances = {third, blank, second, first};

    const QString expected =
        QStringLiteral(
            "1\n"
            "00:00:00,000 --> 00:00:02,500\n"
            "欢迎来到直播间。\n"
            "\n"
            "2\n"
            "00:00:03,000 --> 00:00:05,000\n"
            "今天讲羽绒服。\n"
            "\n"
            "3\n"
            "00:00:06,000 --> 00:00:07,000\n"
            "第三句\n"
            "第二行\n"
            "\n");
    QCOMPARE(SrtExport::buildFullTranscript(transcript), expected);
}

void TestLiveMixCore::oralTrimRemovesFillersAndSilence()
{
    Oral::SpeechAnalysis speech;
    speech.durationMs = 10000;
    speech.text = QStringLiteral("嗯今天天气不错");
    speech.utterances.append(makeOralUtterance(
        speech.text, 0, 2400,
        {
            {QStringLiteral("嗯"), 0, 200},
            {QStringLiteral("今天"), 600, 1200},
            {QStringLiteral("天气"), 1300, 1800},
            {QStringLiteral("不错"), 1900, 2400},
        }));

    QVector<Oral::FillerCut> cuts;
    cuts.append({0, 0, QStringLiteral("语气词")});

    Oral::TrimStats stats;
    const QVector<Oral::TrimRange> keep =
        Oral::buildTrimKeepRanges(speech, cuts, 10000, &stats);
    QCOMPARE(keep.size(), 1);
    QCOMPARE(keep.first().startMs, qint64(280)); // 词尾 200ms + 80ms 余量
    QCOMPARE(keep.first().endMs, qint64(2600));  // 末尾保留 200ms 自然收尾
    QCOMPARE(keep.first().durationMs(), qint64(2320));
    QCOMPARE(stats.fillerCount, 1);
    QCOMPARE(stats.silenceCount, 1); // 片尾长静音
    QCOMPARE(stats.removedMs, qint64(7680));
    QCOMPARE(stats.outputDurationMs, qint64(2320));
    QCOMPARE(stats.keepRangeCount, 1);
    QVERIFY(!stats.fillerCutsRejected);
    QCOMPARE(stats.sourceDurationMs, qint64(10000));
}

void TestLiveMixCore::oralTrimRejectsExcessiveFillers()
{
    Oral::SpeechAnalysis speech;
    speech.durationMs = 10000;
    speech.text = QStringLiteral("一二三四五六七八九十");
    QVector<Oral::Word> words;
    for (int i = 0; i < 10; ++i) {
        const QString word = QStringLiteral("一二三四五六七八九十").mid(i, 1);
        words.append({word, i * 1000, (i + 1) * 1000});
    }
    speech.utterances.append(makeOralUtterance(speech.text, 0, 10000, words));

    // 删除区间超过总时长 25%：整体放弃语气词删除，只保留原片。
    QVector<Oral::FillerCut> aggressive;
    aggressive.append({0, 3, QStringLiteral("疑似过度判断")});

    Oral::TrimStats stats;
    const QVector<Oral::TrimRange> keep =
        Oral::buildTrimKeepRanges(speech, aggressive, 10000, &stats);
    QVERIFY(stats.fillerCutsRejected);
    QCOMPARE(stats.fillerCount, 0);
    QCOMPARE(stats.silenceCount, 0);
    QCOMPARE(keep.size(), 1);
    QCOMPARE(keep.first().startMs, qint64(0));
    QCOMPARE(keep.first().endMs, qint64(10000));
    QCOMPARE(stats.outputDurationMs, qint64(10000));
}

void TestLiveMixCore::oralTrimSafetyFallbacks()
{
    Oral::TrimStats stats;
    QVERIFY(Oral::buildTrimKeepRanges(Oral::SpeechAnalysis(), {}, 0, &stats).isEmpty());
    QVERIFY(Oral::buildTrimKeepRanges(Oral::SpeechAnalysis(), {}, 5000, &stats).isEmpty());

    // 语音只占 0–200ms，加上末尾 200ms 余量后保留仍不足 500ms：整段放弃剪口。
    Oral::SpeechAnalysis shortSpeech;
    shortSpeech.durationMs = 5000;
    shortSpeech.utterances.append(makeOralUtterance(
        QStringLiteral("很短"), 0, 200,
        {{QStringLiteral("很"), 0, 100}, {QStringLiteral("短"), 100, 200}}));
    Oral::TrimStats shortStats;
    const QVector<Oral::TrimRange> shortKeep =
        Oral::buildTrimKeepRanges(shortSpeech, {}, 5000, &shortStats);
    QVERIFY(shortKeep.isEmpty());
    QCOMPARE(shortStats.sourceDurationMs, qint64(5000));
    QCOMPARE(shortStats.outputDurationMs, qint64(5000));

    // 越界的语气词词序号被忽略，不影响正常保留区间。
    Oral::SpeechAnalysis speech;
    speech.durationMs = 2000;
    speech.utterances.append(makeOralUtterance(
        QStringLiteral("正常"), 0, 2000,
        {{QStringLiteral("正常"), 0, 2000}}));
    QVector<Oral::FillerCut> badCuts;
    badCuts.append({99, 100, QStringLiteral("越界")});
    Oral::TrimStats badStats;
    const QVector<Oral::TrimRange> keep =
        Oral::buildTrimKeepRanges(speech, badCuts, 2000, &badStats);
    QCOMPARE(badStats.fillerCount, 0);
    QCOMPARE(keep.size(), 1);
    QCOMPARE(keep.first().startMs, qint64(0));
    QCOMPARE(keep.first().endMs, qint64(2000));
}

void TestLiveMixCore::mixcutShotCountAndPresetNames()
{
    QCOMPARE(Mixcut::targetMainShotCount(-1), 4);
    QCOMPARE(Mixcut::targetMainShotCount(0), 4);
    QCOMPARE(Mixcut::targetMainShotCount(3200), 4);
    QCOMPARE(Mixcut::targetMainShotCount(32000), 10);
    QCOMPARE(Mixcut::targetMainShotCount(10LL * 60 * 1000), 40);

    QCOMPARE(Mixcut::subtitlePresetName(Mixcut::SubtitlePreset::Keyword),
             QStringLiteral("智能关键词"));
    QCOMPARE(Mixcut::subtitlePresetName(Mixcut::SubtitlePreset::Big),
             QStringLiteral("大字强调"));
    QCOMPARE(Mixcut::subtitlePresetName(Mixcut::SubtitlePreset::Minimal),
             QStringLiteral("极简白字"));
}

void TestLiveMixCore::mixcutSubtitlesAreBounded()
{
    Mixcut::SpeechAnalysis speech;
    speech.durationMs = 6000;
    Mixcut::Utterance utterance;
    utterance.text = QStringLiteral("今天我们来聊聊家庭理财，先留出备用金。");
    utterance.startMs = 0;
    utterance.endMs = 4000;
    speech.utterances.append(utterance);

    Mixcut::SemanticAnalysis semantics;
    semantics.title = QStringLiteral("家庭理财的秘密");
    semantics.keywords = {QStringLiteral("理财"), QStringLiteral("备用金")};
    Mixcut::SemanticSegment segment;
    segment.startMs = 0;
    segment.endMs = 6000;
    segment.title = QStringLiteral("开场");
    segment.type = Mixcut::SegmentType::Point;
    segment.keywords = {QStringLiteral("理财")};
    segment.visualHint = QStringLiteral("家庭");
    semantics.segments.append(segment);

    Mixcut::Canvas canvas;
    canvas.width = 1080;
    canvas.height = 1920;

    const Mixcut::SubtitlePlan plan = Mixcut::buildSubtitles(
        speech, semantics, Mixcut::SubtitlePreset::Keyword, canvas, true);
    QCOMPARE(plan.preset, Mixcut::SubtitlePreset::Keyword);
    QVERIFY(plan.titleFx);
    QCOMPARE(plan.titleText, QStringLiteral("家庭理财的秘密"));
    QVERIFY(!plan.cues.isEmpty());
    QCOMPARE(plan.titleStartMs, qint64(0));
    QVERIFY(plan.titleEndMs > plan.titleStartMs);
    QVERIFY(plan.titleEndMs <= speech.durationMs);

    qint64 previousEnd = 0;
    for (const Mixcut::SubtitleCue &cue : plan.cues) {
        QVERIFY(!cue.text.isEmpty());
        QVERIFY(!cue.text.endsWith(QChar(0xFF0C))); // ，
        QVERIFY(!cue.text.endsWith(QChar(0x3002))); // 。
        QVERIFY(cue.startMs >= previousEnd);
        QVERIFY(cue.endMs > cue.startMs);
        QVERIFY(cue.endMs <= speech.durationMs);
        QVERIFY2(cue.text.size() <= 15, qPrintable(cue.text));
        QVERIFY(!cue.animation.isEmpty());
        previousEnd = cue.endMs;
    }
}

void TestLiveMixCore::mixcutMainShotsCoverTimeline()
{
    const Mixcut::MaterialLibrary library = makeLibrary();
    Mixcut::SpeechAnalysis speech;
    speech.durationMs = 12000;
    Mixcut::SemanticAnalysis semantics;
    semantics.keywords = {QStringLiteral("理财")};
    Mixcut::SemanticSegment segment;
    segment.startMs = 0;
    segment.endMs = 12000;
    segment.type = Mixcut::SegmentType::Point;
    segment.keywords = {QStringLiteral("理财")};
    semantics.segments.append(segment);

    QVector<Mixcut::Shot> raw;
    Mixcut::Shot first;
    first.clipId = QStringLiteral("clip-video");
    first.startMs = 0;
    first.endMs = 4000;
    first.transition = QStringLiteral("叠化");
    raw.append(first);

    // 非法 clipId 必须丢弃，中间 1 秒空档与片尾空档由本地补齐。
    Mixcut::Shot invalid;
    invalid.clipId = QStringLiteral("missing-clip");
    invalid.startMs = 3000;
    invalid.endMs = 5000;
    raw.append(invalid);

    Mixcut::Shot second;
    second.clipId = QStringLiteral("clip-image");
    second.startMs = 5000;
    second.endMs = 9000;
    raw.append(second);

    const QVector<Mixcut::Shot> shots = Mixcut::normalizeMainShots(
        raw, library, speech, semantics, true);
    QVERIFY(!shots.isEmpty());
    QCOMPARE(shots.first().startMs, qint64(0));
    QCOMPARE(shots.last().endMs, qint64(12000));
    qint64 cursor = 0;
    for (const Mixcut::Shot &shot : shots) {
        QVERIFY2(library.clipById(shot.clipId) != nullptr, qPrintable(shot.clipId));
        QCOMPARE(shot.startMs, cursor);
        QVERIFY(shot.endMs > shot.startMs);
        QVERIFY(shot.endMs - shot.startMs <= 6200);
        cursor = shot.endMs;
    }
    QCOMPARE(cursor, speech.durationMs);

    // transitions=false 时必须清空所有转场。
    const QVector<Mixcut::Shot> noTransitions = Mixcut::normalizeMainShots(
        raw, library, speech, semantics, false);
    for (const Mixcut::Shot &shot : noTransitions) {
        QVERIFY(shot.transition.isEmpty());
    }

    // 没有任何可用素材/时长时返回空，不产生越界镜头。
    Mixcut::MaterialLibrary emptyLibrary;
    QVERIFY(Mixcut::normalizeMainShots(raw, emptyLibrary, speech, semantics, true)
                .isEmpty());
    Mixcut::SpeechAnalysis zeroSpeech;
    QVERIFY(Mixcut::normalizeMainShots(raw, library, zeroSpeech, semantics, true)
                .isEmpty());
}

void TestLiveMixCore::mixcutOverlaysStayInBounds()
{
    const Mixcut::MaterialLibrary library = makeLibrary();
    Mixcut::SpeechAnalysis speech;
    speech.durationMs = 12000;
    Mixcut::SemanticAnalysis semantics;

    QVector<Mixcut::Shot> main;
    Mixcut::Shot base;
    base.clipId = QStringLiteral("clip-video");
    base.startMs = 0;
    base.endMs = 12000;
    main.append(base);

    QVector<Mixcut::Shot> raw;
    Mixcut::Shot overlay;
    overlay.clipId = QStringLiteral("clip-image");
    overlay.startMs = 1000;
    overlay.endMs = 9000; // 超过 6 秒，应截断
    overlay.position = Mixcut::PipPosition::BottomRight;
    raw.append(overlay);

    const QVector<Mixcut::Shot> overlays = Mixcut::normalizeOverlays(
        raw, main, library, speech, semantics);
    QVERIFY(!overlays.isEmpty());
    QVERIFY(overlays.size() <= 4);
    for (const Mixcut::Shot &shot : overlays) {
        QVERIFY(library.clipById(shot.clipId) != nullptr);
        QVERIFY(shot.startMs >= 0);
        QVERIFY(shot.endMs <= speech.durationMs);
        QVERIFY(shot.durationMs() >= 1500);
        QVERIFY(shot.durationMs() <= 6000);
        QVERIFY(shot.transition.isEmpty());
    }
    for (int i = 1; i < overlays.size(); ++i) {
        QVERIFY(overlays.at(i).startMs >= overlays.at(i - 1).endMs);
    }

    // 缺少主镜头或素材库为空时不做画中画。
    QVERIFY(Mixcut::normalizeOverlays(raw, {}, library, speech, semantics).isEmpty());
    Mixcut::MaterialLibrary emptyLibrary;
    QVERIFY(Mixcut::normalizeOverlays(raw, main, emptyLibrary, speech, semantics)
                .isEmpty());
}

void TestLiveMixCore::mediaUtilsFormattingAndPaths()
{
    QCOMPARE(MediaUtils::formatDuration(0), QStringLiteral("00:00"));
    QCOMPARE(MediaUtils::formatDuration(-100), QStringLiteral("00:00"));
    QCOMPARE(MediaUtils::formatDuration(59000), QStringLiteral("00:59"));
    QCOMPARE(MediaUtils::formatDuration(60000), QStringLiteral("01:00"));
    QCOMPARE(MediaUtils::formatDuration(3661000), QStringLiteral("1:01:01"));

    QCOMPARE(MediaUtils::formatByteSize(0), QStringLiteral("0 B"));
    QCOMPARE(MediaUtils::formatByteSize(-5), QStringLiteral("0 B"));
    QCOMPARE(MediaUtils::formatByteSize(1024), QStringLiteral("1 KB"));
    QCOMPARE(MediaUtils::formatByteSize(1024 * 1024), QStringLiteral("1.0 MB"));
    QCOMPARE(MediaUtils::formatByteSize(1024LL * 1024 * 1024),
             QStringLiteral("1.00 GB"));

    QVERIFY(MediaUtils::isWithinDirectory(QStringLiteral("/a/b"),
                                          QStringLiteral("/a/b")));
    QVERIFY(MediaUtils::isWithinDirectory(QStringLiteral("/a/b"),
                                          QStringLiteral("/a/b/c.mp4")));
    QVERIFY(!MediaUtils::isWithinDirectory(QStringLiteral("/a/b"),
                                           QStringLiteral("/a/bc")));
    QVERIFY(!MediaUtils::isWithinDirectory(QStringLiteral("/a/b"),
                                           QStringLiteral("/a/b/../bc")));
    QVERIFY(!MediaUtils::isWithinDirectory(QString(), QStringLiteral("/a/b")));

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QCOMPARE(MediaUtils::directorySize(dir.path() + QStringLiteral("/missing")),
             qint64(0));
    QFile rootFile(dir.filePath(QStringLiteral("a.bin")));
    QVERIFY(rootFile.open(QIODevice::WriteOnly));
    rootFile.write(QByteArray(123, 'a'));
    rootFile.close();
    const QString nested = dir.filePath(QStringLiteral("sub"));
    QVERIFY(QDir().mkpath(nested));
    QFile nestedFile(nested + QStringLiteral("/b.bin"));
    QVERIFY(nestedFile.open(QIODevice::WriteOnly));
    nestedFile.write(QByteArray(77, 'b'));
    nestedFile.close();
    QCOMPARE(MediaUtils::directorySize(dir.path()), qint64(200));

    QCOMPARE(MediaUtils::probeReadAccess(rootFile.fileName()),
             MediaUtils::ReadAccess::Readable);
    QCOMPARE(MediaUtils::probeReadAccess(dir.filePath(QStringLiteral("nope"))),
             MediaUtils::ReadAccess::NotFound);
}

void TestLiveMixCore::mediaUtilsHlsDuration()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString playlist = dir.filePath(QStringLiteral("index.m3u8"));
    QFile file(playlist);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write("#EXTM3U\n"
               "#EXT-X-TARGETDURATION:3\n"
               "#EXTINF:1.500,\n"
               "segment_0.ts\n"
               "#EXTINF:2.250,\n"
               "segment_1.ts\n"
               "#EXT-X-ENDLIST\n");
    file.close();
    QCOMPARE(MediaUtils::hlsPlaylistDurationMs(playlist), qint64(3750));
    QCOMPARE(MediaUtils::hlsPlaylistDurationMs(
                 dir.filePath(QStringLiteral("missing.m3u8"))),
             qint64(0));
}

void TestLiveMixCore::mediaUtilsSanitize()
{
    QCOMPARE(MediaUtils::sanitizeFileComponent(
                 QStringLiteral("a/b:c*?\"<>|%d")),
             QStringLiteral("a_b_c_______d"));
    QCOMPARE(MediaUtils::sanitizeFileComponent(QStringLiteral("... abc  ")),
             QStringLiteral(" abc"));
    QCOMPARE(MediaUtils::sanitizeFileComponent(QString()),
             QStringLiteral("recording"));
    QCOMPARE(MediaUtils::sanitizeFileComponent(QStringLiteral("abcdef"), 3),
             QStringLiteral("abc"));
    QVERIFY(MediaUtils::isPermissionErrorMessage(
        QStringLiteral("open failed: Permission denied")));
    QVERIFY(MediaUtils::isPermissionErrorMessage(QStringLiteral("权限不足")));
    QVERIFY(!MediaUtils::isPermissionErrorMessage(QStringLiteral("not found")));
}

QTEST_GUILESS_MAIN(TestLiveMixCore)
#include "tst_livemix_core.moc"
