package com.yihuijian.mobile.feature.tasks

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.FormatListBulleted
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.WarningAmber
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.yihuijian.mobile.core.data.AppController
import com.yihuijian.mobile.core.data.MockData
import com.yihuijian.mobile.core.data.Route
import com.yihuijian.mobile.core.data.Tab
import com.yihuijian.mobile.core.data.TaskStatus
import com.yihuijian.mobile.core.data.TaskType
import com.yihuijian.mobile.core.data.currentStageLabel
import com.yihuijian.mobile.core.data.formatClock
import com.yihuijian.mobile.core.ui.ButtonVariant
import com.yihuijian.mobile.core.ui.ChipTone
import com.yihuijian.mobile.core.ui.EmptyState
import com.yihuijian.mobile.core.ui.LmButton
import com.yihuijian.mobile.core.ui.LmCard
import com.yihuijian.mobile.core.ui.LmChip
import com.yihuijian.mobile.core.ui.LmColors
import com.yihuijian.mobile.core.ui.LmConfirmSheet
import com.yihuijian.mobile.core.ui.LmMono
import com.yihuijian.mobile.core.ui.LmNavBar
import com.yihuijian.mobile.core.ui.LmProgressBar
import com.yihuijian.mobile.core.ui.LmStageList
import kotlinx.coroutines.delay
import kotlin.math.max
import kotlin.math.roundToInt

@Composable
fun ProgressScreen(controller: AppController, taskId: String) {
    val task = controller.state.tasks.firstOrNull { it.id == taskId }
    var cancelOpen by remember { mutableStateOf(false) }

    val done = task?.status == TaskStatus.Done
    val workId = task?.workId
    LaunchedEffect(done, workId) {
        if (done && workId != null) {
            delay(700)
            controller.replace(Route.WorkDetail(workId))
        }
    }

    if (task == null) {
        Column(Modifier.fillMaxSize()) {
            LmNavBar(title = "任务", onBack = controller::pop)
            EmptyState(
                icon = Icons.Default.FormatListBulleted,
                title = "任务不存在",
                desc = "任务可能已被取消或完成，请返回任务中心查看。",
            )
        }
        return
    }

    val running = task.status == TaskStatus.Running
    val queued = task.status == TaskStatus.Queued
    val failed = task.status == TaskStatus.Failed
    val remaining = if ((running || queued) && task.type != TaskType.Clip) {
        max(0, (MockData.taskDurationSec.getValue(task.type) * (1 - task.progress / 100f)).roundToInt())
    } else {
        -1
    }

    Column(Modifier.fillMaxSize()) {
        LmNavBar(
            title = task.type.pageTitle,
            onBack = controller::pop,
            right = {
                Box(
                    modifier = Modifier
                        .clip(RoundedCornerShape(50))
                        .clickable { controller.resetToTab(Tab.Home) }
                        .padding(horizontal = 8.dp, vertical = 10.dp),
                ) {
                    Text("后台运行", color = LmColors.Primary, fontSize = 15.sp, fontWeight = FontWeight.Medium)
                }
            },
        )

        Column(
            modifier = Modifier
                .weight(1f)
                .fillMaxWidth()
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 16.dp)
                .padding(bottom = 24.dp),
            verticalArrangement = Arrangement.spacedBy(16.dp),
        ) {
            LmCard(modifier = Modifier.fillMaxWidth()) {
                Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    Column {
                        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            LmChip(task.type.label, ChipTone.Primary)
                            Text(
                                when {
                                    queued -> "等待开始"
                                    done -> "已完成"
                                    failed -> "失败"
                                    else -> "进行中"
                                },
                                color = LmColors.Ink3,
                                fontSize = 11.sp,
                            )
                        }
                        Text(
                            task.title,
                            color = LmColors.Ink1,
                            fontSize = 16.sp,
                            lineHeight = 23.sp,
                            fontWeight = FontWeight.SemiBold,
                            modifier = Modifier.padding(top = 8.dp),
                        )
                        val subtitle = task.subtitle
                        if (subtitle != null) {
                            Text(subtitle, color = LmColors.Ink3, fontSize = 12.5.sp, modifier = Modifier.padding(top = 2.dp))
                        }
                    }

                    if (queued) {
                        Column(
                            modifier = Modifier
                                .fillMaxWidth()
                                .clip(RoundedCornerShape(12.dp))
                                .background(LmColors.Surface2.copy(alpha = 0.7f))
                                .padding(horizontal = 14.dp, vertical = 12.dp),
                        ) {
                            Text("排队中 · 第 ${controller.queuePosition(task.id)} 位", color = LmColors.Ink1, fontSize = 15.sp, fontWeight = FontWeight.Medium)
                            Text(
                                "当前有任务正在运行，空闲后自动开始。",
                                color = LmColors.Ink3,
                                fontSize = 12.5.sp,
                                lineHeight = 18.sp,
                                modifier = Modifier.padding(top = 4.dp),
                            )
                        }
                    } else {
                        Row(
                            modifier = Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.SpaceBetween,
                            verticalAlignment = Alignment.Bottom,
                        ) {
                            Column(Modifier.weight(1f)) {
                                Row(verticalAlignment = Alignment.Bottom) {
                                    Text(
                                        "${task.progress.roundToInt()}",
                                        color = when {
                                            done -> LmColors.Success
                                            failed -> LmColors.Danger
                                            else -> LmColors.Ink1
                                        },
                                        fontSize = 34.sp,
                                        lineHeight = 38.sp,
                                        fontWeight = FontWeight.SemiBold,
                                        fontFamily = LmMono,
                                    )
                                    Text("%", color = LmColors.Ink3, fontSize = 16.sp, modifier = Modifier.padding(start = 2.dp, bottom = 5.dp))
                                }
                                Text(
                                    when {
                                        done -> "任务已完成"
                                        failed -> "任务失败"
                                        else -> task.currentStageLabel()
                                    },
                                    color = LmColors.Ink2,
                                    fontSize = 12.5.sp,
                                    modifier = Modifier.padding(top = 4.dp),
                                )
                            }
                            Column(horizontalAlignment = Alignment.End, modifier = Modifier.padding(bottom = 4.dp)) {
                                Text("已用 ${formatClock(task.elapsed.toInt())}", color = LmColors.Ink3, fontSize = 11.sp, lineHeight = 16.sp, fontFamily = LmMono)
                                if (running && remaining >= 0) {
                                    Text("预计剩余约 ${formatClock(remaining)}", color = LmColors.Ink3, fontSize = 11.sp, lineHeight = 16.sp, fontFamily = LmMono)
                                }
                            }
                        }
                        LmProgressBar(
                            value = task.progress,
                            tone = if (done) LmColors.Success else if (failed) LmColors.Danger else LmColors.Primary,
                        )
                        if (running) {
                            Text(
                                "进度为估算，实际以服务返回为准；可点击右上角「后台运行」。",
                                color = LmColors.Ink3,
                                fontSize = 11.sp,
                            )
                        }
                    }

                    val failReason = task.failReason
                    if (failed && failReason != null) {
                        Row(
                            modifier = Modifier
                                .fillMaxWidth()
                                .clip(RoundedCornerShape(12.dp))
                                .background(LmColors.DangerSoft)
                                .border(1.dp, LmColors.Danger.copy(alpha = 0.3f), RoundedCornerShape(12.dp))
                                .padding(horizontal = 14.dp, vertical = 12.dp),
                            horizontalArrangement = Arrangement.spacedBy(10.dp),
                        ) {
                            Icon(Icons.Default.WarningAmber, contentDescription = null, tint = LmColors.Danger, modifier = Modifier.padding(top = 2.dp).size(18.dp))
                            Text(failReason, color = LmColors.Ink2, fontSize = 12.5.sp, lineHeight = 19.sp)
                        }
                    }
                }
            }

            LmCard(modifier = Modifier.fillMaxWidth()) {
                LmStageList(task)
            }

            if (running || queued) {
                LmButton("取消任务", { cancelOpen = true }, Modifier.fillMaxWidth(), variant = ButtonVariant.Danger)
            }
            if (failed) {
                LmButton(
                    text = "重试",
                    onClick = { controller.retryTask(task.id) },
                    modifier = Modifier.fillMaxWidth(),
                    icon = Icons.Default.Refresh,
                )
            }
            if (done) {
                LmButton(
                    text = "查看成片",
                    onClick = { task.workId?.let { controller.replace(Route.WorkDetail(it)) } },
                    modifier = Modifier.fillMaxWidth(),
                    enabled = task.workId != null,
                )
            }
        }
    }

    LmConfirmSheet(
        open = cancelOpen,
        title = "取消任务？",
        description = "已生成的部分将被丢弃，源文件不受影响。",
        confirmLabel = "取消任务",
        danger = true,
        onConfirm = {
            controller.cancelTask(task.id)
            controller.pop()
        },
        onClose = { cancelOpen = false },
    )
}
