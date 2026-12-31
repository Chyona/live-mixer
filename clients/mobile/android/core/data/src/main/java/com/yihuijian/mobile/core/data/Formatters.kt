package com.yihuijian.mobile.core.data

import java.util.Calendar
import java.util.Locale

fun pad2(value: Int): String = String.format(Locale.US, "%02d", value)

fun formatClock(totalSec: Int): String {
    val safe = totalSec.coerceAtLeast(0)
    return "${pad2(safe / 60)}:${pad2(safe % 60)}"
}

fun formatHms(totalSec: Int): String {
    val safe = totalSec.coerceAtLeast(0)
    return "${pad2(safe / 3600)}:${pad2((safe % 3600) / 60)}:${pad2(safe % 60)}"
}

fun formatRelative(timestamp: Long, now: Long = System.currentTimeMillis()): String {
    val minutes = ((now - timestamp).coerceAtLeast(0) / 60_000).toInt()
    if (minutes < 1) return "刚刚"
    if (minutes < 60) return "${minutes} 分钟前"
    val hours = minutes / 60
    if (hours < 24) return "${hours} 小时前"
    if (hours < 48) return "昨天"
    return "${hours / 24} 天前"
}

fun formatDateTime(timestamp: Long): String {
    val calendar = Calendar.getInstance().apply { timeInMillis = timestamp }
    return "${calendar.get(Calendar.MONTH) + 1}月${calendar.get(Calendar.DAY_OF_MONTH)}日 " +
        "${pad2(calendar.get(Calendar.HOUR_OF_DAY))}:${pad2(calendar.get(Calendar.MINUTE))}:" +
        pad2(calendar.get(Calendar.SECOND))
}

fun formatToday(): String {
    val calendar = Calendar.getInstance()
    val weekdays = listOf("周日", "周一", "周二", "周三", "周四", "周五", "周六")
    return "${calendar.get(Calendar.MONTH) + 1}月${calendar.get(Calendar.DAY_OF_MONTH)}日 " +
        weekdays[calendar.get(Calendar.DAY_OF_WEEK) - 1]
}

fun greeting(): String {
    val hour = Calendar.getInstance().get(Calendar.HOUR_OF_DAY)
    return when {
        hour < 12 -> "早上好"
        hour < 18 -> "下午好"
        else -> "晚上好"
    }
}

fun maskApiKey(key: String): String {
    if (key.length <= 10) return "${key.take(2)}••••"
    return "${key.take(6)}••••${key.takeLast(4)}"
}
