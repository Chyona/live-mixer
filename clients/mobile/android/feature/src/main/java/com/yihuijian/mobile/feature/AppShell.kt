package com.yihuijian.mobile.feature

import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.togetherWith
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.defaultMinSize
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.FormatListBulleted
import androidx.compose.material.icons.filled.Home
import androidx.compose.material.icons.filled.Person
import androidx.compose.material.icons.filled.SmartDisplay
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.yihuijian.mobile.core.data.AppController
import com.yihuijian.mobile.core.data.Route
import com.yihuijian.mobile.core.data.Tab
import com.yihuijian.mobile.core.data.Task
import com.yihuijian.mobile.core.data.TaskStatus
import com.yihuijian.mobile.core.data.currentStageLabel
import com.yihuijian.mobile.core.data.formatClock
import com.yihuijian.mobile.core.data.isActive
import com.yihuijian.mobile.core.ui.LmColors
import com.yihuijian.mobile.core.ui.LmHorizontalDivider
import com.yihuijian.mobile.core.ui.LmMono
import com.yihuijian.mobile.core.ui.LmToastViewport
import com.yihuijian.mobile.core.ui.LocalToastHost
import com.yihuijian.mobile.core.ui.ToastHostState
import com.yihuijian.mobile.feature.exports.WorkDetailScreen
import com.yihuijian.mobile.feature.home.HomeScreen
import com.yihuijian.mobile.feature.materials.SourceLibraryScreen
import com.yihuijian.mobile.feature.projects.WorksScreen
import com.yihuijian.mobile.feature.settings.ApiKeyScreen
import com.yihuijian.mobile.feature.settings.ProfileScreen
import com.yihuijian.mobile.feature.studio.CreateScreen
import com.yihuijian.mobile.feature.studio.DigitalScreen
import com.yihuijian.mobile.feature.studio.MixcutScreen
import com.yihuijian.mobile.feature.studio.OralScreen
import com.yihuijian.mobile.feature.tasks.ProgressScreen
import com.yihuijian.mobile.feature.tasks.TasksScreen
import kotlin.math.roundToInt

@Composable
fun YihuijianApp(controller: AppController) {
    val state = controller.state
    val route = state.stack.lastOrNull()

    BackHandler(enabled = state.apiKey != null && state.stack.isNotEmpty()) {
        controller.pop()
    }

    CompositionLocalProvider(
        LocalToastHost provides ToastHostState(state.toast, controller::dismissToast),
    ) {
    Box(Modifier.fillMaxSize().background(LmColors.Window)) {
        Column(Modifier.fillMaxSize().statusBarsPadding()) {
            Box(
                modifier = Modifier
                    .weight(1f)
                    .fillMaxWidth()
                    .then(
                        if (state.apiKey == null || route != null) Modifier.navigationBarsPadding() else Modifier,
                    ),
            ) {
                if (state.apiKey == null) {
                    ApiKeyScreen(controller)
                } else {
                    AnimatedContent(
                        targetState = route ?: state.tab,
                        transitionSpec = {
                            (
                                fadeIn(tween(220)) + slideInVertically(tween(220)) { it / 120 }
                                ).togetherWith(fadeOut(tween(90)))
                        },
                        label = "screen",
                    ) { target ->
                        Box(Modifier.fillMaxSize()) {
                            when (target) {
                                Route.SourceLibrary -> SourceLibraryScreen(controller)
                                Route.Create -> CreateScreen(controller)
                                Route.Oral -> OralScreen(controller)
                                Route.Digital -> DigitalScreen(controller)
                                Route.Mixcut -> MixcutScreen(controller)
                                is Route.Progress -> ProgressScreen(controller, target.taskId)
                                is Route.WorkDetail -> WorkDetailScreen(controller, target.workId)
                                Tab.Home -> HomeScreen(controller)
                                Tab.Works -> WorksScreen(controller)
                                Tab.Tasks -> TasksScreen(controller)
                                Tab.Profile -> ProfileScreen(controller)
                                else -> Unit
                            }
                        }
                    }
                    if (route == null) {
                        MiniStatusPill(controller, Modifier.align(Alignment.BottomCenter))
                    }
                }
            }
            if (state.apiKey != null && route == null) {
                TabBar(controller)
            }
        }
        LmToastViewport(toast = state.toast, onDismiss = controller::dismissToast)
    }
    }
}

@Composable
private fun TabBar(controller: AppController) {
    val state = controller.state
    val activeCount = state.tasks.count { it.isActive() }
    val tabs = listOf(
        Triple(Tab.Home, "首页", Icons.Default.Home),
        Triple(Tab.Works, "成片", Icons.Default.SmartDisplay),
        Triple(Tab.Tasks, "任务", Icons.Default.FormatListBulleted),
        Triple(Tab.Profile, "我的", Icons.Default.Person),
    )
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .background(LmColors.Window.copy(alpha = 0.95f))
            .navigationBarsPadding(),
    ) {
        LmHorizontalDivider()
        Row(Modifier.fillMaxWidth().height(54.dp)) {
            tabs.forEach { (tab, label, icon) ->
                val active = state.tab == tab
                Column(
                    modifier = Modifier.weight(1f).fillMaxSize().clickable { controller.switchTab(tab) },
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.Center,
                ) {
                    Box {
                        TabIcon(icon, label, active)
                        if (tab == Tab.Tasks && activeCount > 0) {
                            Box(
                                modifier = Modifier
                                    .align(Alignment.TopEnd)
                                    .offset(x = 8.dp, y = (-4).dp)
                                    .defaultMinSize(minWidth = 16.dp, minHeight = 16.dp)
                                    .clip(CircleShape)
                                    .background(LmColors.Danger)
                                    .padding(horizontal = 4.dp),
                                contentAlignment = Alignment.Center,
                            ) {
                                Text("$activeCount", color = Color.White, fontSize = 10.sp, lineHeight = 16.sp, fontFamily = LmMono)
                            }
                        }
                    }
                    Text(
                        label,
                        color = if (active) LmColors.Primary else LmColors.Ink3,
                        fontSize = 10.5.sp,
                        lineHeight = 14.sp,
                        fontWeight = if (active) FontWeight.Medium else FontWeight.Normal,
                    )
                }
            }
        }
    }
}

@Composable
private fun TabIcon(icon: ImageVector, label: String, active: Boolean) {
    Icon(
        icon,
        contentDescription = label,
        tint = if (active) LmColors.Primary else LmColors.Ink3,
        modifier = Modifier.size(24.dp),
    )
}

@Composable
private fun MiniStatusPill(controller: AppController, modifier: Modifier = Modifier) {
    val active = controller.state.tasks
        .filter { it.isActive() }
        .sortedWith(compareBy<Task> { if (it.status == TaskStatus.Running) 0 else 1 }.thenBy { it.createdAt })
    val task = active.firstOrNull() ?: return
    val label = if (task.status == TaskStatus.Queued) {
        "排队中 · 第 1 位"
    } else {
        "${task.currentStageLabel()} ${task.progress.roundToInt()}% · ${formatClock(task.elapsed.toInt())}"
    }
    val shape = CircleShape
    Row(
        modifier = modifier
            .padding(bottom = 8.dp, start = 16.dp, end = 16.dp)
            .height(36.dp)
            .clip(shape)
            .background(LmColors.Surface2.copy(alpha = 0.95f))
            .clickable { controller.push(Route.Progress(task.id)) }
            .padding(horizontal = 14.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        Box(Modifier.size(6.dp).clip(CircleShape).background(LmColors.Primary))
        Text(label, color = LmColors.Ink1, fontSize = 12.sp, fontFamily = LmMono)
        if (active.size > 1) {
            Text("+${active.size - 1}", color = LmColors.Ink3, fontSize = 12.sp)
        }
    }
}
