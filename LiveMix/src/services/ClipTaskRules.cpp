#include "ClipTaskRules.h"

int minClipCountForDuration(qint64 durationMs)
{
    if (durationMs <= 0) {
        return 1;
    }
    return int(qMax<qint64>(1, (durationMs + kMaxClipMaterialMs - 1)
                                   / kMaxClipMaterialMs));
}

int maxClipCountForDuration(qint64 durationMs)
{
    if (durationMs <= 0) {
        // 时长未知时保留旧版上限，避免界面出现无法输入的极大值。
        return 100;
    }
    return int(qMax<qint64>(1, durationMs / kMinClipMaterialMs));
}

int defaultClipCountForDuration(qint64 durationMs)
{
    if (durationMs <= 0) {
        return 1;
    }
    return int(qMax<qint64>(1, (durationMs + kDefaultClipMaterialMs - 1)
                                   / kDefaultClipMaterialMs));
}
