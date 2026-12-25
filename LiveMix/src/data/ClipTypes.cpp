// 文件作用：ASR 转写结果的 JSON 编解码实现。
#include "ClipTypes.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>
#include <QSet>

#include <algorithm>

namespace {

QString speakerScalar(const QJsonValue &value)
{
    if (value.isString()) {
        const QString text = value.toString().trimmed();
        if (!text.isEmpty()) {
            return text;
        }
    } else if (value.isDouble()) {
        return QString::number(value.toInt());
    }
    return QString();
}

QString parseSpeakerFields(const QJsonObject &object)
{
    static const char *keys[] = {"speaker",     "speaker_id", "speakerId",
                                 "speaker_label", "speaker_name", "spk"};
    for (const char *key : keys) {
        const QJsonValue value = object.value(QLatin1String(key));
        QString speaker = speakerScalar(value);
        if (!speaker.isEmpty()) {
            return speaker;
        }
        if (value.isObject()) {
            // 少数返回把说话人包成对象，例如 speaker: {id: "1", label: "说话人 1"}。
            const QJsonObject nested = value.toObject();
            static const char *innerKeys[] = {"speaker", "speaker_id", "id",
                                              "label", "name"};
            for (const char *innerKey : innerKeys) {
                speaker =
                    speakerScalar(nested.value(QLatin1String(innerKey)));
                if (!speaker.isEmpty()) {
                    return speaker;
                }
            }
        }
    }
    return QString();
}

// 网关若透传说话人字段，字段名可能是 speaker / speaker_id / speaker_label；
// 火山原始结构把说话人放在 additions.speaker；数字编号也转成字符串，
// 界面与选片提示词统一按标签展示。
QString parseSpeaker(const QJsonObject &object)
{
    const QString direct = parseSpeakerFields(object);
    if (!direct.isEmpty()) {
        return direct;
    }
    static const char *nestedKeys[] = {"additions", "speaker_info", "speakerInfo"};
    for (const char *key : nestedKeys) {
        const QJsonValue nested = object.value(QLatin1String(key));
        if (nested.isObject()) {
            const QString speaker = parseSpeakerFields(nested.toObject());
            if (!speaker.isEmpty()) {
                return speaker;
            }
        }
    }
    return QString();
}

// 置信度既可能是 0–1 的小数，也可能是 0–100 的百分数；缺失时保持 -1。
double parseConfidence(const QJsonObject &object)
{
    if (!object.contains(QStringLiteral("confidence"))) {
        return -1.0;
    }
    const QJsonValue value = object.value(QStringLiteral("confidence"));
    bool ok = false;
    double confidence = 0.0;
    if (value.isDouble()) {
        confidence = value.toDouble();
        ok = true;
    } else if (value.isString()) {
        confidence = value.toString().toDouble(&ok);
    }
    if (!ok) {
        return -1.0;
    }
    if (confidence >= 0.0 && confidence <= 1.0) {
        confidence *= 100.0;
    }
    return confidence >= 0.0 && confidence <= 100.0 ? confidence : -1.0;
}

} // namespace

qint64 AsrTranscript::durationMs() const
{
    return utterances.isEmpty() ? 0 : utterances.last().endMs;
}

int AsrTranscript::speakerCount() const
{
    QSet<QString> speakers;
    for (const AsrUtterance &utterance : utterances) {
        const QString speaker = utterance.speaker.trimmed();
        if (!speaker.isEmpty()) {
            speakers.insert(speaker);
        }
    }
    return speakers.size();
}

double AsrTranscript::averageConfidence() const
{
    double total = 0.0;
    int count = 0;
    for (const AsrUtterance &utterance : utterances) {
        if (utterance.confidence >= 0.0) {
            total += utterance.confidence;
            ++count;
        }
    }
    return count > 0 ? total / count : -1.0;
}

AsrTranscript AsrTranscript::fromJson(const QJsonObject &data, QString *error)
{
    AsrTranscript transcript;
    transcript.text = data.value(QStringLiteral("text")).toString();

    const QJsonArray utterances = data.value(QStringLiteral("utterances")).toArray();
    transcript.utterances.reserve(utterances.size());
    for (const QJsonValue &value : utterances) {
        const QJsonObject object = value.toObject();
        AsrUtterance utterance;
        utterance.text = object.value(QStringLiteral("text")).toString();
        utterance.speaker = parseSpeaker(object);
        // 缓存里保存的已经是 0–100 的百分数，不再做 0–1 归一化。
        utterance.confidence =
            object.value(QStringLiteral("confidence")).toDouble(-1.0);

        const QJsonArray words = object.value(QStringLiteral("words")).toArray();
        utterance.words.reserve(words.size());
        for (const QJsonValue &wordValue : words) {
            const QJsonObject wordObject = wordValue.toObject();
            AsrWord word;
            word.text = wordObject.value(QStringLiteral("text")).toString();
            word.startMs = wordObject.value(QStringLiteral("start_time")).toInteger();
            word.endMs = wordObject.value(QStringLiteral("end_time")).toInteger();
            utterance.words.append(word);
        }

        // 缓存格式显式保存分句起止时间；旧缓存没有该字段时再用逐字时间线推导。
        const QJsonValue startValue = object.value(QStringLiteral("start_ms"));
        const QJsonValue endValue = object.value(QStringLiteral("end_ms"));
        bool hasRange = false;
        if (startValue.isDouble() && endValue.isDouble()) {
            utterance.startMs = startValue.toInteger();
            utterance.endMs = endValue.toInteger();
            hasRange = utterance.endMs > utterance.startMs;
        }
        if (!hasRange && !utterance.words.isEmpty()) {
            utterance.startMs = utterance.words.first().startMs;
            utterance.endMs = utterance.words.last().endMs;
        } else if (!hasRange && !transcript.utterances.isEmpty()) {
            // 没有任何时间线时退化为紧随上一句，避免时间线出现空洞。
            utterance.startMs = transcript.utterances.last().endMs;
            utterance.endMs = utterance.startMs;
        }

        if (!utterance.text.trimmed().isEmpty()) {
            transcript.utterances.append(utterance);
        }
    }

    if (transcript.isEmpty()) {
        if (error) {
            *error = QStringLiteral("ASR 返回结果为空。");
        }
        return AsrTranscript();
    }
    return transcript;
}

AsrTranscript AsrTranscript::fromOpenAiVerboseJson(const QJsonObject &json)
{
    AsrTranscript transcript;
    transcript.text = json.value(QStringLiteral("text")).toString().trimmed();

    // verbose_json 的分句与逐词时间线单位都是秒，这里统一转成毫秒。
    const QJsonArray segments = json.value(QStringLiteral("segments")).toArray();
    for (const QJsonValue &value : segments) {
        const QJsonObject segment = value.toObject();
        AsrUtterance utterance;
        utterance.text = segment.value(QStringLiteral("text")).toString().trimmed();
        utterance.startMs =
            qRound64(segment.value(QStringLiteral("start")).toDouble() * 1000.0);
        utterance.endMs =
            qRound64(segment.value(QStringLiteral("end")).toDouble() * 1000.0);
        // 说话人分离与置信度属于网关可选字段；没有时保持为空 / -1，
        // 过程页会显示通用的说话人标签与 “—”，不伪造数据。
        utterance.speaker = parseSpeaker(segment);
        utterance.confidence = parseConfidence(segment);
        if (utterance.text.isEmpty() || utterance.endMs <= utterance.startMs) {
            continue;
        }

        // 只收有效时间：网关没有透传 words 时该数组为空，字幕层会自动退回
        // 按文字长度分摊。
        const QJsonArray words = segment.value(QStringLiteral("words")).toArray();
        utterance.words.reserve(words.size());
        for (const QJsonValue &wordValue : words) {
            const QJsonObject wordObject = wordValue.toObject();
            AsrWord word;
            word.text = wordObject.value(QStringLiteral("word")).toString();
            if (word.text.isEmpty()) {
                word.text = wordObject.value(QStringLiteral("text")).toString();
            }
            word.startMs =
                qRound64(wordObject.value(QStringLiteral("start")).toDouble() * 1000.0);
            word.endMs =
                qRound64(wordObject.value(QStringLiteral("end")).toDouble() * 1000.0);
            if (word.text.isEmpty() || word.startMs < 0 || word.endMs <= word.startMs) {
                continue;
            }
            utterance.words.append(word);
        }

        transcript.utterances.append(utterance);
    }

    // 少数模型不返回 segments；退化成整段文本 + 总时长，至少保证可继续选片。
    if (transcript.utterances.isEmpty() && !transcript.text.isEmpty()) {
        AsrUtterance utterance;
        utterance.text = transcript.text;
        utterance.startMs = 0;
        utterance.endMs =
            qRound64(json.value(QStringLiteral("duration")).toDouble() * 1000.0);
        transcript.utterances.append(utterance);
    }
    return transcript;
}

QJsonObject AsrTranscript::toJson() const
{
    QJsonArray utteranceArray;
    for (const AsrUtterance &utterance : utterances) {
        QJsonArray wordArray;
        for (const AsrWord &word : utterance.words) {
            QJsonObject wordObject;
            wordObject.insert(QStringLiteral("text"), word.text);
            wordObject.insert(QStringLiteral("start_time"), word.startMs);
            wordObject.insert(QStringLiteral("end_time"), word.endMs);
            wordArray.append(wordObject);
        }

        QJsonObject utteranceObject;
        utteranceObject.insert(QStringLiteral("text"), utterance.text);
        // 网关 ASR 只返回分句时间线（无逐字时间线），必须显式保存起止时间，
        // 否则缓存复用时字幕与切片时间会丢失。
        utteranceObject.insert(QStringLiteral("start_ms"), utterance.startMs);
        utteranceObject.insert(QStringLiteral("end_ms"), utterance.endMs);
        utteranceObject.insert(QStringLiteral("words"), wordArray);
        if (!utterance.speaker.isEmpty()) {
            utteranceObject.insert(QStringLiteral("speaker"), utterance.speaker);
        }
        if (utterance.confidence >= 0.0) {
            utteranceObject.insert(QStringLiteral("confidence"), utterance.confidence);
        }
        utteranceArray.append(utteranceObject);
    }

    QJsonObject root;
    root.insert(QStringLiteral("text"), text);
    root.insert(QStringLiteral("utterances"), utteranceArray);
    return root;
}

QString clipTaskStepName(int step)
{
    switch (step) {
    case 0:
        return QStringLiteral("ASR 转写");
    case 1:
        return QStringLiteral("AI 选片");
    case 2:
        return QStringLiteral("生成草稿");
    default:
        return QStringLiteral("处理中");
    }
}

QJsonObject clipTaskOptionsToJson(const ClipTaskOptions &options)
{
    QJsonObject object;
    object.insert(QStringLiteral("promptText"), options.promptText);
    object.insert(QStringLiteral("promptLabel"), options.promptLabel);
    object.insert(QStringLiteral("targetClipCount"), options.targetClipCount);
    object.insert(QStringLiteral("llmModel"), options.llmModel);
    object.insert(QStringLiteral("speedAuto"), options.speedAuto);
    object.insert(QStringLiteral("fixedSpeed"), options.fixedSpeed);
    object.insert(QStringLiteral("bilingualSubtitles"), options.bilingualSubtitles);
    object.insert(QStringLiteral("transitions"), options.transitions);
    object.insert(QStringLiteral("effects"), options.effects);
    object.insert(QStringLiteral("filters"), options.filters);
    object.insert(QStringLiteral("stickers"), options.stickers);
    object.insert(QStringLiteral("bgm"), options.bgm);
    object.insert(QStringLiteral("sfx"), options.sfx);
    object.insert(QStringLiteral("dedup"), options.dedup);
    return object;
}

ClipTaskOptions clipTaskOptionsFromJson(const QJsonObject &object)
{
    ClipTaskOptions options;
    const QJsonValue promptText = object.value(QStringLiteral("promptText"));
    if (promptText.isString()) {
        options.promptText = promptText.toString();
    }
    const QJsonValue promptLabel = object.value(QStringLiteral("promptLabel"));
    if (promptLabel.isString()) {
        options.promptLabel = promptLabel.toString();
    }
    const QJsonValue targetClipCount = object.value(QStringLiteral("targetClipCount"));
    if (targetClipCount.isDouble()) {
        options.targetClipCount = targetClipCount.toInt(-1);
    }
    const QJsonValue llmModel = object.value(QStringLiteral("llmModel"));
    if (llmModel.isString()) {
        options.llmModel = llmModel.toString();
    }
    const auto readBool = [&object](const char *key, bool fallback) {
        const QJsonValue value = object.value(QLatin1String(key));
        return value.isBool() ? value.toBool() : fallback;
    };
    options.speedAuto = readBool("speedAuto", options.speedAuto);
    const QJsonValue fixedSpeed = object.value(QStringLiteral("fixedSpeed"));
    if (fixedSpeed.isDouble()) {
        options.fixedSpeed = fixedSpeed.toDouble(options.fixedSpeed);
    }
    options.bilingualSubtitles =
        readBool("bilingualSubtitles", options.bilingualSubtitles);
    options.transitions = readBool("transitions", options.transitions);
    options.effects = readBool("effects", options.effects);
    options.filters = readBool("filters", options.filters);
    options.stickers = readBool("stickers", options.stickers);
    options.bgm = readBool("bgm", options.bgm);
    options.sfx = readBool("sfx", options.sfx);
    options.dedup = readBool("dedup", options.dedup);
    return options;
}

QString clipTaskOptionsToString(const ClipTaskOptions &options)
{
    return QString::fromUtf8(
        QJsonDocument(clipTaskOptionsToJson(options)).toJson(QJsonDocument::Compact));
}

ClipTaskOptions clipTaskOptionsFromString(const QString &json, bool *ok)
{
    if (json.trimmed().isEmpty()) {
        if (ok) {
            *ok = false;
        }
        return ClipTaskOptions();
    }
    QJsonParseError parseError;
    const QJsonDocument document =
        QJsonDocument::fromJson(json.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (ok) {
            *ok = false;
        }
        return ClipTaskOptions();
    }
    if (ok) {
        *ok = true;
    }
    return clipTaskOptionsFromJson(document.object());
}

QVector<SourceActiveTask> activeTasksBySource(const QVector<ClipTask> &tasks)
{
    // 运行中的任务优先，其余按入队时间升序排列（与任务中心的排队位次一致）。
    QVector<const ClipTask *> active;
    active.reserve(tasks.size());
    for (const ClipTask &task : tasks) {
        if (task.status == ClipTaskStatus::Running
            || task.status == ClipTaskStatus::Queued) {
            active.append(&task);
        }
    }
    std::sort(active.begin(), active.end(),
              [](const ClipTask *a, const ClipTask *b) {
                  if (a->status != b->status) {
                      return a->status == ClipTaskStatus::Running;
                  }
                  if (a->createdAtMs != b->createdAtMs) {
                      return a->createdAtMs < b->createdAtMs;
                  }
                  return a->id < b->id;
              });

    // 排队位次按全局入队顺序编号，与任务中心「排队中」分区展示的位次一致。
    QHash<qint64, int> queuedPositions;
    int position = 0;
    for (const ClipTask *task : active) {
        if (task->status == ClipTaskStatus::Queued) {
            queuedPositions.insert(task->id, ++position);
        }
    }

    QVector<SourceActiveTask> result;
    QHash<qint64, int> indexBySource;
    for (const ClipTask *task : active) {
        const auto found = indexBySource.constFind(task->sourceId);
        if (found != indexBySource.constEnd()) {
            result[found.value()].extraActiveCount += 1;
            continue;
        }
        SourceActiveTask view;
        view.taskId = task->id;
        view.sourceId = task->sourceId;
        view.status = task->status;
        view.step = task->step;
        view.progress = task->progress;
        view.message = task->message;
        view.queuedPosition = queuedPositions.value(task->id, 0);
        indexBySource.insert(task->sourceId, result.size());
        result.append(view);
    }
    return result;
}
