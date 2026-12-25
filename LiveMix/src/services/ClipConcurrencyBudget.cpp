#include "ClipConcurrencyBudget.h"

#include "ClipTaskRules.h"

#include <QMutexLocker>

ClipConcurrencyBudget::ClipConcurrencyBudget()
{
    m_limits[AsrChunk] = kMaxConcurrentAsrChunks;
    m_limits[LlmSelection] = kMaxConcurrentLlmSelections;
    m_limits[DraftBuild] = kMaxConcurrentDraftBuilds;
    for (int i = 0; i < KindCount; ++i) {
        m_active[i] = 0;
    }
}

bool ClipConcurrencyBudget::tryAcquire(Kind kind)
{
    QMutexLocker locker(&m_mutex);
    const int index = int(kind);
    if (index < 0 || index >= KindCount || m_active[index] >= m_limits[index]) {
        return false;
    }
    ++m_active[index];
    return true;
}

bool ClipConcurrencyBudget::hasCapacity(Kind kind) const
{
    QMutexLocker locker(&m_mutex);
    const int index = int(kind);
    if (index < 0 || index >= KindCount) {
        return false;
    }
    return m_active[index] < m_limits[index];
}

void ClipConcurrencyBudget::release(Kind kind)
{
    QMutexLocker locker(&m_mutex);
    const int index = int(kind);
    if (index < 0 || index >= KindCount) {
        return;
    }
    if (m_active[index] > 0) {
        --m_active[index];
    }
}

int ClipConcurrencyBudget::active(Kind kind) const
{
    QMutexLocker locker(&m_mutex);
    const int index = int(kind);
    return index >= 0 && index < KindCount ? m_active[index] : 0;
}

int ClipConcurrencyBudget::limit(Kind kind) const
{
    QMutexLocker locker(&m_mutex);
    const int index = int(kind);
    return index >= 0 && index < KindCount ? m_limits[index] : 0;
}
