// 文件作用：SRT 字幕文本生成，覆盖「AI 成片结果」页的直播全文导出。
#include "SrtExport.h"

#include <QStringList>
#include <QVector>

#include <algorithm>

namespace {

// SRT 的每条字幕用空行分隔，正文中不能出现空行；同时统一换行符。
QString normalizeCueText(const QString &raw)
{
    QString text = raw;
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));

    QStringList lines;
    for (const QString &line : text.split(QLatin1Char('\n'))) {
        const QString trimmed = line.trimmed();
        if (!trimmed.isEmpty()) {
            lines.append(trimmed);
        }
    }
    return lines.join(QLatin1Char('\n'));
}

} // namespace

QString SrtExport::formatTimestamp(qint64 ms)
{
    const qint64 clamped = qMax<qint64>(0, ms);
    const qint64 hours = clamped / 3600000;
    const qint64 minutes = (clamped / 60000) % 60;
    const qint64 seconds = (clamped / 1000) % 60;
    const qint64 millis = clamped % 1000;
    return QStringLiteral("%1:%2:%3,%4")
        .arg(hours, 2, 10, QLatin1Char('0'))
        .arg(minutes, 2, 10, QLatin1Char('0'))
        .arg(seconds, 2, 10, QLatin1Char('0'))
        .arg(millis, 3, 10, QLatin1Char('0'));
}

QString SrtExport::buildFullTranscript(const AsrTranscript &transcript)
{
    struct Cue
    {
        qint64 startMs = 0;
        qint64 endMs = 0;
        QString text;
    };

    QVector<Cue> cues;
    cues.reserve(transcript.utterances.size());
    for (const AsrUtterance &utterance : transcript.utterances) {
        const QString text = normalizeCueText(utterance.text);
        if (text.isEmpty()) {
            continue;
        }
        Cue cue;
        cue.startMs = qMax<qint64>(0, utterance.startMs);
        cue.endMs = utterance.endMs;
        cue.text = text;
        cues.append(cue);
    }
    if (cues.isEmpty()) {
        return QString();
    }
    std::stable_sort(cues.begin(), cues.end(), [](const Cue &a, const Cue &b) {
        return a.startMs < b.startMs;
    });

    QString output;
    int sequence = 1;
    for (int i = 0; i < cues.size(); ++i) {
        Cue &cue = cues[i];
        // 旧缓存可能只保存了句级文本；结束时间不晚于开始时间时补一个有效时长，
        // 并尽量不越过下一句的起点。
        if (cue.endMs <= cue.startMs) {
            qint64 fallbackEnd = cue.startMs + 1000;
            if (i + 1 < cues.size() && cues.at(i + 1).startMs > cue.startMs) {
                fallbackEnd = qMin(fallbackEnd, cues.at(i + 1).startMs);
            }
            cue.endMs = qMax(cue.startMs + 1, fallbackEnd);
        }

        output += QString::number(sequence++);
        output += QLatin1Char('\n');
        output += formatTimestamp(cue.startMs);
        output += QStringLiteral(" --> ");
        output += formatTimestamp(cue.endMs);
        output += QLatin1Char('\n');
        output += cue.text;
        output += QStringLiteral("\n\n");
    }
    return output;
}
