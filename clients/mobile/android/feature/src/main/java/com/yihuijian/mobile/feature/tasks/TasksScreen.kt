package com.yihuijian.mobile.feature.tasks

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.AccessTime
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.FormatListBulleted
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.WarningAmber
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.yihuijian.mobile.core.data.AppController
import com.yihuijian.mobile.core.data.Route
import com.yihuijian.mobile.core.data.Tab
import com.yihuijian.mobile.core.data.Task
import com.yihuijian.mobile.core.data.TaskStatus
import com.yihuijian.mobile.core.data.TaskType
import com.yihuijian.mobile.core.data.currentStageLabel
import com.yihuijian.mobile.core.data.formatClock
import com.yihuijian.mobile.core.data.formatRelative
import com.yihuijian.mobile.core.data.isActive
import com.yihuijian.mobile.core.ui.ButtonSize
import com.yihuijian.mobile.core.ui.ButtonVariant
import com.yihuijian.mobile.core.ui.ChipTone
import com.yihuijian.mobile.core.ui.EmptyState
import com.yihuijian.mobile.core.ui.LmButton
import com.yihuijian.mobile.core.ui.LmCard
import com.yihuijian.mobile.core.ui.LmChip
import com.yihuijian.mobile.core.ui.LmColors
import com.yihuijian.mobile.core.ui.LmConfirmSheet
import com.yihuijian.mobile.core.ui.LmMono
import com.yihuijian.mobile.core.ui.LmProgressBar
import com.yihuijian.mobile.core.ui.LmSegmented
import com.yihuijian.mobile.core.ui.PageTitle
import kotlin.math.roundToInt

private fun typeTone(type: TaskType): ChipTone = when (type) {
    TaskType.Clip -> ChipTone.Primary
    TaskType.Oral -> ChipTone.Success
    TaskType.Digital -> ChipTone.Ai
    TaskType.Mixcut -> ChipTone.Primary
}

@Composable
fun TasksScreen(controller: AppController) {
    val state = controller.state
    var historyFilter by remember { mutableStateOf(false) }
    var cancelTarget by remember { mutableStateOf<Task?>(null) }

    val active = state.tasks
        .filter { it.isActive() }
        .sortedWith(compareBy<Task> { if (it.status == TaskStatus.Running) 0 else 1 }.thenBy { it.createdAt })
    val history = state.tasks
        .filter { it.status == TaskStatus.Done || it.status == TaskStatus.Failed }
        .sortedByDescending { it.createdAt }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState())
            .padding(bottom = 24.dp),
    ) {
        PageTitle(eyebrow = "运行中与历史任务", title = "任务")
        Column(
            modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp),
            verticalArrangement = Arrangement.spacedBy(16.dp),
        ) {
            LmSegmented(
                options = listOf(false to "进行中 (${active.size})", true to "已完成 (${history.size})"),
                value = historyFilter,
                onChange = { historyFilter = it },
            )

            if (!historyFilter) {
                if (active.isEmpty()) {
                    EmptyState(
                        icon = Icons.Default.FormatListBulleted,
                        title = "没有进行中的任务",
                        desc = "去首页开始一次创作，任务进度会在这里实时显示。",
                        action = {
                            LmButton("去首页", { controller.switchTab(Tab.Home) }, size = ButtonSize.Md)
                        },
                    )
                } else {
                    Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                        active.forEach { task ->
                            ActiveTaskCard(
                                task = task,
                                queuePosition = controller.queuePosition(task.id),
                                onOpen = { controller.push(Route.Progress(task.id)) },
                                onCancel = { cancelTarget = task },
                            )
                        }
                    }
                }
            } else if (history.isEmpty()) {
                EmptyState(
                    icon = Icons.Default.AccessTime,
                    title = "还没有已完成的任务",
                    desc = "完成的任务会保留在这里。",
                )
            } else {
                Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    history.forEach { task ->
                        HistoryTaskCard(
                            task = task,
                            onOpenWork = { workId -> controller.push(Route.WorkDetail(workId)) },
                            onRetry = {
                                controller.retryTask(task.id)
                                controller.push(Route.Progress(task.id))
                            },
                        )
                    }
                }
            }
        }
    }

    val target = cancelTarget
    LmConfirmSheet(
        open = target != null,
        title = if (target?.status == TaskStatus.Queued) "取消排队？" else "取消任务？",
        description = if (target?.status == TaskStatus.Queued) {
            "取消后将移除排队位次，之后可以重新发起任务。"
        } else {
            "已生成的部分将被丢弃，源文件不受影响。"
        },
        confirmLabel = if (target?.status == TaskStatus.Queued) "取消排队" else "取消任务",
        danger = true,
        onConfirm = {
            target?.let { controller.cancelTask(it.id) }
        },
        onClose = { cancelTarget = null },
    )
}

@Composable
private fun ActiveTaskCard(task: Task, queuePosition: Int, onOpen: () -> Unit, onCancel: () -> Unit) {
    val running = task.status == TaskStatus.Running
    LmCard(modifier = Modifier.fillMaxWidth()) {
        Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
            Column {
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    LmChip(task.type.label, typeTone(task.type))
                    Text(formatRelative(task.createdAt), color = LmColors.Ink3, fontSize = 11.sp)
                }
                Text(
                    task.title,
                    color = LmColors.Ink1,
                    fontSize = 15.sp,
                    lineHeight = 21.sp,
                    fontWeight = FontWeight.Medium,
                    modifier = Modifier.padding(top = 6.dp),
                )
                val subtitle = task.subtitle
                if (subtitle != null) {
                    Text(subtitle, color = LmColors.Ink3, fontSize = 12.sp, modifier = Modifier.padding(top = 2.dp))
                }
            }

            if (running) {
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                        Text(task.currentStageLabel(), color = LmColors.Ink2, fontSize = 12.sp)
                        Text("${task.progress.roundToInt()}%", color = LmColors.Ink1, fontSize = 12.sp, fontFamily = LmMono)
                    }
                    LmProgressBar(task.progress)
                    Text("已用 ${formatClock(task.elapsed.toInt())}", color = LmColors.Ink3, fontSize = 11.sp, fontFamily = LmMono)
                }
            } else {
                Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .clip(RoundedCornerShape(12.dp))
                        .background(LmColors.Surface2.copy(alpha = 0.7f))
                        .padding(horizontal = 12.dp, vertical = 10.dp),
                ) {
                    Text("排队中 · 第 $queuePosition 位", color = LmColors.Ink1, fontSize = 13.sp, fontWeight = FontWeight.Medium)
                    Text(
                        "当前有任务正在运行，空闲后自动开始",
                        color = LmColors.Ink3,
                        fontSize = 12.sp,
                        modifier = Modifier.padding(top = 2.dp),
                    )
                }
            }

            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                LmButton(
                    text = if (running) "查看进度" else "查看排队",
                    onClick = onOpen,
                    modifier = Modifier.weight(1f),
                    size = ButtonSize.Md,
                )
                LmButton(
                    text = if (running) "取消" else "取消排队",
                    onClick = onCancel,
                    variant = ButtonVariant.Danger,
                    size = ButtonSize.Md,
                )
            }
        }
    }
}

@Composable
private fun HistoryTaskCard(task: Task, onOpenWork: (String) -> Unit, onRetry: () -> Unit) {
    val done = task.status == TaskStatus.Done
    LmCard(modifier = Modifier.fillMaxWidth()) {
        Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
            Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                Box(
                    modifier = Modifier
                        .padding(top = 2.dp)
                        .size(28.dp)
                        .clip(CircleShape)
                        .background(if (done) LmColors.SuccessSoft else LmColors.DangerSoft),
                    contentAlignment = Alignment.Center,
                ) {
                    Icon(
                        if (done) Icons.Default.Check else Icons.Default.WarningAmber,
                        contentDescription = null,
                        tint = if (done) LmColors.Success else LmColors.Danger,
                        modifier = Modifier.size(15.dp),
                    )
                }
                Column(Modifier.weight(1f)) {
                    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
                        Text(
                            "${if (done) "已完成" else "失败"} · ${formatRelative(task.createdAt)}",
                            color = LmColors.Ink3,
                            fontSize = 11.sp,
                        )
                        LmChip(task.type.label, typeTone(task.type))
                    }
                    Text(
                        task.title,
                        color = LmColors.Ink1,
                        fontSize = 15.sp,
                        lineHeight = 21.sp,
                        fontWeight = FontWeight.Medium,
                        modifier = Modifier.padding(top = 4.dp),
                    )
                    val subtitle = task.subtitle
                    if (subtitle != null) {
                        Text(subtitle, color = LmColors.Ink3, fontSize = 12.sp, modifier = Modifier.padding(top = 2.dp))
                    }
                    if (done) {
                        Text(
                            if (task.type == TaskType.Clip) "已生成 ${task.resultCount ?: 1} 条成片" else "成片已生成并保存到作品库",
                            color = LmColors.Success,
                            fontSize = 12.sp,
                            modifier = Modifier.padding(top = 6.dp),
                        )
                    } else {
                        val failReason = task.failReason
                        if (failReason != null) Text(
                            failReason,
                            color = LmColors.Danger,
                            fontSize = 12.sp,
                            lineHeight = 18.sp,
                            modifier = Modifier.padding(top = 6.dp),
                        )
                    }
                }
            }

            val workId = task.workId
            if (done && workId != null) {
                LmButton(
                    text = "查看成片",
                    onClick = { onOpenWork(workId) },
                    modifier = Modifier.fillMaxWidth(),
                    variant = ButtonVariant.Secondary,
                    size = ButtonSize.Md,
                )
            }
            if (!done) {
                LmButton(
                    text = "重试",
                    onClick = onRetry,
                    modifier = Modifier.fillMaxWidth(),
                    variant = ButtonVariant.Secondary,
                    size = ButtonSize.Md,
                    icon = Icons.Default.Refresh,
                )
            }
        }
    }
}
