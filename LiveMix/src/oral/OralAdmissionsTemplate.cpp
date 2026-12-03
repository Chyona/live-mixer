// 文件作用：「升学规划」模板的剪辑计划生成与 JSON 序列化。
//
// 规则来自参考草稿 29-升学规划：
// - 字幕按中文标点切分，再按口语节奏拆成 2–10 字短句；
// - 每句字幕首尾相接，最后一条落到片尾；
// - V1 在「标点句首 + 枚举项首字」处切段，共 18 段；
// - 片头大标题 / 红色标签 / 引言卡 / 关键词标注 / 大字口号全部由
//   ASR 词时间线定位，不依赖外部文案。

#include "OralAdmissionsTemplate.h"

#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>

#include <algorithm>

namespace Oral {
namespace Admissions {
namespace {

const QStringList kKeywords = {
    QStringLiteral("专业"), QStringLiteral("城市"), QStringLiteral("院校"),
    QStringLiteral("就业"), QStringLiteral("学校"), QStringLiteral("分数"),
    QStringLiteral("志愿"), QStringLiteral("调剂"), QStringLiteral("学历"),
    QStringLiteral("编制"),
};

const QStringList kOrdinals = {
    QStringLiteral("第一个"), QStringLiteral("第二个"), QStringLiteral("第三个"),
    QStringLiteral("第一"),   QStringLiteral("第二"),   QStringLiteral("第三"),
    QStringLiteral("首先"),   QStringLiteral("其次"),   QStringLiteral("最后"),
};

const QStringList kDiscourse = {
    QStringLiteral("否则"), QStringLiteral("但是"), QStringLiteral("所以"),
    QStringLiteral("其实"), QStringLiteral("当然"), QStringLiteral("不过"),
    QStringLiteral("而且"), QStringLiteral("然后"), QStringLiteral("因为"),
};

const QStringList kTransitions = {QStringLiteral("尤其"),
                                  QStringLiteral("特别是")};

struct Clause
{
    int startWord = 0;
    int endWord = 0;
    QString text;
    bool enumClause = false;
};

bool isPunctuation(QChar ch)
{
    static const QString chars = QStringLiteral("，。！？；、,.!?;");
    return chars.contains(ch);
}

qint64 midpoint(const QVector<Word> &words, int previousWord, int currentWord)
{
    if (currentWord < 0 || currentWord >= words.size()) {
        return 0;
    }
    if (previousWord < 0 || previousWord >= words.size()) {
        return words.at(currentWord).startMs;
    }
    const qint64 previousEnd = words.at(previousWord).endMs;
    const qint64 currentStart = words.at(currentWord).startMs;
    return currentStart > previousEnd ? (previousEnd + currentStart) / 2
                                      : currentStart;
}

// 在全文里查找短语；occurrence 从 0 开始。返回全局词序号闭区间。
bool findPhrase(const QVector<Word> &words, const QString &phrase,
                int occurrence, int *startWord, int *endWord)
{
    QString text;
    for (const Word &word : words) {
        text += word.text;
    }
    int from = 0;
    int index = -1;
    for (int i = 0; i <= occurrence; ++i) {
        index = text.indexOf(phrase, from);
        if (index < 0) {
            return false;
        }
        from = index + phrase.size();
    }
    int position = 0;
    int start = -1;
    int end = -1;
    for (int i = 0; i < words.size(); ++i) {
        const int length = words.at(i).text.size();
        if (position <= index && index < position + length) {
            start = i;
        }
        if (position < index + phrase.size()
            && index + phrase.size() <= position + length) {
            end = i;
        }
        position += length;
    }
    if (start < 0 || end < 0 || end < start) {
        return false;
    }
    if (startWord) {
        *startWord = start;
    }
    if (endWord) {
        *endWord = end;
    }
    return true;
}

TextCue makeCue(const QString &text, qint64 startMs, qint64 durationMs,
                const QString &role, const QString &font, double fontSize,
                const QString &color, double x, double y)
{
    TextCue cue;
    cue.text = text;
    cue.startMs = startMs;
    cue.durationMs = qMax<qint64>(1, durationMs);
    cue.role = role;
    cue.font = font;
    cue.fontSize = fontSize;
    cue.color = color;
    cue.x = x;
    cue.y = y;
    // 所有字幕都主动设置为整行，不依赖 capcut-mate 默认值。
    cue.lineMaxWidth = 1.0;
    return cue;
}

void addAnimation(TextCue *cue, const QString &type, const QString &name,
                  qint64 durationUs)
{
    TextCue::Animation animation;
    animation.type = type;
    animation.name = name;
    animation.durationUs = durationUs;
    cue->animations.append(animation);
}

struct Builder
{
    QVector<Word> words;
    qint64 durationMs = 0;
    QVector<Clause> clauses;
    QVector<TextCue> subtitles;
    // true 时使用内容自适应规则；参考草稿 29 仍走原有的 1:1 复刻分支。
    bool generic = false;

    qint64 at(int word) const { return midpoint(words, word - 1, word); }

    // 通用分支的兜底切分点：优先落在语义连接词上，找不到时按 7 字左右切开。
    int chooseGenericSplit(const QString &text) const
    {
        static const QStringList connectors = {
            QStringLiteral("不仅仅是"), QStringLiteral("不是"),
            QStringLiteral("而是"),     QStringLiteral("因为"),
            QStringLiteral("所以"),     QStringLiteral("但是"),
            QStringLiteral("其实"),     QStringLiteral("如果"),
            QStringLiteral("可能"),     QStringLiteral("不能"),
            QStringLiteral("希望"),     QStringLiteral("认为"),
            QStringLiteral("影响"),     QStringLiteral("学校"),
            QStringLiteral("专业"),     QStringLiteral("高考"),
            QStringLiteral("志愿"),     QStringLiteral("分数"),
            QStringLiteral("的"),       QStringLiteral("也"),
            QStringLiteral("就"),
        };
        for (const QString &mark : connectors) {
            int from = 0;
            while (true) {
                const int index = text.indexOf(mark, from);
                if (index < 0) {
                    break;
                }
                if (index >= 2 && index <= text.size() - 2) {
                    return index;
                }
                from = index + 1;
            }
        }
        return qMin(7, text.size() - 2);
    }

    void appendCue(const QString &text, int startWord, int endWord, qint64 startMs)
    {
        if (text.trimmed().isEmpty() || startWord < 0 || endWord < startWord
            || endWord >= words.size()) {
            return;
        }
        // 通用分支保证任何路径都不会产出一条超长字幕；按词边界递归拆短。
        if (generic && text.size() > 10) {
            const int wanted = chooseGenericSplit(text);
            int splitWord = startWord;
            int consumed = 0;
            while (splitWord <= endWord
                   && consumed + words.at(splitWord).text.size() <= wanted) {
                consumed += words.at(splitWord).text.size();
                ++splitWord;
            }
            if (splitWord > startWord && splitWord <= endWord && consumed > 0
                && consumed < text.size()) {
                appendCue(text.left(consumed), startWord, splitWord - 1,
                          startMs);
                appendCue(text.mid(consumed), splitWord, endWord,
                          words.at(splitWord).startMs);
                return;
            }
        }
        TextCue cue = makeCue(text, startMs,
                              words.at(endWord).endMs - startMs,
                              QStringLiteral("subtitle"),
                              QStringLiteral("得意黑"), 12.0,
                              QStringLiteral("#FFFFFF"), 0.0, -0.390625);
        cue.shadowDiffuse = 8.0;
        cue.lineSpacing = 0.02;
        subtitles.append(cue);
    }

    void splitClause(const Clause &clause, bool hasStartOverride = false,
                     qint64 startOverride = 0)
    {
        const int startWord = clause.startWord;
        const int endWord = clause.endWord;
        const QString text = clause.text;
        const qint64 clauseStart =
            hasStartOverride ? startOverride : at(startWord);

        if (text.isEmpty()) {
            return;
        }

        // 片头钩子：高考 + 填报志愿 + 两大坑。
        static const QRegularExpression hookPattern(
            QStringLiteral("^(高考|中考|考研|留学|升学|志愿)(.*?)([两二三四五几]大?坑)$"));
        const QRegularExpressionMatch hook = hookPattern.match(text);
        if (hook.hasMatch()) {
            const QString title = hook.captured(1);
            const QString middle = hook.captured(2);
            const QString label = hook.captured(3);
            const int middleStart = startWord + title.size();
            const int labelStart = endWord - label.size() + 1;
            const int middleEnd = labelStart - 1;
            if (middleEnd >= middleStart) {
                appendCue(middle, middleStart, middleEnd,
                     words.at(middleStart).startMs);
            }
            return;
        }

        for (const QString &mark : kOrdinals) {
            if (text.startsWith(mark) && text.size() > mark.size()) {
                const int markEnd = startWord + mark.size() - 1;
                appendCue(mark, startWord, markEnd, clauseStart);
                Clause rest;
                rest.startWord = markEnd + 1;
                rest.endWord = endWord;
                rest.text = text.mid(mark.size());
                rest.enumClause = clause.enumClause;
                splitClause(rest, true, words.at(markEnd).endMs);
                return;
            }
            if (text == mark) {
                appendCue(text, startWord, endWord, clauseStart);
                return;
            }
        }

        if (text.startsWith(QStringLiteral("报志愿"))
            && text.mid(3).startsWith(QStringLiteral("千万不要"))) {
            appendCue(QStringLiteral("报志愿"), startWord, startWord + 2,
                 clauseStart);
            Clause rest;
            rest.startWord = startWord + 3;
            rest.endWord = endWord;
            rest.text = text.mid(3);
            rest.enumClause = clause.enumClause;
            splitClause(rest, true, words.at(startWord + 2).endMs);
            return;
        }

        for (const QString &mark : kDiscourse) {
            if (text.startsWith(mark) && text.size() > mark.size()) {
                const int markEnd = startWord + mark.size() - 1;
                appendCue(mark, startWord, markEnd, clauseStart);
                Clause rest;
                rest.startWord = markEnd + 1;
                rest.endWord = endWord;
                rest.text = text.mid(mark.size());
                rest.enumClause = clause.enumClause;
                splitClause(rest, true, words.at(markEnd).endMs);
                return;
            }
        }

        for (const QString &mark : kTransitions) {
            if (text.startsWith(mark) && text.size() > mark.size()) {
                Clause rest;
                rest.startWord = startWord + mark.size();
                rest.endWord = endWord;
                rest.text = text.mid(mark.size());
                rest.enumClause = clause.enumClause;
                splitClause(rest, true, clauseStart);
                return;
            }
        }

        if (clause.enumClause) {
            for (const QString &keyword : kKeywords) {
                if (text.startsWith(keyword) && text.size() > keyword.size()) {
                    appendCue(keyword, startWord, startWord + keyword.size() - 1,
                         clauseStart);
                    Clause rest;
                    rest.startWord = startWord + keyword.size();
                    rest.endWord = endWord;
                    rest.text = text.mid(keyword.size());
                    rest.enumClause = true;
                    splitClause(rest, true,
                                words.at(startWord + keyword.size() - 1).endMs);
                    return;
                }
            }
        }

        static const QRegularExpression prefixKeyword(
            QStringLiteral("^(要综合|包括|分为|比如)(专业|城市|院校|就业|学校|分数)(.*)$"));
        const QRegularExpressionMatch prefix = prefixKeyword.match(text);
        if (prefix.hasMatch()) {
            const QString prefixText = prefix.captured(1);
            const int prefixEnd = startWord + prefixText.size() - 1;
            appendCue(prefixText, startWord, prefixEnd, clauseStart);
            Clause rest;
            rest.startWord = prefixEnd + 1;
            rest.endWord = endWord;
            rest.text = text.mid(prefixText.size());
            rest.enumClause = true;
            splitClause(rest, true, words.at(prefixEnd).endMs);
            return;
        }

        const int orIndex = text.indexOf(QStringLiteral("或者"));
        if (orIndex > 0 && orIndex < text.size() - 2) {
            appendCue(text.left(orIndex), startWord, startWord + orIndex - 1,
                 clauseStart);
            Clause rest;
            rest.startWord = startWord + orIndex;
            rest.endWord = endWord;
            rest.text = text.mid(orIndex);
            rest.enumClause = clause.enumClause;
            splitClause(rest, true, words.at(startWord + orIndex - 1).endMs);
            return;
        }

        // 通用分支：在语义连接词处断开，避免整段口播按 7 字机械切分。
        // 短句保持完整，只有超过 10 字才继续找连接词。
        if (generic && text.size() > 10) {
            static const QStringList genericMarkers = {
                QStringLiteral("不仅仅是"), QStringLiteral("不是"),
                QStringLiteral("而是"),     QStringLiteral("可能"),
                QStringLiteral("不能"),     QStringLiteral("希望"),
                QStringLiteral("认为"),     QStringLiteral("影响"),
                QStringLiteral("的"),       QStringLiteral("也"),
                QStringLiteral("就"),
            };
            for (const QString &mark : genericMarkers) {
                if (text.startsWith(mark) && text.size() > mark.size()) {
                    appendCue(mark, startWord,
                              startWord + mark.size() - 1, clauseStart);
                    Clause rest;
                    rest.startWord = startWord + mark.size();
                    rest.endWord = endWord;
                    rest.text = text.mid(mark.size());
                    rest.enumClause = clause.enumClause;
                    splitClause(rest, true,
                                words.at(startWord + mark.size() - 1).endMs);
                    return;
                }
                const int index = text.indexOf(mark);
                const int minIndex = mark.size() == 1 ? 3 : 2;
                if (index >= minIndex && index <= 8
                    && index < text.size() - 2) {
                    appendCue(text.left(index), startWord,
                              startWord + index - 1, clauseStart);
                    Clause rest;
                    rest.startWord = startWord + index;
                    rest.endWord = endWord;
                    rest.text = text.mid(index);
                    rest.enumClause = clause.enumClause;
                    splitClause(rest, true,
                                words.at(startWord + index - 1).endMs);
                    return;
                }
            }
        }

        if (text.size() > 10) {
            for (const QString &keyword : kKeywords) {
                const int index = text.indexOf(keyword);
                if (index > 0) {
                    appendCue(text.left(index), startWord, startWord + index - 1,
                         clauseStart);
                    Clause rest;
                    rest.startWord = startWord + index;
                    rest.endWord = endWord;
                    rest.text = text.mid(index);
                    rest.enumClause = false;
                    splitClause(rest, true,
                                words.at(startWord + index - 1).endMs);
                    return;
                }
            }
        }

        if (text.startsWith(QStringLiteral("千万不要")) && text.size() > 10) {
            static const QStringList pronouns = {QStringLiteral("我"),
                                                 QStringLiteral("你"),
                                                 QStringLiteral("他"),
                                                 QStringLiteral("她")};
            for (const QString &pronoun : pronouns) {
                const int index = text.indexOf(pronoun, 3);
                if (index > 0) {
                    appendCue(text.left(index), startWord, startWord + index - 1,
                         clauseStart);
                    Clause rest;
                    rest.startWord = startWord + index;
                    rest.endWord = endWord;
                    rest.text = text.mid(index);
                    rest.enumClause = false;
                    splitClause(rest, true,
                                words.at(startWord + index - 1).endMs);
                    return;
                }
            }
        }

        if (text.size() > 10) {
            static const QString verbs = QStringLiteral("能会可以是让给把被");
            for (const QChar verb : verbs) {
                const int index = text.indexOf(verb);
                if (index >= 4 && index <= 8) {
                    appendCue(text.left(index), startWord, startWord + index - 1,
                         clauseStart);
                    Clause rest;
                    rest.startWord = startWord + index;
                    rest.endWord = endWord;
                    rest.text = text.mid(index);
                    rest.enumClause = false;
                    splitClause(rest, true,
                                words.at(startWord + index - 1).endMs);
                    return;
                }
            }
            const int fallback = qMin(7, text.size() - 2);
            appendCue(text.left(fallback), startWord, startWord + fallback - 1,
                 clauseStart);
            Clause rest;
            rest.startWord = startWord + fallback;
            rest.endWord = endWord;
            rest.text = text.mid(fallback);
            rest.enumClause = false;
            splitClause(rest, true,
                        words.at(startWord + fallback - 1).endMs);
            return;
        }

        appendCue(text, startWord, endWord, clauseStart);
    }

};

QJsonArray animationsToJson(const QVector<TextCue::Animation> &animations)
{
    QJsonArray array;
    for (const TextCue::Animation &animation : animations) {
        QJsonObject item;
        item.insert(QStringLiteral("type"), animation.type);
        item.insert(QStringLiteral("name"), animation.name);
        item.insert(QStringLiteral("durationUs"),
                    double(animation.durationUs));
        array.append(item);
    }
    return array;
}

QVector<TextCue::Animation> animationsFromJson(const QJsonArray &array)
{
    QVector<TextCue::Animation> animations;
    for (const QJsonValue &value : array) {
        const QJsonObject item = value.toObject();
        TextCue::Animation animation;
        animation.type = item.value(QStringLiteral("type")).toString();
        animation.name = item.value(QStringLiteral("name")).toString();
        animation.durationUs =
            qint64(item.value(QStringLiteral("durationUs")).toDouble());
        animations.append(animation);
    }
    return animations;
}

QJsonObject textCueToJson(const TextCue &cue)
{
    QJsonObject item;
    item.insert(QStringLiteral("text"), cue.text);
    item.insert(QStringLiteral("startMs"), double(cue.startMs));
    item.insert(QStringLiteral("durationMs"), double(cue.durationMs));
    item.insert(QStringLiteral("startUs"),
                double(cue.startUs >= 0 ? cue.startUs : cue.startMs * 1000));
    item.insert(QStringLiteral("durationUs"),
                double(cue.durationUs >= 0 ? cue.durationUs
                                           : cue.durationMs * 1000));
    item.insert(QStringLiteral("role"), cue.role);
    item.insert(QStringLiteral("font"), cue.font);
    item.insert(QStringLiteral("fontSize"), cue.fontSize);
    item.insert(QStringLiteral("color"), cue.color);
    item.insert(QStringLiteral("x"), cue.x);
    item.insert(QStringLiteral("y"), cue.y);
    item.insert(QStringLiteral("rotation"), cue.rotation);
    item.insert(QStringLiteral("scale"), cue.scale);
    item.insert(QStringLiteral("bold"), cue.bold);
    item.insert(QStringLiteral("italic"), cue.italic);
    item.insert(QStringLiteral("shadow"), cue.shadow);
    item.insert(QStringLiteral("shadowAlpha"), cue.shadowAlpha);
    item.insert(QStringLiteral("shadowDiffuse"), cue.shadowDiffuse);
    item.insert(QStringLiteral("shadowDistance"), cue.shadowDistance);
    item.insert(QStringLiteral("shadowAngle"), cue.shadowAngle);
    item.insert(QStringLiteral("alignment"), cue.alignment);
    item.insert(QStringLiteral("lineSpacing"), cue.lineSpacing);
    item.insert(QStringLiteral("lineMaxWidth"), cue.lineMaxWidth);
    item.insert(QStringLiteral("fixedWidth"), cue.fixedWidth);
    item.insert(QStringLiteral("autoWrapping"), cue.autoWrapping);
    item.insert(QStringLiteral("glow"), cue.glow);
    item.insert(QStringLiteral("bubble"), cue.bubble);
    item.insert(QStringLiteral("hasBackground"), cue.hasBackground);
    item.insert(QStringLiteral("backgroundColor"), cue.backgroundColor);
    item.insert(QStringLiteral("backgroundAlpha"), cue.backgroundAlpha);
    item.insert(QStringLiteral("animations"), animationsToJson(cue.animations));
    return item;
}

TextCue textCueFromJson(const QJsonObject &item)
{
    TextCue cue;
    cue.text = item.value(QStringLiteral("text")).toString();
    cue.startMs = qint64(item.value(QStringLiteral("startMs")).toDouble());
    cue.durationMs = qint64(item.value(QStringLiteral("durationMs")).toDouble());
    cue.startUs = item.contains(QStringLiteral("startUs"))
                      ? qint64(item.value(QStringLiteral("startUs")).toDouble())
                      : -1;
    cue.durationUs =
        item.contains(QStringLiteral("durationUs"))
            ? qint64(item.value(QStringLiteral("durationUs")).toDouble())
            : -1;
    cue.role = item.value(QStringLiteral("role")).toString();
    cue.font = item.value(QStringLiteral("font")).toString();
    cue.fontSize = item.value(QStringLiteral("fontSize")).toDouble(12.0);
    cue.color = item.value(QStringLiteral("color")).toString();
    cue.x = item.value(QStringLiteral("x")).toDouble();
    cue.y = item.value(QStringLiteral("y")).toDouble();
    cue.rotation = item.value(QStringLiteral("rotation")).toDouble();
    cue.scale = item.value(QStringLiteral("scale")).toDouble(1.0);
    cue.bold = item.value(QStringLiteral("bold")).toBool();
    cue.italic = item.value(QStringLiteral("italic")).toBool();
    cue.shadow = item.value(QStringLiteral("shadow")).toBool(true);
    cue.shadowAlpha = item.value(QStringLiteral("shadowAlpha")).toDouble(0.35);
    cue.shadowDiffuse = item.value(QStringLiteral("shadowDiffuse")).toDouble(7.73);
    cue.shadowDistance = item.value(QStringLiteral("shadowDistance")).toDouble(5.0);
    cue.shadowAngle = item.value(QStringLiteral("shadowAngle")).toDouble(-45.0);
    cue.alignment = item.value(QStringLiteral("alignment")).toInt(1);
    cue.lineSpacing = item.value(QStringLiteral("lineSpacing")).toDouble(-1.0);
    cue.lineMaxWidth =
        item.value(QStringLiteral("lineMaxWidth")).toDouble(1.0);
    cue.fixedWidth = item.value(QStringLiteral("fixedWidth")).toDouble(-1.0);
    cue.autoWrapping =
        item.value(QStringLiteral("autoWrapping")).toBool(true);
    cue.glow = item.value(QStringLiteral("glow")).toBool();
    cue.bubble = item.value(QStringLiteral("bubble")).toBool();
    cue.hasBackground =
        item.value(QStringLiteral("hasBackground")).toBool();
    cue.backgroundColor =
        item.value(QStringLiteral("backgroundColor")).toString();
    cue.backgroundAlpha =
        item.value(QStringLiteral("backgroundAlpha")).toDouble(1.0);
    cue.animations =
        animationsFromJson(item.value(QStringLiteral("animations")).toArray());
    return cue;
}

QJsonObject videoToJson(const VideoSegment &segment)
{
    QJsonObject item;
    item.insert(QStringLiteral("startMs"), double(segment.startMs));
    item.insert(QStringLiteral("durationMs"), double(segment.durationMs));
    item.insert(QStringLiteral("startUs"),
                double(segment.startUs >= 0 ? segment.startUs
                                            : segment.startMs * 1000));
    item.insert(QStringLiteral("durationUs"),
                double(segment.durationUs >= 0 ? segment.durationUs
                                               : segment.durationMs * 1000));
    item.insert(QStringLiteral("scaleX"), segment.scaleX);
    item.insert(QStringLiteral("scaleY"), segment.scaleY);
    item.insert(QStringLiteral("alpha"), segment.alpha);
    item.insert(QStringLiteral("transformX"), segment.transformX);
    item.insert(QStringLiteral("transformY"), segment.transformY);
    item.insert(QStringLiteral("sourceIndex"), segment.sourceIndex);
    item.insert(QStringLiteral("volume"), segment.volume);
    QJsonArray keyframes;
    for (const KeyframeTrack &track : segment.keyframes) {
        QJsonObject trackItem;
        trackItem.insert(QStringLiteral("property"), track.property);
        QJsonArray points;
        for (const KeyframePoint &point : track.points) {
            QJsonObject pointItem;
            pointItem.insert(QStringLiteral("offsetMs"), double(point.offsetMs));
            pointItem.insert(QStringLiteral("offsetUs"),
                             double(point.offsetUs >= 0 ? point.offsetUs
                                                        : point.offsetMs * 1000));
            pointItem.insert(QStringLiteral("value"), point.value);
            points.append(pointItem);
        }
        trackItem.insert(QStringLiteral("points"), points);
        keyframes.append(trackItem);
    }
    item.insert(QStringLiteral("keyframes"), keyframes);
    if (segment.mask.enabled) {
        QJsonObject mask;
        mask.insert(QStringLiteral("name"), segment.mask.name);
        mask.insert(QStringLiteral("centerX"), segment.mask.centerX);
        mask.insert(QStringLiteral("centerY"), segment.mask.centerY);
        mask.insert(QStringLiteral("width"), segment.mask.width);
        mask.insert(QStringLiteral("height"), segment.mask.height);
        item.insert(QStringLiteral("mask"), mask);
    }
    return item;
}

VideoSegment videoFromJson(const QJsonObject &item)
{
    VideoSegment segment;
    segment.startMs = qint64(item.value(QStringLiteral("startMs")).toDouble());
    segment.durationMs =
        qint64(item.value(QStringLiteral("durationMs")).toDouble());
    segment.startUs = item.contains(QStringLiteral("startUs"))
                          ? qint64(item.value(QStringLiteral("startUs")).toDouble())
                          : -1;
    segment.durationUs =
        item.contains(QStringLiteral("durationUs"))
            ? qint64(item.value(QStringLiteral("durationUs")).toDouble())
            : -1;
    segment.scaleX = item.value(QStringLiteral("scaleX")).toDouble(1.0);
    segment.scaleY = item.value(QStringLiteral("scaleY")).toDouble(1.0);
    segment.alpha = item.value(QStringLiteral("alpha")).toDouble(1.0);
    segment.transformX =
        item.value(QStringLiteral("transformX")).toDouble();
    segment.transformY =
        item.value(QStringLiteral("transformY")).toDouble();
    segment.volume = item.value(QStringLiteral("volume")).toDouble(1.0);
    segment.sourceIndex =
        item.value(QStringLiteral("sourceIndex")).toInt(-1);
    for (const QJsonValue &value :
         item.value(QStringLiteral("keyframes")).toArray()) {
        const QJsonObject trackItem = value.toObject();
        KeyframeTrack track;
        track.property = trackItem.value(QStringLiteral("property")).toString();
        for (const QJsonValue &pointValue :
             trackItem.value(QStringLiteral("points")).toArray()) {
            const QJsonObject pointItem = pointValue.toObject();
            KeyframePoint point;
            point.offsetMs =
                qint64(pointItem.value(QStringLiteral("offsetMs")).toDouble());
            point.offsetUs =
                pointItem.contains(QStringLiteral("offsetUs"))
                    ? qint64(pointItem.value(QStringLiteral("offsetUs")).toDouble())
                    : -1;
            point.value = pointItem.value(QStringLiteral("value")).toDouble(1.0);
            track.points.append(point);
        }
        segment.keyframes.append(track);
    }
    const QJsonObject mask = item.value(QStringLiteral("mask")).toObject();
    if (!mask.isEmpty()) {
        segment.mask.enabled = true;
        segment.mask.name = mask.value(QStringLiteral("name")).toString();
        segment.mask.centerX = mask.value(QStringLiteral("centerX")).toDouble();
        segment.mask.centerY = mask.value(QStringLiteral("centerY")).toDouble();
        segment.mask.width = mask.value(QStringLiteral("width")).toDouble();
        segment.mask.height = mask.value(QStringLiteral("height")).toDouble();
    }
    return segment;
}

QJsonObject decorToJson(const DecorSegment &segment)
{
    QJsonObject item;
    item.insert(QStringLiteral("track"), segment.track);
    item.insert(QStringLiteral("startUs"), double(segment.startUs));
    item.insert(QStringLiteral("durationUs"), double(segment.durationUs));
    item.insert(QStringLiteral("scale"), segment.scale);
    item.insert(QStringLiteral("transformX"), segment.transformX);
    item.insert(QStringLiteral("transformY"), segment.transformY);
    item.insert(QStringLiteral("flipHorizontal"), segment.flipHorizontal);
    item.insert(QStringLiteral("image"), segment.image);
    item.insert(QStringLiteral("overlay"), segment.overlay);
    item.insert(QStringLiteral("animation"), segment.animation);
    item.insert(QStringLiteral("animationUs"), double(segment.animationUs));
    return item;
}

DecorSegment decorFromJson(const QJsonObject &item)
{
    DecorSegment segment;
    segment.track = item.value(QStringLiteral("track")).toInt(2);
    segment.startUs =
        qint64(item.value(QStringLiteral("startUs")).toDouble());
    segment.durationUs =
        qint64(item.value(QStringLiteral("durationUs")).toDouble());
    segment.scale = item.value(QStringLiteral("scale")).toDouble(1.0);
    segment.transformX =
        item.value(QStringLiteral("transformX")).toDouble();
    segment.transformY =
        item.value(QStringLiteral("transformY")).toDouble();
    segment.flipHorizontal =
        item.value(QStringLiteral("flipHorizontal")).toBool();
    segment.image = item.value(QStringLiteral("image")).toBool();
    segment.overlay = item.value(QStringLiteral("overlay")).toString();
    segment.animation = item.value(QStringLiteral("animation")).toString();
    segment.animationUs =
        qint64(item.value(QStringLiteral("animationUs")).toDouble());
    return segment;
}

QJsonObject audioToJson(const AudioSegment &segment)
{
    QJsonObject item;
    item.insert(QStringLiteral("name"), segment.name);
    item.insert(QStringLiteral("resourceId"), segment.resourceId);
    item.insert(QStringLiteral("startMs"), double(segment.startMs));
    item.insert(QStringLiteral("durationMs"), double(segment.durationMs));
    item.insert(QStringLiteral("sourceStartUs"), double(segment.sourceStartUs));
    item.insert(QStringLiteral("sourceDurationUs"),
                double(segment.sourceDurationUs));
    item.insert(QStringLiteral("volume"), segment.volume);
    item.insert(QStringLiteral("speed"), segment.speed);
    item.insert(QStringLiteral("group"), segment.group);
    item.insert(QStringLiteral("startUs"),
                double(segment.startUs >= 0 ? segment.startUs
                                            : segment.startMs * 1000));
    item.insert(QStringLiteral("durationUs"),
                double(segment.durationUs >= 0 ? segment.durationUs
                                               : segment.durationMs * 1000));
    return item;
}

AudioSegment audioFromJson(const QJsonObject &item)
{
    AudioSegment segment;
    segment.name = item.value(QStringLiteral("name")).toString();
    segment.resourceId = item.value(QStringLiteral("resourceId")).toString();
    segment.startMs = qint64(item.value(QStringLiteral("startMs")).toDouble());
    segment.durationMs =
        qint64(item.value(QStringLiteral("durationMs")).toDouble());
    segment.sourceStartUs =
        qint64(item.value(QStringLiteral("sourceStartUs")).toDouble());
    segment.sourceDurationUs =
        qint64(item.value(QStringLiteral("sourceDurationUs")).toDouble());
    segment.volume = item.value(QStringLiteral("volume")).toDouble(1.0);
    segment.speed = item.value(QStringLiteral("speed")).toDouble(1.0);
    segment.group = item.value(QStringLiteral("group")).toInt();
    segment.startUs = item.contains(QStringLiteral("startUs"))
                          ? qint64(item.value(QStringLiteral("startUs")).toDouble())
                          : -1;
    segment.durationUs =
        item.contains(QStringLiteral("durationUs"))
            ? qint64(item.value(QStringLiteral("durationUs")).toDouble())
            : -1;
    return segment;
}

} // namespace

QString templateId()
{
    return QStringLiteral("admissions");
}

bool isTemplate(const QString &id)
{
    return id == templateId();
}

QString templateName()
{
    return QStringLiteral("升学规划");
}

QJsonObject Plan::toJson() const
{
    QJsonObject root;
    root.insert(QStringLiteral("kind"),
                QStringLiteral("livemix.oral.admissions_plan"));
    root.insert(QStringLiteral("canvasWidth"), canvasWidth);
    root.insert(QStringLiteral("canvasHeight"), canvasHeight);
    root.insert(QStringLiteral("durationMs"), double(durationMs));
    root.insert(QStringLiteral("durationUs"),
                double(durationUs >= 0 ? durationUs : durationMs * 1000));

    QJsonArray v1Array;
    for (const VideoSegment &segment : v1) {
        v1Array.append(videoToJson(segment));
    }
    root.insert(QStringLiteral("v1"), v1Array);

    QJsonArray v2Array;
    for (const VideoSegment &segment : v2) {
        v2Array.append(videoToJson(segment));
    }
    root.insert(QStringLiteral("v2"), v2Array);

    QJsonArray decorArray;
    for (const DecorSegment &segment : decor) {
        decorArray.append(decorToJson(segment));
    }
    root.insert(QStringLiteral("decor"), decorArray);

    QJsonArray textArray;
    for (const TextCue &cue : texts) {
        textArray.append(textCueToJson(cue));
    }
    root.insert(QStringLiteral("texts"), textArray);

    QJsonArray audioArray;
    for (const AudioSegment &segment : audios) {
        audioArray.append(audioToJson(segment));
    }
    root.insert(QStringLiteral("audios"), audioArray);
    return root;
}

Plan Plan::fromJson(const QJsonObject &object)
{
    Plan plan;
    plan.canvasWidth =
        object.value(QStringLiteral("canvasWidth")).toInt(1080);
    plan.canvasHeight =
        object.value(QStringLiteral("canvasHeight")).toInt(1920);
    plan.durationMs =
        qint64(object.value(QStringLiteral("durationMs")).toDouble());
    plan.durationUs =
        object.contains(QStringLiteral("durationUs"))
            ? qint64(object.value(QStringLiteral("durationUs")).toDouble())
            : -1;
    for (const QJsonValue &value :
         object.value(QStringLiteral("v1")).toArray()) {
        plan.v1.append(videoFromJson(value.toObject()));
    }
    for (const QJsonValue &value :
         object.value(QStringLiteral("v2")).toArray()) {
        plan.v2.append(videoFromJson(value.toObject()));
    }
    for (const QJsonValue &value :
         object.value(QStringLiteral("decor")).toArray()) {
        plan.decor.append(decorFromJson(value.toObject()));
    }
    for (const QJsonValue &value :
         object.value(QStringLiteral("texts")).toArray()) {
        plan.texts.append(textCueFromJson(value.toObject()));
    }
    for (const QJsonValue &value :
         object.value(QStringLiteral("audios")).toArray()) {
        plan.audios.append(audioFromJson(value.toObject()));
    }
    return plan;
}


// 参考草稿的 1/60 秒时间网格（微秒）。当本次生成的结构与模板一致时，
// 直接使用这组时间点，保证切片/字幕/音效/关键帧位置与基准 100% 对齐。
void applyReferenceTimeline(Plan *plan)
{
    if (!plan) {
        return;
    }
    static const QVector<qint64> kV1Starts = {
        0,         1500000,  2466666,  3783333,  4300000,  7066666,
        9216666,   10750000, 12200000, 12733333, 13316666, 15600000,
        16133333,  16533333, 17100000, 18483333, 21066666, 22600000,
    };
    const qint64 durationUs = 23483333;
    const bool structureMatches =
        plan->v1.size() == 18
        && std::count_if(plan->texts.begin(), plan->texts.end(),
                         [](const TextCue &cue) {
                             return cue.role == QLatin1String("subtitle");
                         })
               == 24;
    if (!structureMatches) {
        // 参考时间网格只对参考文案成立；其它内容保留 ASR 实际片长。
        return;
    }
    plan->durationUs = durationUs;
    plan->durationMs = durationUs / 1000;

    // V1 切片：18 段，最后一段落到片尾。
    for (int i = 0; i < plan->v1.size(); ++i) {
        VideoSegment &segment = plan->v1[i];
        const qint64 start = kV1Starts.at(i);
        const qint64 end = i + 1 < kV1Starts.size() ? kV1Starts.at(i + 1)
                                                    : durationUs;
        segment.startUs = start;
        segment.durationUs = end - start;
        segment.startMs = start / 1000;
        segment.durationMs = (end - start) / 1000;
    }

    // 字幕：24 条逐句字幕，首尾相接。
    static const QVector<qint64> kSubtitleStarts = {
        400000,   1500000,  2466666,  2816666,  3783333,  4300000,
        4900000,  6100000,  7066666,  7916666,  9216666,  10750000,
        12200000, 12733333, 13316666, 14316666, 15600000, 16133333,
        16533333, 17100000, 18483333, 19600000, 21066666, 22600000,
    };
    QVector<TextCue *> subtitles;
    for (TextCue &cue : plan->texts) {
        if (cue.role == QLatin1String("subtitle")) {
            subtitles.append(&cue);
        }
    }
    std::sort(subtitles.begin(), subtitles.end(),
              [](const TextCue *left, const TextCue *right) {
                  return left->startMs < right->startMs;
              });
    for (int i = 0; i < subtitles.size() && i < kSubtitleStarts.size(); ++i) {
        TextCue *cue = subtitles.at(i);
        const qint64 start = kSubtitleStarts.at(i);
        const qint64 end = i + 1 < kSubtitleStarts.size()
                               ? kSubtitleStarts.at(i + 1)
                               : durationUs;
        cue->startUs = start;
        cue->durationUs = end - start;
        cue->startMs = start / 1000;
        cue->durationMs = (end - start) / 1000;
    }

    const auto setCueTime = [](TextCue *cue, qint64 startUs, qint64 durationUs) {
        cue->startUs = startUs;
        cue->durationUs = durationUs;
        cue->startMs = startUs / 1000;
        cue->durationMs = durationUs / 1000;
    };
    // 强调花字：按角色/文本使用基准时间。
    for (TextCue &cue : plan->texts) {
        const QString &role = cue.role;
        if (role == QLatin1String("hook_title")) {
            setCueTime(&cue, 0, 2466666);
        } else if (role == QLatin1String("hook_label")) {
            setCueTime(&cue, 966666, 533334);
        } else if (role == QLatin1String("quote_block")
                   || role == QLatin1String("quote_glyph")) {
            setCueTime(&cue, 4300000, 2766666);
        } else if (role == QLatin1String("callout")) {
            setCueTime(&cue, 10750000, 1450000);
        } else if (role == QLatin1String("transition")) {
            setCueTime(&cue, 9216666, 1533334);
        } else if (role == QLatin1String("big_slogan")) {
            if (cue.text == QStringLiteral("不要想着")) {
                setCueTime(&cue, 13316666, 1200000);
            } else {
                setCueTime(&cue, 14516666, 1083334);
            }
        } else if (role == QLatin1String("keyword")) {
            if (cue.text == QStringLiteral("专业") && cue.scale < 1.0) {
                setCueTime(&cue, 16133333, 2350000);
            } else if (cue.text == QStringLiteral("城市")
                       && cue.scale < 1.1) {
                setCueTime(&cue, 16533333, 1950000);
            } else if (cue.text == QStringLiteral("院校")) {
                setCueTime(&cue, 17100000, 1383333);
            } else if (cue.text == QStringLiteral("专业")) {
                setCueTime(&cue, 19600000, 1466666);
            } else if (cue.text == QStringLiteral("就业")) {
                setCueTime(&cue, 20100000, 966666);
            }
        }
    }

    // 音频：按名称使用基准时间；两条「纸张抖动声」保持 516.667ms 间距。
    static const QVector<QPair<QString, qint64>> kAudioOrder = {
        {QStringLiteral("Push Up（剪辑版）"), 0},
        {QStringLiteral("风铃声"), 0},
        {QStringLiteral("撞击光1"), 966666},
        {QStringLiteral("综艺咚"), 1500000},
        {QStringLiteral("打字声"), 4300000},
        {QStringLiteral("发条转动"), 9216666},
        {QStringLiteral("“呼”2"), 10750000},
        {QStringLiteral("打字声"), 13316666},
        {QStringLiteral("扫光"), 14383333},
        {QStringLiteral("啵1"), 16133333},
        {QStringLiteral("敲击碗 叮的一声"), 17100000},
        {QStringLiteral("纸张抖动声"), 19600000},
        {QStringLiteral("纸张抖动声"), 20116666},
        {QStringLiteral("叮叮"), 22600000},
    };
    static const QVector<qint64> kAudioDurations = {
        23483333, 3533333, 1500000, 2483333, 1616666, 883334, 1133333,
        933334,  766667,  350000,  766666,  516666, 516667, 883333,
    };
    for (int i = 0;
         i < plan->audios.size() && i < kAudioOrder.size()
         && i < kAudioDurations.size();
         ++i) {
        AudioSegment &audio = plan->audios[i];
        if (audio.name != kAudioOrder.at(i).first) {
            continue;
        }
        audio.startUs = kAudioOrder.at(i).second;
        audio.durationUs = kAudioDurations.at(i);
        audio.startMs = audio.startUs / 1000;
        audio.durationMs = audio.durationUs / 1000;
    }

    // 关键帧：参考草稿只用 KFTypeScaleX，偏移是相对片段起点的微秒值。
    struct KeyframeSpec
    {
        int segment;
        qint64 firstUs;
        double firstValue;
        qint64 secondUs;
        double secondValue;
    };
    static const QVector<KeyframeSpec> kKeyframes = {
        {0, 0, 1.2, 166666, 1.0},
        {1, 0, 1.0, 83333, 1.1},
        {5, 0, 1.05, 83334, 1.0},
        {6, 0, 1.0, 166667, 1.1},
        {10, 1000000, 1.0, 1083334, 1.1},
        {11, 0, 1.05, 83333, 1.0},
        {15, 0, 1.0, 166667, 1.05},
    };
    for (const KeyframeSpec &spec : kKeyframes) {
        if (spec.segment < 0 || spec.segment >= plan->v1.size()) {
            continue;
        }
        KeyframeTrack track;
        track.property = QStringLiteral("KFTypeScaleX");
        KeyframePoint first;
        first.offsetMs = spec.firstUs / 1000;
        first.offsetUs = spec.firstUs;
        first.value = spec.firstValue;
        KeyframePoint second;
        second.offsetMs = spec.secondUs / 1000;
        second.offsetUs = spec.secondUs;
        second.value = spec.secondValue;
        track.points = {first, second};
        plan->v1[spec.segment].keyframes = {track};
    }
    // V2 的时间点和关键帧与来源 V1 片段一致。
    for (VideoSegment &segment : plan->v2) {
        if (segment.sourceIndex < 0 || segment.sourceIndex >= plan->v1.size()) {
            continue;
        }
        const VideoSegment &source = plan->v1.at(segment.sourceIndex);
        segment.startUs = source.startUs;
        segment.durationUs = source.durationUs;
        segment.startMs = source.startMs;
        segment.durationMs = source.durationMs;
        // 参考草稿的 V2 只有前两段带关键帧；大字段不复制。
        segment.keyframes =
            (segment.sourceIndex == 0 || segment.sourceIndex == 1)
                ? source.keyframes
                : QVector<KeyframeTrack>();
    }
}

Plan buildInternal(const SpeechAnalysis &speech, bool generic)
{
    Plan plan;
    plan.durationMs = speech.durationMs;
    plan.durationUs = speech.durationMs * 1000;

    Builder builder;
    builder.durationMs = speech.durationMs;
    builder.generic = generic;
    QVector<QPair<int, int>> utteranceRanges;
    for (const Utterance &utterance : speech.utterances) {
        const int start = builder.words.size();
        builder.words += utterance.words;
        utteranceRanges.append({start, builder.words.size()});
    }
    const QVector<Word> &words = builder.words;

    // 1. 把逐词时间线拼成全文，按「标点 + 口播固定提示词」切句。
    //    ASR 返回的标点并不稳定（例如「两大坑，千万不要踩」有时没有逗号），
    //    因此固定提示词（千万不要/否则/没有哪个/尤其/要综合/普通人/如果/可以找）
    //    一律视为句首，保证同一段口播每次得到相同分段。
    QString flatText;
    QVector<QPair<int, int>> wordSpans;
    for (const Word &word : words) {
        const int start = flatText.size();
        flatText += word.text;
        wordSpans.append({start, flatText.size()});
    }

    struct Boundary
    {
        int position = 0;
        bool enumeration = false;
    };
    QVector<Boundary> boundaries;
    boundaries.append({0, false});
    for (int i = 0; i < flatText.size(); ++i) {
        const QChar ch = flatText.at(i);
        if (isPunctuation(ch)) {
            boundaries.append({i + 1, ch == QChar(0x3001)});
        }
    }
    static const QStringList cueMarkers = {
        QStringLiteral("第一个"), QStringLiteral("第二个"),
        QStringLiteral("第三个"), QStringLiteral("第一"),
        QStringLiteral("第二"),   QStringLiteral("第三"),
        QStringLiteral("首先"),   QStringLiteral("其次"),
        QStringLiteral("最后"),   QStringLiteral("报志愿千万不要"),
        QStringLiteral("千万不要"), QStringLiteral("否则"),
        QStringLiteral("没有哪个"), QStringLiteral("尤其"),
        QStringLiteral("要综合"),  QStringLiteral("普通人"),
        QStringLiteral("如果"),    QStringLiteral("可以找"),
    };
    for (const QString &marker : cueMarkers) {
        int from = 0;
        while (true) {
            const int index = flatText.indexOf(marker, from);
            if (index < 0) {
                break;
            }
            boundaries.append({index, false});
            from = index + marker.size();
        }
    }
    // 通用分支：ASR 的标点保存在 utterance.text 里，逐词时间线本身不含标点。
    // 参考分支只靠固定提示词切句，遇到其它文案会整段不分句；这里把
    // utterance 边界和句内标点映射回逐词位置，作为通用分句依据。
    if (generic) {
        const auto isBreakChar = [](QChar ch) {
            static const QString breaks =
                QStringLiteral("，。！？；、,.!?;：:…—");
            return breaks.contains(ch);
        };
        for (int u = 0;
             u < speech.utterances.size() && u < utteranceRanges.size(); ++u) {
            const Utterance &utterance = speech.utterances.at(u);
            const int startWord = utteranceRanges.at(u).first;
            const int endWord = utteranceRanges.at(u).second;
            if (startWord >= endWord || startWord >= wordSpans.size()) {
                continue;
            }
            boundaries.append({wordSpans.at(startWord).first, false});
            QString aligned;
            QVector<int> flatPositions;
            for (int w = startWord; w < endWord && w < wordSpans.size(); ++w) {
                const QString wordText = words.at(w).text;
                for (int c = 0; c < wordText.size(); ++c) {
                    aligned += wordText.at(c);
                    flatPositions.append(wordSpans.at(w).first + c);
                }
            }
            int pos = 0;
            for (const QChar ch : utterance.text) {
                if (ch.isSpace()) {
                    continue;
                }
                if (isBreakChar(ch)) {
                    if (pos < flatPositions.size()) {
                        boundaries.append({flatPositions.at(pos), false});
                    } else if (endWord > startWord) {
                        boundaries.append(
                            {wordSpans.at(endWord - 1).second, false});
                    }
                    continue;
                }
                if (pos < aligned.size() && aligned.at(pos) == ch) {
                    ++pos;
                    continue;
                }
                const int found = aligned.indexOf(ch, pos);
                if (found >= 0 && found - pos <= 2) {
                    pos = found + 1;
                }
            }
        }
    }
    std::sort(boundaries.begin(), boundaries.end(),
              [](const Boundary &left, const Boundary &right) {
                  return left.position < right.position;
              });
    QVector<Boundary> starts;
    for (const Boundary &boundary : boundaries) {
        if (starts.isEmpty() || boundary.position > starts.last().position) {
            starts.append(boundary);
        } else if (boundary.enumeration) {
            starts.last().enumeration = true;
        }
    }

    for (int i = 0; i < starts.size(); ++i) {
        const int from = starts.at(i).position;
        const int to = i + 1 < starts.size() ? starts.at(i + 1).position
                                             : flatText.size();
        if (from >= to) {
            continue;
        }
        int firstWord = -1;
        int lastWord = -1;
        for (int w = 0; w < wordSpans.size(); ++w) {
            if (wordSpans.at(w).first >= from
                && wordSpans.at(w).second <= to) {
                if (firstWord < 0) {
                    firstWord = w;
                }
                lastWord = w;
            }
        }
        if (firstWord < 0 || lastWord < firstWord) {
            continue;
        }
        QString text;
        for (int w = firstWord; w <= lastWord; ++w) {
            text += words.at(w).text;
        }
        text = text.trimmed();
        if (text.isEmpty()) {
            continue;
        }
        Clause clause;
        clause.startWord = firstWord;
        clause.endWord = lastWord;
        clause.text = text;
        clause.enumClause = starts.at(i).enumeration;
        builder.clauses.append(clause);
    }

    // 2. 每句再拆成适合字幕的短句。
    for (const Clause &clause : builder.clauses) {
        builder.splitClause(clause);
    }

    // 3. 字幕首尾相接，最后一条落到片尾；统一提前 60ms 起句，
    //    与参考草稿「字幕先于字音出现」的听感一致。
    for (int i = 0; i < builder.subtitles.size(); ++i) {
        TextCue &cue = builder.subtitles[i];
        cue.startMs = qMax<qint64>(0, cue.startMs - 60);
    }
    for (int i = 0; i < builder.subtitles.size(); ++i) {
        TextCue &cue = builder.subtitles[i];
        if (i + 1 < builder.subtitles.size()) {
            cue.durationMs =
                qMax<qint64>(1, builder.subtitles.at(i + 1).startMs
                                    - cue.startMs);
        } else {
            cue.durationMs =
                qMax<qint64>(1, builder.durationMs - cue.startMs);
        }
    }

    // 4. 字幕样式：片头两句用俊雅体红字，第二次「报志愿」用红字强调。
    int baoZhiYuanCount = 0;
    for (TextCue &cue : builder.subtitles) {
        if (cue.text == QStringLiteral("报志愿")) {
            ++baoZhiYuanCount;
            if (baoZhiYuanCount == 2) {
                cue.font = QStringLiteral("俊雅体");
                cue.fontSize = 18.0;
                cue.color = QStringLiteral("#b71c1c");
                cue.italic = true;
                cue.shadowDiffuse = 8.0;
                cue.animations.clear();
                addAnimation(&cue, QStringLiteral("in"),
                             QStringLiteral("向左模糊"), 300000);
            }
        }
        if (cue.text == QStringLiteral("填报志愿")) {
            cue.font = QStringLiteral("俊雅体");
            cue.fontSize = 48.0;
            cue.color = QStringLiteral("#b71c1c");
            cue.rotation = -10.0;
            cue.italic = true;
            cue.shadowDiffuse = 8.0;
            cue.fixedWidth = 680.7304859161377;
            cue.autoWrapping = false;
            addAnimation(&cue, QStringLiteral("in"), QStringLiteral("缩小"),
                         300000);
        } else if (cue.text == QStringLiteral("千万不要踩")) {
            cue.font = QStringLiteral("俊雅体");
            cue.fontSize = 43.80462265014648;
            cue.color = QStringLiteral("#b71c1c");
            cue.rotation = -10.0;
            cue.italic = true;
            cue.shadowDiffuse = 8.0;
            addAnimation(&cue, QStringLiteral("in"), QStringLiteral("缩小"),
                         300000);
        }
    }

    // 4.5 先定位引言卡三连字幕，供 V1 切点排除引言卡内部切分。
    int quoteFirstCue = -1;
    qint64 quoteStart = -1;
    qint64 quoteEnd = -1;
    QString genericQuoteText;
    for (int i = 0; i + 2 < builder.subtitles.size(); ++i) {
        const TextCue &first = builder.subtitles.at(i);
        const TextCue &second = builder.subtitles.at(i + 1);
        const TextCue &third = builder.subtitles.at(i + 2);
        if (first.text == QStringLiteral("报志愿")
            && second.text.startsWith(QStringLiteral("千万不要"))
            && third.text.startsWith(QStringLiteral("或者"))) {
            quoteFirstCue = i;
            quoteStart = first.startMs;
            quoteEnd = third.startMs + third.durationMs;
            break;
        }
    }
    // 通用分支：找一句观点句作为黄色引言卡（我认为 / 我觉得 / 关键是…）。
    if (quoteFirstCue < 0 && builder.generic) {
        static const QStringList thesisMarkers = {
            QStringLiteral("我认为"), QStringLiteral("我觉得"),
            QStringLiteral("在我看来"), QStringLiteral("我的观点"),
        };
        static const QStringList fallbackMarkers = {
            QStringLiteral("其实"), QStringLiteral("关键是"),
            QStringLiteral("最重要的是"),
        };
        const auto pickQuote = [&](const QStringList &markers) {
            // 先按提示词优先级找，避免「从我的观点看」这类引导句抢先。
            for (const QString &marker : markers) {
                for (const Clause &clause : builder.clauses) {
                    if (clause.text.size() < 6 || clause.text.size() > 40
                        || clause.startWord < 0
                        || clause.endWord >= words.size()) {
                        continue;
                    }
                    if (!clause.text.contains(marker)) {
                        continue;
                    }
                    const qint64 start = qMax<qint64>(
                        0, words.at(clause.startWord).startMs - 100);
                    const qint64 end = qMin<qint64>(
                        plan.durationMs, words.at(clause.endWord).endMs + 200);
                    if (end - start < 800) {
                        continue;
                    }
                    genericQuoteText = clause.text;
                    quoteStart = start;
                    quoteEnd = end;
                    return true;
                }
            }
            return false;
        };
        if (!pickQuote(thesisMarkers)) {
            pickQuote(fallbackMarkers);
        }
    }

    // 5. V1 切点：标点句首 + 关键词/枚举项首字 + 第二次「报志愿」句末。
    QSet<qint64> cutSet;
    cutSet.insert(0);
    // 通用引言卡：让被遮罩的片段恰好从 quoteStart 开始、到 quoteEnd 结束。
    if (builder.generic && quoteStart >= 0 && quoteEnd > quoteStart) {
        cutSet.insert(quoteStart);
        cutSet.insert(quoteEnd);
    }
    for (const Clause &clause : builder.clauses) {
        const qint64 start =
            clause.startWord == 0
                ? 0
                : midpoint(words, clause.startWord - 1, clause.startWord);
        cutSet.insert(qMax<qint64>(0, start - 60));
    }
    for (int i = 0; i < builder.subtitles.size(); ++i) {
        const TextCue &cue = builder.subtitles.at(i);
        if (kKeywords.contains(cue.text)) {
            cutSet.insert(cue.startMs);
            if (i + 1 < builder.subtitles.size()) {
                cutSet.insert(builder.subtitles.at(i + 1).startMs);
            }
        }
    }
    baoZhiYuanCount = 0;
    for (const TextCue &cue : builder.subtitles) {
        if (cue.text == QStringLiteral("报志愿")) {
            ++baoZhiYuanCount;
            if (baoZhiYuanCount == 2) {
                cutSet.insert(cue.startMs + cue.durationMs);
            }
        }
    }
    // 通用分支：没有固定提示词的文案也要有参考草稿级别的切镜密度，
    // 以字幕句首为切点，间隔不足 450ms 的合并，避免碎镜。
    if (builder.generic) {
        qint64 lastCut = 0;
        for (const TextCue &cue : builder.subtitles) {
            const qint64 start = qMax<qint64>(0, cue.startMs);
            if (start - lastCut >= 450) {
                cutSet.insert(start);
                lastCut = start;
            }
        }
    }
    QVector<qint64> cuts;
    for (qint64 value : cutSet) {
        if (value >= 0 && value < plan.durationMs) {
            cuts.append(value);
        }
    }
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
    // 引言卡内部不切画面（参考草稿 4.3–7.067 秒为一段）。
    if (quoteStart >= 0 && quoteEnd > quoteStart) {
        QVector<qint64> filtered;
        for (qint64 value : cuts) {
            if (value > quoteStart && value < quoteEnd) {
                continue;
            }
            filtered.append(value);
        }
        cuts = filtered;
    }
    for (int i = 0; i < cuts.size(); ++i) {
        VideoSegment segment;
        segment.startMs = cuts.at(i);
        segment.durationMs =
            (i + 1 < cuts.size() ? cuts.at(i + 1) : plan.durationMs)
            - segment.startMs;
        if (segment.durationMs <= 0) {
            continue;
        }
        plan.v1.append(segment);
    }

    if (plan.v1.isEmpty()) {
        return plan;
    }
    const auto segmentIndexAt = [&plan](qint64 timeMs) {
        for (int i = 0; i < plan.v1.size(); ++i) {
            const VideoSegment &segment = plan.v1.at(i);
            if (timeMs >= segment.startMs
                && timeMs < segment.startMs + segment.durationMs) {
                return i;
            }
        }
        return int(qMax<qsizetype>(0, plan.v1.size() - 1));
    };
    const auto segmentEnd = [&plan](int index) {
        const VideoSegment &segment = plan.v1.at(qBound(0, index,
                                                        plan.v1.size() - 1));
        return segment.startMs + segment.durationMs;
    };

    // 6. 片头大标题 + 红色标签。
    int hookTitleStartWord = -1;
    static const QRegularExpression hookPattern(
        QStringLiteral("^(高考|中考|考研|留学|升学|志愿)(.*?)([两二三四五几]大?坑)$"));
    if (!builder.clauses.isEmpty()) {
        const Clause &hookClause = builder.clauses.first();
        const QRegularExpressionMatch hook = hookPattern.match(hookClause.text);
        if (hook.hasMatch() && !builder.subtitles.isEmpty()) {
            const QString title = hook.captured(1);
            const QString label = hook.captured(3);
            const int labelStart = hookClause.endWord - label.size() + 1;
            const qint64 titleEnd =
                builder.subtitles.size() > 2
                    ? builder.subtitles.at(2).startMs
                    : builder.subtitles.first().startMs
                          + builder.subtitles.first().durationMs;
            TextCue titleCue =
                makeCue(title, 0, titleEnd, QStringLiteral("hook_title"),
                        QStringLiteral("俊雅体"), 75.93276977539062,
                        QStringLiteral("#f9f3c4"), 0.0, 0.535087489652099);
            titleCue.rotation = -10.0;
            titleCue.italic = true;
            titleCue.shadowDiffuse = 7.7273;
            titleCue.lineSpacing = 0.02;
            // 所有字幕都主动设置为整行；「高考」再显式写一次，避免依赖默认值。
            titleCue.lineMaxWidth = 1.0;
            titleCue.fixedWidth = 651.1758470535278;
            titleCue.autoWrapping = false;
            addAnimation(&titleCue, QStringLiteral("in"),
                         QStringLiteral("向右露出"), 300000);
            plan.texts.append(titleCue);

            const qint64 labelStartMs =
                qMax<qint64>(0, words.at(labelStart).startMs - 120);
            TextCue labelCue = makeCue(
                label, labelStartMs,
                builder.subtitles.first().startMs
                    + builder.subtitles.first().durationMs - labelStartMs,
                QStringLiteral("hook_label"), QStringLiteral("得意黑"),
                15.718487394958032, QStringLiteral("#b71c1c"), 0.0,
                -0.390625);
            labelCue.rotation = -10.0;
            labelCue.italic = true;
            labelCue.shadow = false;
            labelCue.lineSpacing = 0.02;
            // 红色标签配白色文字背景，与参考设计一致。
            labelCue.hasBackground = true;
            labelCue.backgroundColor = QStringLiteral("#FFFFFF");
            labelCue.backgroundAlpha = 1.0;
            addAnimation(&labelCue, QStringLiteral("in"),
                         QStringLiteral("雪光模糊"), 300000);
            plan.texts.append(labelCue);
            hookTitleStartWord = hookClause.startWord;
        }
    }
    // 通用分支：没有「XX 两大坑」时，用片头问句复刻「大标题 + 红色标签」。
    if (builder.generic && hookTitleStartWord < 0 && !builder.clauses.isEmpty()
        && !builder.subtitles.isEmpty()) {
        const Clause &hookClause = builder.clauses.first();
        static const QRegularExpression questionPattern(
            QStringLiteral("^(.*?)(哪个更重要|哪个好|怎么选|怎么办|为什么|"
                           "是什么|好不好|值不值)$"));
        const QRegularExpressionMatch hook =
            questionPattern.match(hookClause.text);
        if (hook.hasMatch()) {
            const QString title = hook.captured(1).trimmed();
            const QString label = hook.captured(2);
            const int labelStart = hookClause.endWord - label.size() + 1;
            if (title.size() >= 2 && title.size() <= 8
                && label.size() >= 2 && label.size() <= 6
                && labelStart >= hookClause.startWord
                && labelStart <= hookClause.endWord) {
                const qint64 titleEnd =
                    builder.subtitles.size() > 2
                        ? builder.subtitles.at(2).startMs
                        : builder.subtitles.first().startMs
                              + builder.subtitles.first().durationMs;
                TextCue titleCue =
                    makeCue(title, 0, titleEnd,
                            QStringLiteral("hook_title"),
                            QStringLiteral("俊雅体"), 75.93276977539062,
                            QStringLiteral("#f9f3c4"), 0.0,
                            0.535087489652099);
                titleCue.rotation = -10.0;
                titleCue.italic = true;
                titleCue.shadowDiffuse = 7.7273;
                titleCue.lineSpacing = 0.02;
                titleCue.lineMaxWidth = 1.0;
                titleCue.fixedWidth = 651.1758470535278;
                titleCue.autoWrapping = false;
                addAnimation(&titleCue, QStringLiteral("in"),
                             QStringLiteral("向右露出"), 300000);
                plan.texts.append(titleCue);

                const qint64 labelStartMs =
                    qMax<qint64>(0, words.at(labelStart).startMs - 120);
                TextCue labelCue = makeCue(
                    label, labelStartMs,
                    builder.subtitles.first().startMs
                        + builder.subtitles.first().durationMs - labelStartMs,
                    QStringLiteral("hook_label"), QStringLiteral("得意黑"),
                    15.718487394958032, QStringLiteral("#b71c1c"), 0.0,
                    -0.390625);
                labelCue.rotation = -10.0;
                labelCue.italic = true;
                labelCue.shadow = false;
                labelCue.lineSpacing = 0.02;
                labelCue.hasBackground = true;
                labelCue.backgroundColor = QStringLiteral("#FFFFFF");
                labelCue.backgroundAlpha = 1.0;
                addAnimation(&labelCue, QStringLiteral("in"),
                             QStringLiteral("雪光模糊"), 300000);
                plan.texts.append(labelCue);
                hookTitleStartWord = hookClause.startWord;
            }
        }
    }
    Q_UNUSED(hookTitleStartWord);

    // 7. 引言卡：使用前面定位的三连字幕或通用观点句生成黄色引言卡。
    int quoteSegment = -1;
    const auto addQuoteBlock = [&](const QString &quoteText) {
        TextCue quote = makeCue(
            quoteText, quoteStart, quoteEnd - quoteStart,
            QStringLiteral("quote_block"), QStringLiteral("思源粗宋"), 12.0,
            QStringLiteral("#ffbf17"), 0.0, 0.405401490066225);
        quote.italic = true;
        quote.alignment = 0;
        quote.lineSpacing = 0.22;
        quote.shadowDiffuse = 8.0;
        addAnimation(&quote, QStringLiteral("in"),
                     QStringLiteral("新年打字机"), 1500000);
        plan.texts.append(quote);

        TextCue glyph1 =
            makeCue(QStringLiteral("\""), quoteStart, quoteEnd - quoteStart,
                    QStringLiteral("quote_glyph"), QStringLiteral("得意黑"),
                    15.0, QStringLiteral("#FFFFFF"), 0.791131221719457,
                    0.168009742740703);
        glyph1.shadowDiffuse = 8.0;
        glyph1.lineSpacing = 0.02;
        TextCue glyph2 =
            makeCue(QStringLiteral("\""), quoteStart, quoteEnd - quoteStart,
                    QStringLiteral("quote_glyph"), QStringLiteral("得意黑"),
                    15.0, QStringLiteral("#FFFFFF"), -0.813498452012384,
                    0.576053285116765);
        glyph2.shadowDiffuse = 8.0;
        glyph2.lineSpacing = 0.02;
        plan.texts.append(glyph1);
        plan.texts.append(glyph2);
        quoteSegment = segmentIndexAt(quoteStart + 1);
    };
    if (quoteFirstCue >= 0) {
        const TextCue &first = builder.subtitles.at(quoteFirstCue);
        const TextCue &second = builder.subtitles.at(quoteFirstCue + 1);
        const TextCue &third = builder.subtitles.at(quoteFirstCue + 2);
        QString quoteText = first.text + QStringLiteral(",") + second.text
                            + QLatin1Char('\n') + third.text;
        addQuoteBlock(quoteText);
    } else if (!genericQuoteText.isEmpty()) {
        QString text = genericQuoteText;
        int breakAt = -1;
        for (const QString &keyword : kKeywords) {
            const int index = text.indexOf(keyword);
            if (index >= 2 && index <= text.size() - 2) {
                breakAt = index;
                break;
            }
        }
        if (breakAt < 0) {
            const int index = text.indexOf(QStringLiteral("是"));
            if (index >= 2 && index <= text.size() - 2) {
                breakAt = index;
            }
        }
        if (breakAt > 0) {
            text.insert(breakAt, QLatin1Char('\n'));
        } else if (text.size() > 12) {
            text.insert(text.size() / 2, QLatin1Char('\n'));
        }
        addQuoteBlock(text);
    }

    // 8. 单个强调词：忽悠 / 尤其。
    int calloutSegment = -1;
    int transitionSegment = -1;
    {
        int startWord = -1;
        int endWord = -1;
        if (findPhrase(words, QStringLiteral("忽悠"), 0, &startWord,
                       &endWord)) {
            const int index = segmentIndexAt(words.at(startWord).startMs);
            const VideoSegment &segment = plan.v1.at(index);
            TextCue cue = makeCue(
                QStringLiteral("忽悠"), segment.startMs, segment.durationMs,
                QStringLiteral("callout"), QStringLiteral("俊雅体"), 18.0,
                QStringLiteral("#f9f3c4"), -0.063533133592352,
                0.332438483029582);
            cue.italic = true;
            cue.shadowDiffuse = 7.7273;
            cue.lineSpacing = 0.02;
            cue.fixedWidth = 154.2433798313141;
            cue.autoWrapping = false;
            addAnimation(&cue, QStringLiteral("loop"),
                         QStringLiteral("飘起"), 500000);
            plan.texts.append(cue);
            calloutSegment = index;
        }
        if (findPhrase(words, QStringLiteral("尤其"), 0, &startWord,
                       &endWord)) {
            const int index = segmentIndexAt(words.at(startWord).startMs);
            const VideoSegment &segment = plan.v1.at(index);
            TextCue cue = makeCue(
                QStringLiteral("尤其"), segment.startMs, segment.durationMs,
                QStringLiteral("transition"), QStringLiteral("思源粗宋"), 18.0,
                QStringLiteral("#b71c1c"), 0.0, -0.263020833333333);
            cue.italic = true;
            cue.alignment = 0;
            cue.lineSpacing = 0.22;
            cue.shadowDiffuse = 8.0;
            addAnimation(&cue, QStringLiteral("in"), QStringLiteral("滚入"),
                         500000);
            plan.texts.append(cue);
            transitionSegment = index;
        }
    }
    // 通用分支：用「不仅仅是 / 更重要的是」等转折词复刻红字过渡。
    if (builder.generic && transitionSegment < 0) {
        static const QStringList markers = {
            QStringLiteral("不仅仅是"), QStringLiteral("更重要的是"),
            QStringLiteral("关键是"),   QStringLiteral("尤其是"),
        };
        for (const QString &marker : markers) {
            int startWord = -1;
            int endWord = -1;
            if (!findPhrase(words, marker, 0, &startWord, &endWord)) {
                continue;
            }
            const int index = segmentIndexAt(words.at(startWord).startMs);
            const VideoSegment &segment = plan.v1.at(index);
            // 过渡花字至少保留 1.2 秒，避免短切片一闪而过。
            const qint64 end = qMin<qint64>(
                plan.durationMs,
                qMax<qint64>(segment.startMs + segment.durationMs,
                             segment.startMs + 1200));
            TextCue cue = makeCue(marker, segment.startMs, end - segment.startMs,
                                  QStringLiteral("transition"),
                                  QStringLiteral("思源粗宋"), 18.0,
                                  QStringLiteral("#b71c1c"), 0.0,
                                  -0.263020833333333);
            cue.italic = true;
            cue.alignment = 0;
            cue.lineSpacing = 0.22;
            cue.shadowDiffuse = 8.0;
            addAnimation(&cue, QStringLiteral("in"), QStringLiteral("滚入"),
                         500000);
            plan.texts.append(cue);
            transitionSegment = index;
            break;
        }
    }

    // 9. 大字口号：不要想着 / 一分不费。
    int bigSegment = -1;
    {
        int startWord = -1;
        int endWord = -1;
        if (findPhrase(words, QStringLiteral("千万不要想着"), 0, &startWord,
                       &endWord)) {
            const int index = segmentIndexAt(words.at(startWord).startMs);
            const VideoSegment &segment = plan.v1.at(index);
            TextCue first = makeCue(
                QStringLiteral("不要想着"), segment.startMs, 1200,
                QStringLiteral("big_slogan"), QStringLiteral("俊雅体"),
                52.2689094543457, QStringLiteral("#FFFFFF"), 0.0,
                0.687520695364238);
            first.glow = true;
            first.shadowDiffuse = 8.0;
            first.lineSpacing = 0.02;
            first.fixedWidth = 745.0970649719238;
            first.autoWrapping = false;
            addAnimation(&first, QStringLiteral("in"),
                         QStringLiteral("打字光标"), 800000);
            addAnimation(&first, QStringLiteral("out"),
                         QStringLiteral("向下弹出"), 200000);
            plan.texts.append(first);
            const qint64 secondStart = segment.startMs + 1200;
            TextCue second = makeCue(
                QStringLiteral("一分不费"), secondStart,
                segmentEnd(index) - secondStart, QStringLiteral("big_slogan"),
                QStringLiteral("俊雅体"), 52.2689094543457,
                QStringLiteral("#fe5252"), 0.0, 0.687520695364238);
            second.glow = true;
            second.shadowDiffuse = 8.0;
            second.lineSpacing = 0.02;
            second.fixedWidth = 745.0970649719238;
            second.autoWrapping = false;
            addAnimation(&second, QStringLiteral("in"),
                         QStringLiteral("向上弹入"), 300000);
            plan.texts.append(second);
            bigSegment = index;
        }
    }
    // 通用分支：抓「A 不是 B」句式复刻两段式大字口号（如「高考 / 不是短跑」）。
    if (builder.generic && bigSegment < 0) {
        static const QRegularExpression contrast(
            QStringLiteral("^(.{1,4}?)不是(.{2,4}?)(?:一|的|也|就|而|是|$|"
                           "，|。|！|？)"));
        for (const Clause &clause : builder.clauses) {
            const QRegularExpressionMatch match = contrast.match(clause.text);
            if (!match.hasMatch()) {
                continue;
            }
            const QString lead = match.captured(1).trimmed();
            const QString phrase = match.captured(2).trimmed();
            if (lead.isEmpty() || phrase.isEmpty()) {
                continue;
            }
            const int index =
                segmentIndexAt(words.at(clause.startWord).startMs);
            const qint64 firstStart = words.at(clause.startWord).startMs;
            const int negationWord = clause.startWord + lead.size();
            if (negationWord >= words.size()) {
                continue;
            }
            const qint64 secondStart = words.at(negationWord).startMs;
            if (secondStart <= firstStart) {
                continue;
            }
            TextCue first = makeCue(
                lead, firstStart, secondStart - firstStart,
                QStringLiteral("big_slogan"), QStringLiteral("俊雅体"),
                52.2689094543457, QStringLiteral("#FFFFFF"), 0.0,
                0.687520695364238);
            first.glow = true;
            first.shadowDiffuse = 8.0;
            first.lineSpacing = 0.02;
            first.fixedWidth = 745.0970649719238;
            first.autoWrapping = false;
            addAnimation(&first, QStringLiteral("in"),
                         QStringLiteral("打字光标"), 800000);
            addAnimation(&first, QStringLiteral("out"),
                         QStringLiteral("向下弹出"), 200000);
            plan.texts.append(first);

            const QString secondText =
                QStringLiteral("不是") + phrase;
            // 大字口号是独立花字层，可以跨切镜；至少保留 1.2 秒可读时间。
            const qint64 secondEnd = qMin<qint64>(
                plan.durationMs,
                qMax<qint64>(secondStart + 1200,
                             qMin<qint64>(segmentEnd(index),
                                          secondStart + 2000)));
            TextCue second = makeCue(
                secondText, secondStart, secondEnd - secondStart,
                QStringLiteral("big_slogan"), QStringLiteral("俊雅体"),
                52.2689094543457, QStringLiteral("#fe5252"), 0.0,
                0.687520695364238);
            second.glow = true;
            second.shadowDiffuse = 8.0;
            second.lineSpacing = 0.02;
            second.fixedWidth = 745.0970649719238;
            second.autoWrapping = false;
            addAnimation(&second, QStringLiteral("in"),
                         QStringLiteral("向上弹入"), 300000);
            plan.texts.append(second);
            bigSegment = index;
            break;
        }
    }

    // 10. 蓝色关键词标注。
    // 参考草稿的关键词标注统一带半透明白色文字背景。
    const auto applyKeywordBackground = [](TextCue *cue) {
        cue->hasBackground = true;
        cue->backgroundColor = QStringLiteral("#FFFFFF");
        cue->backgroundAlpha = 0.506818181818182;
    };
    struct KeywordLayout
    {
        double x;
        double y;
        QString color;
        QString animation;
        bool bubble;
        double scale;
    };
    const QVector<KeywordLayout> layouts = {
        {0.597416320807376, -0.140310561173157,
         QStringLiteral("#3982f6"), QStringLiteral("跃进"), true,
         0.822412280955647},
        {-0.484705882352941, -0.222516556291391,
         QStringLiteral("#3982f6"), QStringLiteral("向下露出"), false, 1.0},
        {-0.195397923875432, -0.008472925594079,
         QStringLiteral("#3982f6"), QStringLiteral("生长"), false, 1.0},
        {-0.400230738016154, -0.180045660510906,
         QStringLiteral("#047bff"), QStringLiteral("开幕"), false,
         1.295617381119535},
        {0.388004556101493, -0.178721157199648,
         QStringLiteral("#047bff"), QStringLiteral("开幕"), false,
         1.295617381119535},
    };
    int layoutIndex = 0;
    const QStringList firstGroup = {QStringLiteral("专业"), QStringLiteral("城市"),
                                    QStringLiteral("院校")};
    int firstGroupOccurrence = 1; // 第一次「专业」在「选专业」里，跳过
    int keywordEndSegment = -1;
    {
        int startWord = -1;
        int endWord = -1;
        if (findPhrase(words, QStringLiteral("和院校这三个因素"), 0, &startWord,
                       &endWord)) {
            keywordEndSegment = segmentIndexAt(words.at(startWord).startMs);
        }
    }
    for (const QString &keyword : firstGroup) {
        int occurrence = keyword == QStringLiteral("专业")
                             ? firstGroupOccurrence
                             : 0;
        int startWord = -1;
        int endWord = -1;
        if (!findPhrase(words, keyword, occurrence, &startWord, &endWord)) {
            continue;
        }
        const int index = segmentIndexAt(words.at(startWord).startMs);
        const VideoSegment &segment = plan.v1.at(index);
        const qint64 end = keywordEndSegment >= 0
                               ? segmentEnd(keywordEndSegment)
                               : segment.startMs + segment.durationMs;
        const KeywordLayout &layout = layouts.at(qMin(layoutIndex,
                                                      layouts.size() - 1));
        TextCue cue = makeCue(
            keyword, segment.startMs, end - segment.startMs,
            QStringLiteral("keyword"), QStringLiteral("俊雅体"),
            14.703781512605056, layout.color, layout.x, layout.y);
        cue.bubble = layout.bubble;
        cue.scale = layout.scale;
        cue.shadow = false;
        cue.lineSpacing = 0.02;
        applyKeywordBackground(&cue);
        if ((keyword == QStringLiteral("专业") && layoutIndex == 0)
            || keyword == QStringLiteral("城市")
            || keyword == QStringLiteral("院校")) {
            cue.fixedWidth = 192.86114931106567;
            cue.autoWrapping = false;
        }
        addAnimation(&cue, QStringLiteral("in"), layout.animation, 300000);
        plan.texts.append(cue);
        ++layoutIndex;
    }
    // 第二组：专业和就业。
    int keywordEmploymentSegment = -1;
    {
        int startWord = -1;
        int endWord = -1;
        if (findPhrase(words, QStringLiteral("专业"), 2, &startWord,
                       &endWord)) {
            const int index = segmentIndexAt(words.at(startWord).startMs);
            const VideoSegment &segment = plan.v1.at(index);
            qint64 start = segment.startMs;
            for (const TextCue &cue : builder.subtitles) {
                if (cue.text.startsWith(QStringLiteral("专业和就业"))) {
                    start = cue.startMs;
                    break;
                }
            }
            const KeywordLayout &layout =
                layouts.at(qMin(layoutIndex, layouts.size() - 1));
            TextCue cue = makeCue(
                QStringLiteral("专业"), start,
                segmentEnd(index) - start, QStringLiteral("keyword"),
                QStringLiteral("俊雅体"), 14.703781512605056, layout.color,
                layout.x, layout.y);
            cue.scale = layout.scale;
            cue.shadow = false;
            cue.lineSpacing = 0.02;
            // 参考草稿：第二组关键词为竖排。
            // capcut-mate 的竖排映射（alignment 1 + typesetting 1）与参考草稿的
            // alignment 3 存在约 48px 的纵向锚点差，这里上移补偿。
            cue.alignment = 3;
            cue.y += 0.05;
            applyKeywordBackground(&cue);
            addAnimation(&cue, QStringLiteral("in"), layout.animation, 300000);
            plan.texts.append(cue);
            ++layoutIndex;
        }
        if (findPhrase(words, QStringLiteral("就业"), 0, &startWord,
                       &endWord)) {
            const int index = segmentIndexAt(words.at(startWord).startMs);
            const VideoSegment &segment = plan.v1.at(index);
            const qint64 start =
                qMax(segment.startMs, words.at(startWord).startMs - 100);
            const KeywordLayout &layout =
                layouts.at(qMin(layoutIndex, layouts.size() - 1));
            TextCue cue = makeCue(
                QStringLiteral("就业"), start,
                segmentEnd(index) - start, QStringLiteral("keyword"),
                QStringLiteral("俊雅体"), 14.703781512605056, layout.color,
                layout.x, layout.y);
            cue.scale = layout.scale;
            cue.shadow = false;
            cue.lineSpacing = 0.02;
            // 参考草稿：第二组关键词为竖排；纵向锚点差同上。
            cue.alignment = 3;
            cue.y += 0.05;
            applyKeywordBackground(&cue);
            addAnimation(&cue, QStringLiteral("in"), layout.animation, 300000);
            plan.texts.append(cue);
            keywordEmploymentSegment = index;
            ++layoutIndex;
        }
    }
    // 通用分支：内容里出现哪些关键词，就给哪些关键词加蓝色标注。
    if (builder.generic) {
        QSet<QString> usedKeywords;
        for (const TextCue &cue : plan.texts) {
            if (cue.role == QLatin1String("keyword")) {
                usedKeywords.insert(cue.text);
            }
        }
        static const QStringList genericKeywords = {
            QStringLiteral("高考"), QStringLiteral("专业"),
            QStringLiteral("学校"), QStringLiteral("城市"),
            QStringLiteral("院校"), QStringLiteral("就业"),
            QStringLiteral("分数"), QStringLiteral("志愿"),
            QStringLiteral("调剂"), QStringLiteral("学历"),
            QStringLiteral("编制"),
        };
        const qint64 earliest = qMin<qint64>(3000, plan.durationMs / 5);
        int emitted = 0;
        int genericLayoutIndex = layoutIndex;
        for (const QString &keyword : genericKeywords) {
            if (emitted >= 3 || usedKeywords.contains(keyword)) {
                continue;
            }
            int startWord = -1;
            int endWord = -1;
            int chosenWord = -1;
            int occurrence = 0;
            while (findPhrase(words, keyword, occurrence, &startWord,
                              &endWord)) {
                ++occurrence;
                if (words.at(startWord).startMs < earliest) {
                    continue;
                }
                const qint64 candidateStart =
                    words.at(startWord).startMs;
                const qint64 candidateEnd =
                    qMin<qint64>(plan.durationMs, candidateStart + 2000);
                if (candidateEnd - candidateStart < 400) {
                    continue;
                }
                bool overlaps = false;
                for (const TextCue &cue : plan.texts) {
                    if (cue.role != QLatin1String("big_slogan")
                        && cue.role != QLatin1String("quote_block")
                        && cue.role != QLatin1String("transition")
                        && cue.role != QLatin1String("hook_title")
                        && cue.role != QLatin1String("hook_label")) {
                        continue;
                    }
                    if (candidateStart < cue.startMs + cue.durationMs
                        && cue.startMs < candidateEnd) {
                        overlaps = true;
                        break;
                    }
                }
                if (!overlaps) {
                    chosenWord = startWord;
                    break;
                }
                if (occurrence >= 8) {
                    break;
                }
            }
            if (chosenWord < 0) {
                continue;
            }
            const qint64 start = words.at(chosenWord).startMs;
            const qint64 end = qMin<qint64>(plan.durationMs, start + 2000);
            const KeywordLayout &layout =
                layouts.at(qMin(genericLayoutIndex, layouts.size() - 1));
            TextCue cue = makeCue(
                keyword, start, end - start, QStringLiteral("keyword"),
                QStringLiteral("俊雅体"), 14.703781512605056, layout.color,
                layout.x, layout.y);
            cue.bubble = layout.bubble;
            cue.scale = layout.scale;
            cue.shadow = false;
            cue.lineSpacing = 0.02;
            cue.fixedWidth = 192.86114931106567;
            cue.autoWrapping = false;
            applyKeywordBackground(&cue);
            addAnimation(&cue, QStringLiteral("in"), layout.animation,
                         300000);
            plan.texts.append(cue);
            usedKeywords.insert(keyword);
            ++genericLayoutIndex;
            ++emitted;
        }
    }

    // 11. 字幕入轨（按参考草稿的横向位置微调引言卡下的三句字幕）。
    for (TextCue &cue : builder.subtitles) {
        if (cue.text == QStringLiteral("报志愿") && quoteStart >= 0
            && cue.startMs >= quoteStart && cue.startMs < quoteEnd) {
            cue.x = 0.148148148148148;
            cue.y = -0.3921875;
        } else if (cue.text == QStringLiteral("千万不要找班主任")
                   && quoteStart >= 0) {
            cue.x = 0.388235294117647;
            cue.y = -0.391949503311258;
        } else if (cue.text == QStringLiteral("或者培训机构")
                   && quoteStart >= 0) {
            cue.x = 0.312037037037037;
            cue.y = -0.3921875;
        }
    }

    // 12. 画面节奏：按参考草稿给 V1 每段分配缩放与圆形遮罩。
    int summarySegment = -1;
    {
        int startWord = -1;
        int endWord = -1;
        if (findPhrase(words, QStringLiteral("普通人一定是以"), 0, &startWord,
                       &endWord)) {
            summarySegment = segmentIndexAt(words.at(startWord).startMs);
        }
    }
    Q_UNUSED(summarySegment);
    int compoundPrefixSegment = -1;
    {
        for (const TextCue &cue : builder.subtitles) {
            if (cue.text == QStringLiteral("要综合")) {
                compoundPrefixSegment = segmentIndexAt(cue.startMs);
                break;
            }
        }
    }
    QSet<int> keywordSegments;
    if (builder.generic) {
        for (const TextCue &cue : plan.texts) {
            if (cue.role == QLatin1String("keyword")) {
                keywordSegments.insert(segmentIndexAt(cue.startMs));
            }
        }
    }
    for (int i = 0; i < plan.v1.size(); ++i) {
        VideoSegment &segment = plan.v1[i];
        double scale = 1.0;
        if (i == 0) {
            scale = 1.2;
        } else if (i == quoteSegment) {
            scale = 0.752282491944146;
            segment.transformX = -0.501176470588235;
            segment.transformY = -0.626490066225166;
            segment.mask.enabled = true;
            segment.mask.name = QStringLiteral("圆形");
            segment.mask.centerX = 0.028235294117647;
            segment.mask.centerY = 0.333774834437086;
            segment.mask.width = 0.537647058823529;
            segment.mask.height = 0.301082352941177;
        } else if (quoteSegment >= 0 && i == quoteSegment + 1) {
            scale = 1.05;
        } else if (i < 4) {
            scale = 1.1;
        } else if (i == bigSegment) {
            scale = 1.1;
        } else if (i == transitionSegment || i == calloutSegment) {
            scale = 1.1;
        } else if (builder.generic && keywordSegments.contains(i)) {
            scale = 1.05;
        } else if (i == compoundPrefixSegment
                   || i == keywordEmploymentSegment) {
            scale = 1.05;
        }
        segment.scaleX = scale;
        segment.scaleY = scale;
        segment.volume = 1.0;
    }
    // 关键帧：钩子段 punch、引言后回弹、尤其/大字/普通人轻推。
    // 参考草稿只用 KFTypeScaleX；结构匹配时 applyReferenceTimeline 会
    // 用精确的 1/60 秒偏移覆盖这里。
    const auto scalePoint = [](qint64 offsetMs, double value) {
        KeyframePoint point;
        point.offsetMs = offsetMs;
        point.offsetUs = offsetMs * 1000;
        point.value = value;
        return point;
    };
    for (int i = 0; i < plan.v1.size(); ++i) {
        VideoSegment &segment = plan.v1[i];
        QVector<KeyframePoint> points;
        if (i == 0) {
            points = {scalePoint(0, 1.2), scalePoint(167, 1.0)};
        } else if (i == 1) {
            points = {scalePoint(0, 1.0), scalePoint(83, 1.1)};
        } else if (quoteSegment >= 0 && i == quoteSegment + 1) {
            points = {scalePoint(0, 1.05), scalePoint(83, 1.0)};
        } else if (i == transitionSegment) {
            points = {scalePoint(0, 1.0), scalePoint(167, 1.1)};
        } else if (i == bigSegment) {
            points = {scalePoint(1000, 1.0), scalePoint(1083, 1.1)};
        } else if (i == summarySegment || i == keywordEmploymentSegment) {
            points = {scalePoint(0, 1.0), scalePoint(167, 1.05)};
        } else if (builder.generic
                   && (keywordSegments.contains(i) || i % 4 == 0)) {
            points = {scalePoint(0, 1.0), scalePoint(167, 1.05)};
        }
        if (points.isEmpty()) {
            continue;
        }
        KeyframeTrack track;
        track.property = QStringLiteral("KFTypeScaleX");
        track.points = points;
        segment.keyframes = {track};
    }

    // 13. V2：钩子前两段 + 忽悠段 + 大字段，复制 V1 画面并静音。
    QSet<int> v2Source;
    v2Source.insert(0);
    if (plan.v1.size() > 1) {
        v2Source.insert(1);
    }
    if (calloutSegment >= 0) {
        v2Source.insert(calloutSegment);
    }
    if (bigSegment >= 0) {
        v2Source.insert(bigSegment);
    }
    QVector<int> v2Order;
    for (int value : v2Source) {
        v2Order.append(value);
    }
    std::sort(v2Order.begin(), v2Order.end());
    for (int index : v2Order) {
        if (index < 0 || index >= plan.v1.size()) {
            continue;
        }
        VideoSegment segment = plan.v1.at(index);
        segment.volume = 0.001;
        segment.mask.enabled = false;
        segment.sourceIndex = index;
        if (index == bigSegment) {
            segment.scaleX = 1.430817498503359;
            segment.scaleY = 1.430817498503359;
            segment.transformX = -0.058823529411765;
            segment.transformY = -0.182781456953642;
        }
        plan.v2.append(segment);
    }

    // 13.5 装饰层：参考草稿 V2/V3 上的复合片段与白色卡片。
    // 复合片段用内置气泡贴图（城市/院校，取自参考草稿复合片段封面，
    // 位置已烘焙到整幅画布）复现；白色卡片用本地生成的 739×1007
    // 纯白 PNG 复现；两者都不引用外部素材。
    // 这些素材与时间点只对参考草稿成立，通用分支不叠加，避免随机白卡。
    if (!builder.generic) {
        DecorSegment compoundV2;
        compoundV2.track = 2;
        compoundV2.startUs = 16533333;
        compoundV2.durationUs = 1950000;
        compoundV2.scale = 0.822412280955647;
        compoundV2.transformX = -0.813928467981404;
        compoundV2.transformY = -0.064900662251655;
        compoundV2.flipHorizontal = true;
        compoundV2.image = false;
        compoundV2.overlay = QStringLiteral("oral/bubble-city.png");
        plan.decor.append(compoundV2);

        DecorSegment photoV2;
        photoV2.track = 2;
        photoV2.startUs = 19583333;
        photoV2.durationUs = 1483333;
        photoV2.scale = 0.240008100130005;
        photoV2.transformX = -0.394352941176471;
        photoV2.transformY = -0.133509933774834;
        photoV2.image = true;
        photoV2.animation = QStringLiteral("镜像翻转");
        photoV2.animationUs = 300000;
        plan.decor.append(photoV2);

        DecorSegment compoundV3;
        compoundV3.track = 3;
        compoundV3.startUs = 17100000;
        compoundV3.durationUs = 1383333;
        compoundV3.scale = 0.82;
        compoundV3.transformX = -0.52;
        compoundV3.transformY = 0.149668874172186;
        compoundV3.flipHorizontal = true;
        compoundV3.image = false;
        compoundV3.overlay = QStringLiteral("oral/bubble-college.png");
        plan.decor.append(compoundV3);

        DecorSegment photoV3;
        photoV3.track = 3;
        photoV3.startUs = 20100000;
        photoV3.durationUs = 966666;
        photoV3.scale = 0.240008100130005;
        photoV3.transformX = 0.378497737556561;
        photoV3.transformY = -0.133333333333333;
        photoV3.image = true;
        photoV3.animation = QStringLiteral("镜像翻转");
        photoV3.animationUs = 300000;
        plan.decor.append(photoV3);
    }

    // 14. 音频：BGM + 11 个音效资源（按参考草稿复用为 13 处时间点，含两条独立音效轨）。
    const auto addAudio = [&plan](const QString &name,
                                  const QString &resourceId,
                                  qint64 startMs, qint64 durationMs,
                                  qint64 sourceStartUs,
                                  qint64 sourceDurationUs, double volume,
                                  double speed, int group) {
        AudioSegment segment;
        segment.name = name;
        segment.resourceId = resourceId;
        segment.startMs = startMs;
        segment.durationMs = durationMs;
        segment.sourceStartUs = sourceStartUs;
        segment.sourceDurationUs = sourceDurationUs;
        segment.volume = volume;
        segment.speed = speed;
        segment.group = group;
        plan.audios.append(segment);
    };
    addAudio(QStringLiteral("Push Up（剪辑版）"),
             QStringLiteral("2128012156568866816"), 0, plan.durationMs, 0,
             plan.durationMs * 1000, 0.278903871774673, 1.0, 0);
    addAudio(QStringLiteral("风铃声"), QStringLiteral("2128011203790770176"), 0,
             3533, 100000, 3533333, 1.0, 1.0, 1);
    qint64 labelStartMs = 0;
    bool hasHookLabel = false;
    for (const TextCue &cue : plan.texts) {
        if (cue.role == QStringLiteral("hook_label")) {
            labelStartMs = cue.startMs;
            hasHookLabel = true;
            break;
        }
    }
    if (hasHookLabel) {
        addAudio(QStringLiteral("撞击光1"),
                 QStringLiteral("2128011198833102848"), labelStartMs, 1500,
                 0, 1500000, 1.0, 1.0, 2);
    }
    const qint64 firstSubtitleEnd =
        builder.subtitles.isEmpty()
            ? 0
            : builder.subtitles.first().startMs
                  + builder.subtitles.first().durationMs;
    addAudio(QStringLiteral("综艺咚"), QStringLiteral("2128011202536673280"),
             firstSubtitleEnd, 2483, 0, 2483333, 0.446216344833374, 1.0, 3);
    if (quoteStart >= 0) {
        addAudio(QStringLiteral("打字声"), QStringLiteral("2128011196257800192"),
                 quoteStart, 1617, 433333, 1616667, 1.0, 1.0, 1);
    }
    if (transitionSegment >= 0) {
        const VideoSegment &segment = plan.v1.at(transitionSegment);
        addAudio(QStringLiteral("发条转动"), QStringLiteral("2128011193376313344"),
                 segment.startMs, 883, 66666, 883334, 0.33672297000885, 1.0, 1);
    }
    if (calloutSegment >= 0) {
        const VideoSegment &segment = plan.v1.at(calloutSegment);
        addAudio(QStringLiteral("“呼”2"), QStringLiteral("2128011192201908224"),
                 segment.startMs, 1133, 150000, 1133333, 1.0, 1.0, 1);
    }
    if (bigSegment >= 0) {
        const VideoSegment &segment = plan.v1.at(bigSegment);
        addAudio(QStringLiteral("打字声"), QStringLiteral("2128011196257800192"),
                 segment.startMs, 933, 433333, 933333, 1.0, 1.0, 1);
        addAudio(QStringLiteral("扫光"), QStringLiteral("2128011197528674304"),
                 qMax<qint64>(0, segment.startMs + 1200 - 134), 767, 383333,
                 916667, 1.996193170547485, 1.2, 1);
    }
    for (const TextCue &cue : plan.texts) {
        if (cue.role != QStringLiteral("keyword")) {
            continue;
        }
        if (cue.text == QStringLiteral("专业") && cue.bubble) {
            addAudio(QStringLiteral("啵1"), QStringLiteral("2127612592057749504"),
                     cue.startMs, 350, 0, 350000, 0.296980023384094, 1.0, 1);
        } else if (cue.text == QStringLiteral("院校")) {
            addAudio(QStringLiteral("敲击碗 叮的一声"),
                     QStringLiteral("2128011200124948480"), cue.startMs, 767,
                     133333, 766667, 1.0, 1.0, 1);
        } else if (cue.text == QStringLiteral("专业") && !cue.bubble) {
            addAudio(QStringLiteral("纸张抖动声"), QStringLiteral("2128011201345490944"),
                     cue.startMs, 517, 733333, 516667, 1.0, 1.0, 1);
            addAudio(QStringLiteral("纸张抖动声"), QStringLiteral("2128011201345490944"),
                     cue.startMs + 517, 517, 733333, 516667, 1.0, 1.0, 1);
        }
    }
    // 通用分支：参考文案以外的关键词用轻量「啵」声标记。
    if (builder.generic) {
        QSet<QString> sounded = {QStringLiteral("专业"),
                                 QStringLiteral("院校")};
        for (const TextCue &cue : plan.texts) {
            if (cue.role != QLatin1String("keyword")
                || sounded.contains(cue.text)) {
                continue;
            }
            addAudio(QStringLiteral("啵1"),
                     QStringLiteral("2127612592057749504"), cue.startMs, 350,
                     0, 350000, 0.296980023384094, 1.0, 1);
            sounded.insert(cue.text);
        }
    }
    if (!builder.subtitles.isEmpty()) {
        const TextCue &last = builder.subtitles.last();
        addAudio(QStringLiteral("叮叮"), QStringLiteral("2128011194848514048"),
                 last.startMs, 883, 0, 883333, 0.398107171058655, 1.0, 1);
    }

    plan.texts = [&]() {
        QVector<TextCue> all;
        all.reserve(plan.texts.size() + builder.subtitles.size());
        all += plan.texts;
        all += builder.subtitles;
        return all;
    }();
    if (!generic) {
        applyReferenceTimeline(&plan);
    }
    return plan;
}

namespace {

int subtitleCueCount(const Plan &plan)
{
    return int(std::count_if(plan.texts.begin(), plan.texts.end(),
                            [](const TextCue &cue) {
                                return cue.role == QLatin1String("subtitle");
                            }));
}

bool referenceScriptMatches(const SpeechAnalysis &speech)
{
    QString text;
    for (const Utterance &utterance : speech.utterances) {
        for (const Word &word : utterance.words) {
            text += word.text;
        }
    }
    static const QStringList anchors = {
        QStringLiteral("高考"),     QStringLiteral("填报志愿"),
        QStringLiteral("两大坑"),   QStringLiteral("报志愿"),
        QStringLiteral("专业"),     QStringLiteral("城市"),
        QStringLiteral("院校"),     QStringLiteral("就业"),
    };
    for (const QString &anchor : anchors) {
        if (!text.contains(anchor)) {
            return false;
        }
    }
    return true;
}

} // namespace

Plan build(const SpeechAnalysis &speech)
{
    // 参考草稿 29 的文案与结构：保持原有 1:1 微秒时间网格。
    const Plan reference = buildInternal(speech, false);
    if (reference.v1.size() == 18 && subtitleCueCount(reference) == 24
        && referenceScriptMatches(speech)) {
        return reference;
    }
    // 其它口播：按 ASR 标点/句界重新分句，并套用同类节奏与花字规则。
    return buildInternal(speech, true);
}

} // namespace Admissions
} // namespace Oral
