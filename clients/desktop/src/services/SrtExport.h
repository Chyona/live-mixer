#pragma once

// 文件作用：把整段直播的 ASR 转写稿导出为标准 SRT 字幕文本。
// 用于「AI 成片结果」页导出直播全文，一句 ASR 句段对应一条字幕，
// 时间轴沿用源视频上的绝对毫秒时间。

#include "../data/ClipTypes.h"

#include <QString>

namespace SrtExport {

// 毫秒时间戳格式化为 SRT 时间码 HH:MM:SS,mmm；负数按 0 处理。
QString formatTimestamp(qint64 ms);

// 把完整转写稿格式化为 SRT 文本：按时间排序、跳过空白句段，
// 异常时间范围会补齐为有效时长。没有任何可用句段时返回空字符串。
QString buildFullTranscript(const AsrTranscript &transcript);

} // namespace SrtExport
