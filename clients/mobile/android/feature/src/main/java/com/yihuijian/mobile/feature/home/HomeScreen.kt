package com.yihuijian.mobile.feature.home

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.ContentCut
import androidx.compose.material.icons.filled.Face
import androidx.compose.material.icons.filled.KeyboardArrowRight
import androidx.compose.material.icons.filled.Mic
import androidx.compose.material.icons.filled.Notifications
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Videocam
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.yihuijian.mobile.core.data.AppController
import com.yihuijian.mobile.core.data.MockData
import com.yihuijian.mobile.core.data.Route
import com.yihuijian.mobile.core.data.Task
import com.yihuijian.mobile.core.data.TaskStatus
import com.yihuijian.mobile.core.data.currentStageLabel
import com.yihuijian.mobile.core.data.formatClock
import com.yihuijian.mobile.core.data.formatRelative
import com.yihuijian.mobile.core.data.formatToday
import com.yihuijian.mobile.core.data.greeting
import com.yihuijian.mobile.core.data.isActive
import com.yihuijian.mobile.core.ui.ButtonVariant
import com.yihuijian.mobile.core.ui.ChipTone
import com.yihuijian.mobile.core.ui.LmCard
import com.yihuijian.mobile.core.ui.LmChip
import com.yihuijian.mobile.core.ui.LmColors
import com.yihuijian.mobile.core.ui.LmCoverGradient
import com.yihuijian.mobile.core.ui.LmIconButton
import com.yihuijian.mobile.core.ui.LmMono
import com.yihuijian.mobile.core.ui.LmProgressBar
import com.yihuijian.mobile.core.ui.PageTitle
import com.yihuijian.mobile.core.ui.SectionHeader
import kotlin.math.roundToInt

private data class QuickAction(
    val label: String,
    val desc: String,
    val icon: ImageVector,
    val background: Color,
    val tint: Color,
    val route: Route,
)

private val QUICK_ACTIONS = listOf(
    QuickAction("直播切片", "录制直播 · 一键成片", Icons.Default.Videocam, LmColors.PrimarySoft, LmColors.Primary, Route.SourceLibrary),
    QuickAction("智能口播", "真人口播一键包装", Icons.Default.Mic, LmColors.SuccessSoft, LmColors.Success, Route.Oral),
    QuickAction("数字人口播", "正脸视频生成口播", Icons.Default.Face, LmColors.AiSoft, LmColors.Ai, Route.Digital),
    QuickAction("智能混剪", "多素材自动混剪", Icons.Default.ContentCut, LmColors.PrimarySoft, LmColors.Primary, Route.Mixcut),
)

@Composable
fun HomeScreen(controller: AppController) {
    val state = controller.state
    val activeTasks = state.tasks
        .filter { it.isActive() }
        .sortedWith(compareBy<Task> { if (it.status == TaskStatus.Running) 0 else 1 }.thenBy { it.createdAt })
    val running = activeTasks.firstOrNull()
    val queuedCount = activeTasks.count { it.status == TaskStatus.Queued }
    val now = System.currentTimeMillis()
    val todayWorks = state.works.filter { now - it.createdAt < 24 * 60 * 60 * 1000L }
    val recentWorks = state.works.take(4)

    Column(
        modifier = Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState())
            .padding(bottom = 24.dp),
    ) {
        PageTitle(
            eyebrow = formatToday(),
            title = greeting(),
            right = {
                Box {
                    LmIconButton(
                        icon = Icons.Default.Notifications,
                        contentDescription = "通知",
                        onClick = { controller.showToast("暂无新通知") },
                        tint = LmColors.Ink1,
                    )
                    Box(
                        Modifier
                            .align(Alignment.TopEnd)
                            .padding(top = 10.dp, end = 12.dp)
                            .size(6.dp)
                            .clip(CircleShape)
                            .background(LmColors.Danger),
                    )
                }
            },
        )

        Column(
            modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp),
            verticalArrangement = Arrangement.spacedBy(20.dp),
        ) {
            WorkspaceStatus(activeCount = activeTasks.size, todayCount = todayWorks.size)

            if (running != null) {
                RunningTaskCard(
                    task = running,
                    queuedCount = queuedCount,
                    onClick = { controller.push(Route.Progress(running.id)) },
                )
            } else {
                LmCard {
                    Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                        Text("当前没有运行中的任务", color = LmColors.Ink1, fontSize = 15.sp, fontWeight = FontWeight.Medium)
                        Text(
                            "上传直播回放或口播视频，开始一次创作；任务进度会在这里实时同步。",
                            color = LmColors.Ink3,
                            fontSize = 12.5.sp,
                            lineHeight = 18.sp,
                        )
                    }
                }
            }

            Column {
                SectionHeader(
                    title = "快捷开始",
                    action = {
                        Text(
                            "全部创作 ›",
                            color = LmColors.Ink3,
                            fontSize = 13.sp,
                            modifier = Modifier.clickable { controller.push(Route.Create) },
                        )
                    },
                )
                Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    QUICK_ACTIONS.chunked(2).forEach { row ->
                        Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                            row.forEach { action ->
                                QuickActionCard(action, Modifier.weight(1f)) { controller.push(action.route) }
                            }
                        }
                    }
                }
            }

            if (recentWorks.isNotEmpty()) {
                Column {
                    SectionHeader(
                        title = "最近成片",
                        action = {
                            Text(
                                "全部 ›",
                                color = LmColors.Ink3,
                                fontSize = 13.sp,
                                modifier = Modifier.clickable { controller.switchTab(com.yihuijian.mobile.core.data.Tab.Works) },
                            )
                        },
                    )
                    Row(
                        modifier = Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()),
                        horizontalArrangement = Arrangement.spacedBy(12.dp),
                    ) {
                        recentWorks.forEach { work ->
                            Column(
                                modifier = Modifier.width(112.dp).clickable { controller.push(Route.WorkDetail(work.id)) },
                            ) {
                                LmCoverGradient(
                                    index = work.cover,
                                    modifier = Modifier.fillMaxWidth().aspectRatio(9f / 16f).clip(RoundedCornerShape(12.dp))
                                        .border(1.dp, LmColors.Line, RoundedCornerShape(12.dp)),
                                ) {
                                    Box(
                                        Modifier.align(Alignment.Center).size(36.dp).clip(CircleShape)
                                            .background(Color.Black.copy(alpha = 0.35f)),
                                        contentAlignment = Alignment.Center,
                                    ) {
                                        Icon(Icons.Default.PlayArrow, contentDescription = null, tint = Color.White, modifier = Modifier.size(16.dp))
                                    }
                                    Text(
                                        formatClock(work.durationSec),
                                        color = LmColors.Ink1,
                                        fontSize = 10.sp,
                                        fontFamily = LmMono,
                                        modifier = Modifier
                                            .align(Alignment.BottomEnd)
                                            .padding(6.dp)
                                            .clip(RoundedCornerShape(4.dp))
                                            .background(Color.Black.copy(alpha = 0.5f))
                                            .padding(horizontal = 4.dp, vertical = 2.dp),
                                    )
                                }
                                Text(
                                    work.title,
                                    color = LmColors.Ink1,
                                    fontSize = 13.sp,
                                    fontWeight = FontWeight.Medium,
                                    maxLines = 1,
                                    overflow = TextOverflow.Ellipsis,
                                    modifier = Modifier.padding(top = 6.dp),
                                )
                                Text(
                                    "${work.kind.label} · ${formatRelative(work.createdAt)}",
                                    color = LmColors.Ink3,
                                    fontSize = 11.sp,
                                    modifier = Modifier.padding(top = 2.dp),
                                )
                            }
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun WorkspaceStatus(activeCount: Int, todayCount: Int) {
    val shape = RoundedCornerShape(16.dp)
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .clip(shape)
            .background(Brush.linearGradient(listOf(Color(0xFF1D2748), Color(0xFF121826))))
            .border(1.dp, LmColors.Line, shape)
            .padding(16.dp),
    ) {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Box(Modifier.size(8.dp).clip(CircleShape).background(LmColors.Success))
            Text("服务已连接 · API 密钥已配置", color = LmColors.Ink2, fontSize = 13.sp, maxLines = 1, overflow = TextOverflow.Ellipsis)
        }
        Row(Modifier.padding(top = 14.dp), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            StatColumn(activeCount, "运行中任务", Modifier.weight(1f))
            StatColumn(todayCount, "今日成片", Modifier.weight(1f))
        }
    }
}

@Composable
private fun StatColumn(value: Int, label: String, modifier: Modifier = Modifier) {
    Column(modifier) {
        Text("$value", color = LmColors.Ink1, fontSize = 24.sp, lineHeight = 28.sp, fontWeight = FontWeight.SemiBold, fontFamily = LmMono)
        Text(label, color = LmColors.Ink3, fontSize = 12.sp, modifier = Modifier.padding(top = 4.dp))
    }
}

@Composable
private fun RunningTaskCard(task: Task, queuedCount: Int, onClick: () -> Unit) {
    LmCard(
        modifier = Modifier.fillMaxWidth().clickable(onClick = onClick),
    ) {
        Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                LmChip(task.type.label, ChipTone.Primary)
                Text(
                    task.title,
                    color = LmColors.Ink1,
                    fontSize = 15.sp,
                    fontWeight = FontWeight.SemiBold,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.weight(1f),
                )
                Icon(Icons.Default.KeyboardArrowRight, contentDescription = null, tint = LmColors.Ink3, modifier = Modifier.size(18.dp))
            }
            if (task.status == TaskStatus.Running) {
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                    Text(task.currentStageLabel(), color = LmColors.Ink2, fontSize = 12.sp)
                    Text("${task.progress.roundToInt()}%", color = LmColors.Ink1, fontSize = 12.sp, fontFamily = LmMono)
                }
                LmProgressBar(task.progress)
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                    Text("已用 ${formatClock(task.elapsed.toInt())}", color = LmColors.Ink3, fontSize = 11.sp, fontFamily = LmMono)
                    Text(
                        if (queuedCount > 0) "另有 $queuedCount 个任务排队" else "点击查看详细进度",
                        color = LmColors.Ink3,
                        fontSize = 11.sp,
                    )
                }
            } else {
                Text(
                    "排队中 · 第 1 位 · 当前有任务正在运行，空闲后自动开始",
                    color = LmColors.Ink2,
                    fontSize = 13.sp,
                )
            }
        }
    }
}

@Composable
private fun QuickActionCard(action: QuickAction, modifier: Modifier = Modifier, onClick: () -> Unit) {
    LmCard(
        modifier = modifier.clickable(onClick = onClick),
        padding = androidx.compose.foundation.layout.PaddingValues(14.dp),
    ) {
        Box(
            modifier = Modifier
                .size(40.dp)
                .clip(RoundedCornerShape(12.dp))
                .background(action.background),
            contentAlignment = Alignment.Center,
        ) {
            Icon(action.icon, contentDescription = null, tint = action.tint, modifier = Modifier.size(20.dp))
        }
        Text(action.label, color = LmColors.Ink1, fontSize = 15.sp, fontWeight = FontWeight.SemiBold, modifier = Modifier.padding(top = 10.dp))
        Text(action.desc, color = LmColors.Ink3, fontSize = 12.sp, modifier = Modifier.padding(top = 2.dp), maxLines = 1)
    }
}
