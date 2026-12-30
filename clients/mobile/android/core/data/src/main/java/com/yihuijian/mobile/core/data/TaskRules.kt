package com.yihuijian.mobile.core.data

fun Task.currentStageIndex(): Int {
    if (status == TaskStatus.Done) return stages.size
    val index = thresholds.indexOfFirst { progress < it }
    return if (index < 0) 0 else index
}

fun Task.currentStageLabel(): String {
    val index = currentStageIndex().coerceAtMost(stages.lastIndex)
    return stages.getOrNull(index)?.label.orEmpty()
}

fun Task.isActive(): Boolean = status == TaskStatus.Running || status == TaskStatus.Queued
