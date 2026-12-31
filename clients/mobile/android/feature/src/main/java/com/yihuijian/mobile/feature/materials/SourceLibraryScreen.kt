package com.yihuijian.mobile.feature.materials

import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.filled.AutoAwesome
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material.icons.filled.Movie
import androidx.compose.material.icons.filled.Remove
import androidx.compose.material.icons.filled.UploadFile
import androidx.compose.material.icons.filled.Videocam
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.yihuijian.mobile.core.data.AppController
import com.yihuijian.mobile.core.data.MockData
import com.yihuijian.mobile.core.data.ModelCatalog
import com.yihuijian.mobile.core.data.OutputSpec
import com.yihuijian.mobile.core.data.Route
import com.yihuijian.mobile.core.data.Source
import com.yihuijian.mobile.core.data.SourceKind
import com.yihuijian.mobile.core.data.SourceStatus
import com.yihuijian.mobile.core.data.Task
import com.yihuijian.mobile.core.data.TaskStatus
import com.yihuijian.mobile.core.data.currentStageLabel
import com.yihuijian.mobile.core.data.formatHms
import com.yihuijian.mobile.core.data.formatRelative
import com.yihuijian.mobile.core.data.isActive
import com.yihuijian.mobile.core.ui.ButtonSize
import com.yihuijian.mobile.core.ui.ButtonVariant
import com.yihuijian.mobile.core.ui.ChipTone
import com.yihuijian.mobile.core.ui.EmptyState
import com.yihuijian.mobile.core.ui.LmBottomSheet
import com.yihuijian.mobile.core.ui.LmButton
import com.yihuijian.mobile.core.ui.LmCard
import com.yihuijian.mobile.core.ui.LmChip
import com.yihuijian.mobile.core.ui.LmColors
import com.yihuijian.mobile.core.ui.LmConfirmSheet
import com.yihuijian.mobile.core.ui.LmCoverGradient
import com.yihuijian.mobile.core.ui.LmFilterChip
import com.yihuijian.mobile.core.ui.LmMono
import com.yihuijian.mobile.core.ui.LmNavBar
import com.yihuijian.mobile.core.ui.LmProgressBar
import com.yihuijian.mobile.core.ui.LmSegmented
import com.yihuijian.mobile.core.ui.LmTextField
import com.yihuijian.mobile.core.ui.dashedBorder
import kotlin.math.ceil
import kotlin.math.floor
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

private enum class SourceFilter { All, Ready, Recording }

private val PLATFORM_HOSTS = Regex(
    "(live\\.douyin\\.com|v\\.douyin\\.com|channels\\.weixin\\.qq\\.com|live\\.kuaishou\\.com|v\\.kuaishou\\.com|live\\.bilibili\\.com|b23\\.tv)",
    RegexOption.IGNORE_CASE,
)

private fun isSupportedLink(value: String): Boolean {
    val text = value.trim()
    if (text.isEmpty()) return false
    if (Regex("^\\d{4,}$").matches(text)) return true
    if (Regex("^(rtmp|rtsp)://", RegexOption.IGNORE_CASE).containsMatchIn(text)) return true
    if (!Regex("^https?://", RegexOption.IGNORE_CASE).containsMatchIn(text)) return false
    if (PLATFORM_HOSTS.containsMatchIn(text)) return true
    return Regex("\\.(m3u8|mp4|flv|ts)(\\?|#|$)", RegexOption.IGNORE_CASE).containsMatchIn(text)
}

private fun linkTitle(value: String): String =
    value.trim().replace(Regex("^https?://", RegexOption.IGNORE_CASE), "").take(32)

@Composable
fun SourceLibraryScreen(controller: AppController) {
    val state = controller.state
    var filter by remember { mutableStateOf(SourceFilter.All) }
    var addOpen by remember { mutableStateOf(false) }
    var startSource by remember { mutableStateOf<Source?>(null) }
    var deleteTarget by remember { mutableStateOf<Source?>(null) }
    val localPicker = rememberLauncherForActivityResult(ActivityResultContracts.OpenMultipleDocuments()) { uris ->
        if (uris.isNotEmpty()) controller.addLocalSources(uris)
    }

    val readyCount = state.sources.count { it.status == SourceStatus.Ready }
    val filtered = state.sources.filter {
        when (filter) {
            SourceFilter.All -> true
            SourceFilter.Ready -> it.status == SourceStatus.Ready
            SourceFilter.Recording -> it.status != SourceStatus.Ready
        }
    }

    Column(Modifier.fillMaxSize()) {
        LmNavBar(
            title = "直播切片",
            onBack = controller::pop,
            right = {
                Row(
                    modifier = Modifier.height(40.dp).clip(CircleShape).clickable { addOpen = true }.padding(horizontal = 8.dp),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(4.dp),
                ) {
                    Icon(Icons.Default.Add, contentDescription = null, tint = LmColors.Primary, modifier = Modifier.size(18.dp))
                    Text("添加", color = LmColors.Primary, fontSize = 15.sp, fontWeight = FontWeight.Medium)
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
        ) {
            Text(
                "源视频 ${state.sources.size} 个 · 已就绪 $readyCount 个",
                color = LmColors.Ink3,
                fontSize = 13.sp,
                modifier = Modifier.padding(top = 4.dp, bottom = 12.dp),
            )

            Row(
                modifier = Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(bottom = 16.dp),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                LmFilterChip("全部", filter == SourceFilter.All) { filter = SourceFilter.All }
                LmFilterChip("已就绪", filter == SourceFilter.Ready) { filter = SourceFilter.Ready }
                LmFilterChip("录制中", filter == SourceFilter.Recording) { filter = SourceFilter.Recording }
            }

            if (filtered.isEmpty()) {
                EmptyState(
                    icon = Icons.Default.Videocam,
                    title = "还没有源视频",
                    desc = "添加直播链接或导入本地视频，完成后即可一键成片。",
                    action = {
                        LmButton(
                            "添加直播源",
                            onClick = { addOpen = true },
                            size = ButtonSize.Md,
                            icon = Icons.Default.Add,
                        )
                    },
                )
            } else {
                Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    filtered.forEach { source ->
                        val activeTask = state.tasks.firstOrNull { it.sourceId == source.id && it.isActive() }
                        SourceCard(
                            source = source,
                            activeTask = activeTask,
                            controller = controller,
                            onStart = { startSource = source },
                            onDelete = { deleteTarget = source },
                        )
                    }
                }
            }
        }
    }

    if (addOpen) {
        AddSourceSheet(controller, onClose = { addOpen = false }, onPickLocal = {
            localPicker.launch(arrayOf("*/*"))
        })
    }
    startSource?.let { source ->
        StartClipSheet(
            controller = controller,
            source = source,
            onClose = { startSource = null },
        )
    }
    LmConfirmSheet(
        open = deleteTarget != null,
        title = "删除源视频？",
        description = "仅移除源视频记录，本地文件不受影响。",
        confirmLabel = "删除",
        danger = true,
        onConfirm = {
            deleteTarget?.let { controller.deleteSource(it.id) }
        },
        onClose = { deleteTarget = null },
    )
}

@Composable
private fun SourceCard(
    source: Source,
    activeTask: Task?,
    controller: AppController,
    onStart: () -> Unit,
    onDelete: () -> Unit,
) {
    val ready = source.status == SourceStatus.Ready
    LmCard(modifier = Modifier.fillMaxWidth(), padding = PaddingValues(0.dp)) {
        LmCoverGradient(
            index = source.cover,
            modifier = Modifier.fillMaxWidth().height(128.dp),
        ) {
            Row(
                modifier = Modifier.align(Alignment.TopStart).padding(10.dp),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
            ) {
                when (source.status) {
                    SourceStatus.Ready -> LmChip("已就绪", ChipTone.Success)
                    SourceStatus.Connecting -> LmChip("正在连接直播", ChipTone.Primary)
                    SourceStatus.Recording -> LmChip(
                        if (source.progress >= 0f) {
                            "直播录制中 · ${source.progress.roundToInt()}%"
                        } else {
                            "直播录制中 · 已录制 ${formatHms(source.recordedSec)}"
                        },
                        ChipTone.Danger,
                    )
                }
            }
            Box(
                modifier = Modifier
                    .align(Alignment.TopEnd)
                    .padding(10.dp)
                    .clip(CircleShape)
                    .background(Color.Black.copy(alpha = 0.35f))
                    .padding(horizontal = 8.dp, vertical = 2.dp),
            ) {
                Text(if (source.kind == SourceKind.Live) "直播" else "本地", color = LmColors.Ink1, fontSize = 11.sp, fontWeight = FontWeight.Medium)
            }
            Icon(
                if (source.kind == SourceKind.Live) Icons.Default.Videocam else Icons.Default.Movie,
                contentDescription = null,
                tint = LmColors.Ink1.copy(alpha = 0.75f),
                modifier = Modifier.align(Alignment.Center).size(32.dp),
            )
            if (ready) {
                Text(
                    source.duration.orEmpty(),
                    color = LmColors.Ink1,
                    fontSize = 11.sp,
                    fontFamily = LmMono,
                    modifier = Modifier
                        .align(Alignment.BottomEnd)
                        .padding(10.dp)
                        .clip(RoundedCornerShape(4.dp))
                        .background(Color.Black.copy(alpha = 0.45f))
                        .padding(horizontal = 6.dp, vertical = 2.dp),
                )
            }
        }
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
            Row(verticalAlignment = Alignment.Top, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Column(Modifier.weight(1f)) {
                    Text(
                        source.title,
                        color = LmColors.Ink1,
                        fontSize = 15.sp,
                        fontWeight = FontWeight.SemiBold,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                    Text(
                        "${source.duration ?: "时长解析中"} · ${source.resolution ?: "清晰度未知"} · ${formatRelative(source.createdAt)}",
                        color = LmColors.Ink3,
                        fontSize = 12.sp,
                        modifier = Modifier.padding(top = 4.dp),
                    )
                }
                Box(
                    modifier = Modifier.size(36.dp).clip(CircleShape).clickable(onClick = onDelete),
                    contentAlignment = Alignment.Center,
                ) {
                    Icon(Icons.Default.Delete, contentDescription = "删除源视频", tint = LmColors.Ink3, modifier = Modifier.size(17.dp))
                }
            }

            when {
                !ready -> Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    if (source.progress >= 0f) {
                        LmProgressBar(
                            source.progress,
                            tone = if (source.status == SourceStatus.Recording) LmColors.Ai else LmColors.Primary,
                        )
                    }
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween,
                    ) {
                        Text(
                            when {
                                source.status == SourceStatus.Connecting -> "正在解析直播地址，随后开始录制"
                                source.progress >= 0f -> "正在下载直播源 · ${source.progress.roundToInt()}%"
                                else -> "直播录制中 · 已录制 ${formatHms(source.recordedSec)}"
                            },
                            color = LmColors.Ink3,
                            fontSize = 12.sp,
                        )
                        if (source.status == SourceStatus.Recording) {
                            Text(
                                "停止录制",
                                color = LmColors.Danger,
                                fontSize = 12.sp,
                                fontWeight = FontWeight.Medium,
                                modifier = Modifier.clickable { controller.stopRecording(source.id) },
                            )
                        }
                    }
                }

                activeTask != null -> Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                        Text(
                            if (activeTask.status == TaskStatus.Queued) "一键成片 · 排队中" else activeTask.currentStageLabel(),
                            color = LmColors.Ink2,
                            fontSize = 12.sp,
                        )
                        Text(
                            if (activeTask.status == TaskStatus.Queued) {
                                "第 ${controller.queuePosition(activeTask.id)} 位"
                            } else {
                                "${activeTask.progress.roundToInt()}%"
                            },
                            color = LmColors.Ink2,
                            fontSize = 12.sp,
                            fontFamily = LmMono,
                        )
                    }
                    if (activeTask.status == TaskStatus.Running) {
                        LmProgressBar(activeTask.progress)
                    }
                    LmButton(
                        text = if (activeTask.status == TaskStatus.Queued) "查看排队" else "查看进度",
                        onClick = { controller.push(Route.Progress(activeTask.id)) },
                        modifier = Modifier.fillMaxWidth(),
                        variant = ButtonVariant.Secondary,
                        size = ButtonSize.Md,
                    )
                }

                else -> LmButton(
                    text = "一键成片",
                    onClick = onStart,
                    modifier = Modifier.fillMaxWidth(),
                    variant = ButtonVariant.Ai,
                    size = ButtonSize.Md,
                    icon = Icons.Default.AutoAwesome,
                )
            }
        }
    }
}

@Composable
private fun AddSourceSheet(controller: AppController, onClose: () -> Unit, onPickLocal: () -> Unit) {
    var tab by remember { mutableStateOf("link") }
    var link by remember { mutableStateOf("") }

    fun submitLink() {
        val value = link.trim()
        if (value.isEmpty()) {
            controller.showToast("请输入直播链接")
            return
        }
        if (!isSupportedLink(value)) {
            controller.showToast("暂不支持该直播地址格式，请检查后重试")
            return
        }
        val title = linkTitle(value)
        val duplicate = controller.state.sources.any {
            it.title == title && (it.status == SourceStatus.Connecting || it.status == SourceStatus.Recording)
        }
        if (duplicate) {
            controller.showToast("该直播地址已在录制或下载中，无需重复添加")
            return
        }
        controller.addLiveSource(value)
        onClose()
    }

    LmBottomSheet(
        open = true,
        onClose = onClose,
        title = "添加直播源",
        footer = {
            if (tab == "link") {
                LmButton("开始录制", { submitLink() }, Modifier.fillMaxWidth())
            } else {
                LmButton(
                    "选择本地视频",
                    {
                        onClose()
                        onPickLocal()
                    },
                    Modifier.fillMaxWidth(),
                )
            }
        },
    ) {
        LmSegmented(
            options = listOf("link" to "直播链接", "file" to "本地文件"),
            value = tab,
            onChange = { tab = it },
        )
        if (tab == "link") {
            Column(Modifier.padding(top = 16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                LmTextField(
                    value = link,
                    onValueChange = { link = it },
                    placeholder = "粘贴直播链接，或输入抖音 / 视频号 / 快手 / B 站直播间链接",
                    modifier = Modifier.fillMaxWidth(),
                    minHeight = 48.dp,
                    onDone = { submitLink() },
                )
                Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                    listOf(
                        "支持 m3u8 / mp4 直链与 rtmp / rtsp 直播流。",
                        "抖音：live.douyin.com/<房间号>、v.douyin.com 或直接输入房间号",
                        "视频号：channels.weixin.qq.com",
                        "快手：live.kuaishou.com/u/<账号>、v.kuaishou.com",
                        "B 站：live.bilibili.com/<房间号>、b23.tv",
                    ).forEach { line ->
                        Text(line, color = LmColors.Ink3, fontSize = 12.sp, lineHeight = 18.sp)
                    }
                }
            }
        } else {
            Column(Modifier.padding(top = 16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .clip(RoundedCornerShape(14.dp))
                        .dashedBorder(LmColors.LineStrong, 14.dp)
                        .padding(horizontal = 16.dp, vertical = 28.dp),
                    horizontalAlignment = Alignment.CenterHorizontally,
                ) {
                    Box(
                        Modifier.size(44.dp).clip(CircleShape).background(LmColors.Surface2),
                        contentAlignment = Alignment.Center,
                    ) {
                        Icon(Icons.Default.UploadFile, contentDescription = null, tint = LmColors.Ink3, modifier = Modifier.size(22.dp))
                    }
                    Text("从手机相册或文件选择视频", color = LmColors.Ink1, fontSize = 14.sp, fontWeight = FontWeight.Medium, modifier = Modifier.padding(top = 8.dp))
                    Text(
                        "支持 mp4 / mov / mkv / flv / ts / m3u8，单文件 ≤ 10 GB，可多选",
                        color = LmColors.Ink3,
                        fontSize = 12.sp,
                        lineHeight = 18.sp,
                        modifier = Modifier.padding(top = 4.dp),
                    )
                }
                Text("本地文件会先上传到云端，完成后即可一键成片。", color = LmColors.Ink3, fontSize = 12.sp, lineHeight = 18.sp)
            }
        }
    }
}

@Composable
private fun StartClipSheet(controller: AppController, source: Source, onClose: () -> Unit) {
    val totalMinutes = (source.durationSec ?: 0) / 60.0
    val min = max(1, ceil(totalMinutes / 60.0).toInt())
    val max = max(min, floor(totalMinutes / 5.0).toInt())
    val initial = min(max, max(min, (totalMinutes / 30.0).roundToInt()))

    val prompts = controller.state.prompts
    val defaultPromptId = remember(prompts) {
        (prompts.firstOrNull { it.name == "默认提示词" } ?: prompts.firstOrNull())?.id.orEmpty()
    }
    var promptId by remember(source.id) { mutableStateOf(defaultPromptId) }
    var modelId by remember(source.id) { mutableStateOf(ModelCatalog.models.first().id) }
    var count by remember(source.id) { mutableIntStateOf(initial) }

    fun step(delta: Int) {
        count = min(max, max(min, count + delta))
    }

    fun start() {
        val prompt = prompts.firstOrNull { it.id == promptId } ?: prompts.firstOrNull() ?: return
        val taskId = controller.startClipTask(source.id, prompt.id, prompt.name, modelId, count)
        onClose()
        controller.push(Route.Progress(taskId))
    }

    LmBottomSheet(
        open = true,
        onClose = onClose,
        title = "一键成片",
        footer = {
            LmButton(
                text = "开始生成",
                onClick = { start() },
                modifier = Modifier.fillMaxWidth(),
                variant = ButtonVariant.Ai,
                icon = Icons.Default.AutoAwesome,
            )
        },
    ) {
        Column(Modifier.padding(bottom = 4.dp), verticalArrangement = Arrangement.spacedBy(20.dp)) {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .clip(RoundedCornerShape(12.dp))
                    .background(LmColors.Surface2.copy(alpha = 0.6f))
                    .padding(horizontal = 14.dp, vertical = 12.dp),
            ) {
                Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                    Column(Modifier.weight(1f)) {
                        Text("源视频", color = LmColors.Ink3, fontSize = 11.sp)
                        Text(
                            source.title,
                            color = LmColors.Ink1,
                            fontSize = 14.sp,
                            fontWeight = FontWeight.Medium,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                            modifier = Modifier.padding(top = 2.dp),
                        )
                    }
                    Text(source.duration.orEmpty(), color = LmColors.Ink2, fontSize = 12.sp, fontFamily = LmMono)
                }
                Row(
                    modifier = Modifier.fillMaxWidth().padding(top = 10.dp),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Text("输出画幅", color = LmColors.Ink3, fontSize = 11.sp)
                    Text("${OutputSpec.LABEL} · ${OutputSpec.RESOLUTION}", color = LmColors.Ink2, fontSize = 12.sp, fontFamily = LmMono)
                }
            }

            Column {
                Text("使用提示词", color = LmColors.Ink2, fontSize = 13.sp, fontWeight = FontWeight.Medium, modifier = Modifier.padding(bottom = 8.dp))
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    prompts.forEach { prompt ->
                        SelectableOption(
                            title = prompt.name,
                            desc = prompt.desc,
                            selected = prompt.id == promptId,
                            onClick = { promptId = prompt.id },
                        )
                    }
                }
            }

            Column {
                Text("AI 模型", color = LmColors.Ink2, fontSize = 13.sp, fontWeight = FontWeight.Medium, modifier = Modifier.padding(bottom = 8.dp))
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    ModelCatalog.models.forEach { model ->
                        SelectableOption(
                            title = model.name,
                            desc = model.desc,
                            selected = model.id == modelId,
                            onClick = { modelId = model.id },
                        )
                    }
                }
            }

            Column {
                Text("成片数量", color = LmColors.Ink2, fontSize = 13.sp, fontWeight = FontWeight.Medium, modifier = Modifier.padding(bottom = 8.dp))
                Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .clip(RoundedCornerShape(12.dp))
                        .background(LmColors.Surface2.copy(alpha = 0.3f))
                        .border(1.dp, LmColors.Line, RoundedCornerShape(12.dp))
                        .padding(14.dp),
                ) {
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.Center,
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        StepButton(Icons.Default.Remove, "减少成片数量", count > min) { step(-1) }
                        Row(
                            modifier = Modifier.width(98.dp),
                            horizontalArrangement = Arrangement.Center,
                            verticalAlignment = Alignment.Bottom,
                        ) {
                            Text("$count", color = LmColors.Ink1, fontSize = 26.sp, fontWeight = FontWeight.SemiBold, fontFamily = LmMono)
                            Text("条", color = LmColors.Ink3, fontSize = 13.sp, modifier = Modifier.padding(start = 4.dp, bottom = 4.dp))
                        }
                        StepButton(Icons.Default.Add, "增加成片数量", count < max) { step(1) }
                    }
                    Text(
                        "默认每 30 分钟素材生成 1 条成片（当前为 $count 条）。",
                        color = LmColors.Ink3,
                        fontSize = 12.sp,
                        lineHeight = 18.sp,
                        modifier = Modifier.padding(top = 12.dp),
                    )
                    Text(
                        "本场 ${source.duration} 可生成 $min–$max 条：每 5 分钟素材最多生成 1 条，每条最多使用 60 分钟素材。",
                        color = LmColors.Ink3,
                        fontSize = 12.sp,
                        lineHeight = 18.sp,
                        modifier = Modifier.padding(top = 4.dp),
                    )
                    if (count >= max) {
                        Text(
                            "已达上限：数量过多会导致切片重复、可能被平台判违规。",
                            color = LmColors.Warn,
                            fontSize = 12.sp,
                            lineHeight = 18.sp,
                            modifier = Modifier.padding(top = 6.dp),
                        )
                    }
                    if (count <= min) {
                        Text(
                            "已达下限：再少会浪费素材。",
                            color = LmColors.Warn,
                            fontSize = 12.sp,
                            lineHeight = 18.sp,
                            modifier = Modifier.padding(top = 6.dp),
                        )
                    }
                }
            }

            Text(
                "完整流程：ASR 转写 → AI 选片 → 生成 ${OutputSpec.LABEL}成片。若有任务正在运行，新任务会自动排队并在有空位时开始。",
                color = LmColors.Ink3,
                fontSize = 12.sp,
                lineHeight = 18.sp,
            )
        }
    }
}

@Composable
private fun SelectableOption(title: String, desc: String, selected: Boolean, onClick: () -> Unit) {
    val shape = RoundedCornerShape(12.dp)
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .clip(shape)
            .background(if (selected) LmColors.Primary.copy(alpha = 0.1f) else LmColors.Surface2.copy(alpha = 0.3f))
            .border(1.dp, if (selected) LmColors.Primary.copy(alpha = 0.45f) else LmColors.Line, shape)
            .clickable(onClick = onClick)
            .padding(horizontal = 14.dp, vertical = 10.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Column(Modifier.weight(1f)) {
            Text(title, color = LmColors.Ink1, fontSize = 14.sp, fontWeight = FontWeight.Medium)
            Text(desc, color = LmColors.Ink3, fontSize = 11.5.sp, lineHeight = 16.sp, modifier = Modifier.padding(top = 2.dp))
        }
        if (selected) {
            Icon(Icons.Default.Check, contentDescription = null, tint = LmColors.Primary, modifier = Modifier.size(17.dp))
        }
    }
}

@Composable
private fun StepButton(icon: androidx.compose.ui.graphics.vector.ImageVector, label: String, enabled: Boolean, onClick: () -> Unit) {
    Box(
        modifier = Modifier
            .size(44.dp)
            .alpha(if (enabled) 1f else 0.35f)
            .clip(CircleShape)
            .background(LmColors.Surface2)
            .border(1.dp, LmColors.LineStrong, CircleShape)
            .clickable(enabled = enabled, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Icon(icon, contentDescription = label, tint = LmColors.Ink1, modifier = Modifier.size(18.dp))
    }
}
