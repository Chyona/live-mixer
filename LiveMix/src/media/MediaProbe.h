#pragma once

#include "../data/MediaTypes.h"

#include <QString>

namespace MediaProbe {

// Blocking ffprobe call with a bounded timeout. Callers should show a wait
// cursor when invoking this from the UI thread.
ProbeInfo probe(const QString &filePath, int timeoutMs = 15000);

// 解复用统计的首条视频流（忽略 attached_pic 封面）与首条音频流包数。
// 缺失的流保持 -1；统计失败（ffprobe 不可用、超时、解析失败等）时 ok 为 false。
struct PacketCounts
{
    qint64 video = -1;
    qint64 audio = -1;
    bool ok = false;
};

// 会读完整段输入（不解码），长录像耗时较长，仅在需要核对完整性时作为兜底调用。
PacketCounts packetCounts(const QString &filePath, int timeoutMs = 5 * 60 * 1000);

} // namespace MediaProbe
