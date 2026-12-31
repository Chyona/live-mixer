package com.yihuijian.mobile.feature.exports

import android.content.Intent
import android.widget.VideoView
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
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
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.ContentCopy
import androidx.compose.material.icons.filled.Download
import androidx.compose.material.icons.filled.Image
import androidx.compose.material.icons.filled.Link
import androidx.compose.material.icons.filled.MoreHoriz
import androidx.compose.material.icons.filled.Pause
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Share
import androidx.compose.material.icons.filled.SmartDisplay
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.viewinterop.AndroidView
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.yihuijian.mobile.core.data.AppController
import com.yihuijian.mobile.core.data.OutputSpec
import com.yihuijian.mobile.core.data.Route
import com.yihuijian.mobile.core.data.TaskType
import com.yihuijian.mobile.core.data.Work
import com.yihuijian.mobile.core.data.media.MediaTools
import com.yihuijian.mobile.core.data.formatClock
import com.yihuijian.mobile.core.data.formatDateTime
import com.yihuijian.mobile.core.data.formatRelative
import com.yihuijian.mobile.core.ui.ButtonSize
import com.yihuijian.mobile.core.ui.ButtonVariant
import com.yihuijian.mobile.core.ui.ChipTone
import com.yihuijian.mobile.core.ui.EmptyState
import com.yihuijian.mobile.core.ui.LmBottomSheet
import com.yihuijian.mobile.core.ui.LmButton
import com.yihuijian.mobile.core.ui.LmCard
import com.yihuijian.mobile.core.ui.LmChip
import com.yihuijian.mobile.core.ui.LmColors
import com.yihuijian.mobile.core.ui.LmCoverGradient
import com.yihuijian.mobile.core.ui.LmHorizontalDivider
import com.yihuijian.mobile.core.ui.LmIconButton
import com.yihuijian.mobile.core.ui.LmMono
import com.yihuijian.mobile.core.ui.LmNavBar
import com.yihuijian.mobile.core.ui.LmProgressBar
import com.yihuijian.mobile.core.ui.SectionHeader
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import java.io.File
import kotlin.math.roundToInt
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

private data class ShareTarget(val icon: ImageVector, val label: String)

private val SHARE_TARGETS = listOf(
    ShareTarget(Icons.Default.Share, "微信好友"),
    ShareTarget(Icons.Default.Share, "朋友圈"),
    ShareTarget(Icons.Default.PlayArrow, "抖音"),
    ShareTarget(Icons.Default.Image, "小红书"),
    ShareTarget(Icons.Default.Link, "复制链接"),
    ShareTarget(Icons.Default.MoreHoriz, "更多"),
)

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun WorkDetailScreen(controller: AppController, workId: String) {
    val context = LocalContext.current
    val work = controller.state.works.firstOrNull { it.id == workId }
    val duration = work?.durationSec ?: 0
    var playing by remember { mutableStateOf(false) }
    var current by remember { mutableIntStateOf(0) }
    var shareOpen by remember { mutableStateOf(false) }
    var videoView by remember { mutableStateOf<VideoView?>(null) }
    val videoPath = work?.localPath.orEmpty()
    val hasVideo = videoPath.isNotEmpty() && File(videoPath).exists()

    LaunchedEffect(playing, hasVideo, workId) {
        if (!playing || !hasVideo) return@LaunchedEffect
        while (isActive) {
            delay(200)
            val view = videoView ?: break
            if (view.duration > 0) {
                current = ((view.currentPosition / 1000.0).roundToInt()).coerceAtMost(duration)
            }
            if (view.isPlaying) {
                continue
            }
            if (view.currentPosition >= view.duration && view.duration > 0) {
                playing = false
                current = duration
            }
        }
    }

    if (work == null) {
        Column(Modifier.fillMaxSize()) {
            LmNavBar(title = "成片详情", onBack = controller::pop)
            EmptyState(icon = Icons.Default.SmartDisplay, title = "成片不存在", desc = "该成片可能已被删除。")
        }
        return
    }

    val clipboard = LocalClipboardManager.current
    val scope = rememberCoroutineScope()
    val copy = work.caption
    val allCopy = "${copy.title}\n${copy.desc}\n${copy.topics.joinToString(" ")}"
    val ended = current >= duration && !playing

    fun writeClipboard(text: String) {
        clipboard.setText(AnnotatedString(text))
    }

    fun copyAll() {
        writeClipboard(allCopy)
        controller.showToast("发布文案已复制")
    }

    fun togglePlay() {
        val view = videoView
        if (view == null || !hasVideo) {
            controller.showToast("成片文件不存在")
            return
        }
        if (ended) {
            view.seekTo(0)
            view.start()
            current = 0
            playing = true
            return
        }
        if (playing) {
            view.pause()
            playing = false
        } else {
            view.start()
            playing = true
        }
    }

    val recreate = when (work.kind) {
        TaskType.Oral -> "重新包装" to Route.Oral
        TaskType.Digital -> "再次生成" to Route.Digital
        TaskType.Mixcut -> "重新混剪" to Route.Mixcut
        TaskType.Clip -> "返回直播切片" to Route.SourceLibrary
    }

    Column(Modifier.fillMaxSize()) {
        LmNavBar(
            title = "成片详情",
            onBack = controller::pop,
            right = {
                LmIconButton(
                    icon = Icons.Default.Share,
                    contentDescription = "分享",
                    onClick = { shareOpen = true },
                    tint = LmColors.Ink1,
                )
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
            Box(Modifier.fillMaxWidth().padding(vertical = 8.dp), contentAlignment = Alignment.Center) {
                LmCoverGradient(
                    index = work.cover,
                    modifier = Modifier
                        .width(196.dp)
                        .aspectRatio(9f / 16f)
                        .clip(RoundedCornerShape(16.dp))
                        .border(1.dp, LmColors.Line, RoundedCornerShape(16.dp)),
                ) {
                    if (hasVideo) {
                        AndroidView(
                            modifier = Modifier.matchParentSize(),
                            factory = { ctx ->
                                VideoView(ctx).apply {
                                    setVideoPath(videoPath)
                                    setOnPreparedListener { player ->
                                        player.isLooping = false
                                    }
                                    setOnCompletionListener {
                                        playing = false
                                        current = duration
                                    }
                                }.also { videoView = it }
                            },
                        )
                    } else {
                        Text(
                            copy.title,
                            color = Color.White.copy(alpha = 0.9f),
                            fontSize = 15.sp,
                            lineHeight = 22.sp,
                            fontWeight = FontWeight.SemiBold,
                            textAlign = TextAlign.Center,
                            modifier = Modifier.align(Alignment.TopCenter).padding(start = 16.dp, end = 16.dp, top = 62.dp),
                        )
                    }
                    if (ended) {
                        Text(
                            "点击重播",
                            color = Color.White.copy(alpha = 0.85f),
                            fontSize = 12.sp,
                            modifier = Modifier.align(Alignment.BottomCenter).padding(bottom = 48.dp),
                        )
                    }
                    Box(
                        modifier = Modifier.matchParentSize().clickable(onClick = { togglePlay() }),
                        contentAlignment = Alignment.Center,
                    ) {
                        Box(
                            Modifier.size(48.dp).clip(CircleShape).background(Color.Black.copy(alpha = 0.4f)),
                            contentAlignment = Alignment.Center,
                        ) {
                            Icon(
                                if (playing) Icons.Default.Pause else Icons.Default.PlayArrow,
                                contentDescription = if (playing) "暂停" else "播放",
                                tint = Color.White,
                                modifier = Modifier.size(20.dp),
                            )
                        }
                    }
                    Column(
                        modifier = Modifier
                            .align(Alignment.BottomCenter)
                            .fillMaxWidth()
                            .background(Brush.verticalGradient(listOf(Color.Transparent, Color.Black.copy(alpha = 0.75f))))
                            .padding(start = 10.dp, end = 10.dp, top = 32.dp, bottom = 10.dp),
                    ) {
                        Box(Modifier.fillMaxWidth().height(4.dp).clip(CircleShape).background(Color.White.copy(alpha = 0.2f))) {
                            Box(
                                Modifier
                                    .fillMaxWidth(if (duration > 0) (current.toFloat() / duration).coerceIn(0f, 1f) else 0f)
                                    .fillMaxHeight()
                                    .clip(CircleShape)
                                    .background(Color.White),
                            )
                        }
                        Row(Modifier.fillMaxWidth().padding(top = 6.dp), horizontalArrangement = Arrangement.SpaceBetween) {
                            Text(formatClock(current), color = Color.White.copy(alpha = 0.85f), fontSize = 10.5.sp, fontFamily = LmMono)
                            Text(formatClock(duration), color = Color.White.copy(alpha = 0.85f), fontSize = 10.5.sp, fontFamily = LmMono)
                        }
                    }
                }
            }

            Column(Modifier.padding(top = 8.dp), verticalArrangement = Arrangement.spacedBy(20.dp)) {
                Column {
                    Text(work.title, color = LmColors.Ink1, fontSize = 20.sp, lineHeight = 28.sp, fontWeight = FontWeight.SemiBold)
                    FlowRow(
                        modifier = Modifier.padding(top = 8.dp),
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                        verticalArrangement = Arrangement.spacedBy(6.dp),
                    ) {
                        LmChip(work.kind.label)
                        LmChip(OutputSpec.LABEL)
                        LmChip(formatClock(work.durationSec))
                        LmChip("成片 · 已生成", ChipTone.Success)
                    }
                    Text(
                        "生成于 ${formatRelative(work.createdAt)} · ${formatDateTime(work.createdAt)}",
                        color = LmColors.Ink3,
                        fontSize = 12.sp,
                        modifier = Modifier.padding(top = 8.dp),
                    )
                }

                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    DetailAction(Icons.Default.Download, "保存到相册", Modifier.weight(1f)) {
                        if (!hasVideo) {
                            controller.showToast("成片文件不存在")
                        } else {
                            scope.launch {
                                val fileName = "宜慧剪_" + work.id.replace(Regex("[^A-Za-z0-9_-]"), "_") + ".mp4"
                                val ok = withContext(Dispatchers.IO) {
                                    MediaTools.saveVideoToAlbum(context, File(work.localPath), fileName)
                                }
                                controller.showToast(if (ok) "已保存到系统相册" else "保存失败，请检查存储权限")
                            }
                        }
                    }
                    DetailAction(Icons.Default.Share, "分享", Modifier.weight(1f)) { shareOpen = true }
                    DetailAction(Icons.Default.ContentCopy, "复制发布文案", Modifier.weight(1f)) { copyAll() }
                }

                Column {
                    SectionHeader(title = "发布文案")
                    LmCard(
                        modifier = Modifier.fillMaxWidth(),
                        padding = PaddingValues(horizontal = 16.dp, vertical = 8.dp),
                    ) {
                        CopyBlock(
                            label = "标题",
                            value = copy.title,
                            valueLabel = "标题",
                            onClick = {
                                writeClipboard(copy.title)
                                controller.showToast("已复制标题")
                            },
                        )
                        LmHorizontalDivider()
                        CopyBlock(
                            label = "描述",
                            value = copy.desc,
                            valueLabel = "描述",
                            muted = true,
                            onClick = {
                                writeClipboard(copy.desc)
                                controller.showToast("已复制描述")
                            },
                        )
                        LmHorizontalDivider()
                        CopyBlock(
                            label = "话题",
                            value = copy.topics.joinToString("  "),
                            valueLabel = "话题",
                            primary = true,
                            onClick = {
                                writeClipboard(copy.topics.joinToString(" "))
                                controller.showToast("已复制话题")
                            },
                        )
                    }
                    LmButton(
                        text = "一键复制发布文案",
                        onClick = { copyAll() },
                        modifier = Modifier.fillMaxWidth().padding(top = 10.dp),
                        variant = ButtonVariant.Secondary,
                        size = ButtonSize.Md,
                        icon = Icons.Default.ContentCopy,
                    )
                }

                Column {
                    SectionHeader(title = "生成明细")
                    LmCard(modifier = Modifier.fillMaxWidth()) {
                        Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                            work.detail.forEach { line ->
                                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                    Icon(Icons.Default.Check, contentDescription = null, tint = LmColors.Success, modifier = Modifier.padding(top = 2.dp).size(14.dp))
                                    Text(line, color = LmColors.Ink2, fontSize = 13.sp, lineHeight = 19.sp)
                                }
                            }
                        }
                    }
                }

                LmButton(
                    text = recreate.first,
                    onClick = { controller.push(recreate.second) },
                    modifier = Modifier.fillMaxWidth(),
                    variant = ButtonVariant.Secondary,
                )
            }
        }
    }

    LmBottomSheet(open = shareOpen, onClose = { shareOpen = false }, title = "分享到") {
        Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
            SHARE_TARGETS.chunked(3).forEach { rowTargets ->
                Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                    rowTargets.forEach { target ->
                        Column(
                            modifier = Modifier
                                .weight(1f)
                                .clip(RoundedCornerShape(14.dp))
                                .clickable {
                                    shareOpen = false
                                    if (target.label == "复制链接") {
                                        writeClipboard(work.videoUrl.ifEmpty { work.caption.title })
                                        controller.showToast(if (work.videoUrl.isNotEmpty()) "链接已复制" else "暂无成片链接")
                                    } else {
                                        val shareText = buildString {
                                            append(work.caption.title)
                                            if (work.caption.desc.isNotBlank()) append("\n").append(work.caption.desc)
                                            if (work.videoUrl.isNotBlank()) append("\n").append(work.videoUrl)
                                        }
                                        runCatching {
                                            val intent = Intent(Intent.ACTION_SEND).apply {
                                                type = "text/plain"
                                                putExtra(Intent.EXTRA_TEXT, shareText)
                                            }
                                            context.startActivity(Intent.createChooser(intent, "分享到"))
                                        }
                                    }
                                }
                                .padding(vertical = 12.dp),
                            horizontalAlignment = Alignment.CenterHorizontally,
                        ) {
                            Box(Modifier.size(48.dp).clip(CircleShape).background(LmColors.Surface2), contentAlignment = Alignment.Center) {
                                Icon(target.icon, contentDescription = null, tint = LmColors.Ink1, modifier = Modifier.size(22.dp))
                            }
                            Text(target.label, color = LmColors.Ink2, fontSize = 12.sp, modifier = Modifier.padding(top = 8.dp))
                        }
                    }
                }
            }
            LmButton(
                text = "取消",
                onClick = { shareOpen = false },
                modifier = Modifier.fillMaxWidth().padding(top = 4.dp),
                variant = ButtonVariant.Secondary,
            )
        }
    }
}

@Composable
private fun DetailAction(icon: ImageVector, label: String, modifier: Modifier = Modifier, onClick: () -> Unit) {
    val shape = RoundedCornerShape(14.dp)
    Column(
        modifier = modifier
            .clip(shape)
            .background(LmColors.Surface1)
            .border(1.dp, LmColors.Line, shape)
            .clickable(onClick = onClick)
            .padding(horizontal = 4.dp, vertical = 12.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        Icon(icon, contentDescription = null, tint = LmColors.Ink1, modifier = Modifier.size(19.dp))
        Text(label, color = LmColors.Ink2, fontSize = 11.5.sp, fontWeight = FontWeight.Medium, modifier = Modifier.padding(top = 6.dp), maxLines = 1)
    }
}

@Composable
private fun CopyBlock(
    label: String,
    value: String,
    valueLabel: String,
    muted: Boolean = false,
    primary: Boolean = false,
    onClick: () -> Unit,
) {
    var done by remember { mutableStateOf(false) }
    val scope = rememberCoroutineScope()
    Row(
        modifier = Modifier.fillMaxWidth().padding(vertical = 10.dp),
        verticalAlignment = Alignment.Top,
        horizontalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        Column(Modifier.weight(1f)) {
            Text(label, color = LmColors.Ink3, fontSize = 11.sp)
            Text(
                value,
                color = when {
                    primary -> LmColors.Primary
                    muted -> LmColors.Ink2
                    else -> LmColors.Ink1
                },
                fontSize = if (label == "标题") 14.sp else 13.5.sp,
                lineHeight = if (label == "描述") 20.sp else 21.sp,
                fontWeight = if (label == "标题") FontWeight.Medium else FontWeight.Normal,
                modifier = Modifier.padding(top = 4.dp),
            )
        }
        Box(
            modifier = Modifier
                .size(36.dp)
                .clip(RoundedCornerShape(10.dp))
                .clickable {
                    done = true
                    onClick()
                    scope.launch {
                        delay(1400)
                        done = false
                    }
                },
            contentAlignment = Alignment.Center,
        ) {
            Icon(
                if (done) Icons.Default.Check else Icons.Default.ContentCopy,
                contentDescription = "复制$valueLabel",
                tint = if (done) LmColors.Success else LmColors.Ink3,
                modifier = Modifier.size(16.dp),
            )
        }
    }
}
