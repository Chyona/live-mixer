package com.yihuijian.mobile.feature.studio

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
import androidx.compose.material.icons.filled.AutoAwesome
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.VolumeUp
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.yihuijian.mobile.core.data.AppController
import com.yihuijian.mobile.core.data.AvatarOption
import com.yihuijian.mobile.core.data.DigitalVoice
import com.yihuijian.mobile.core.data.MockData
import com.yihuijian.mobile.core.data.OutputSpec
import com.yihuijian.mobile.core.data.Route
import com.yihuijian.mobile.core.data.TaskType
import com.yihuijian.mobile.core.data.formatClock
import com.yihuijian.mobile.core.ui.ButtonSize
import com.yihuijian.mobile.core.ui.ButtonVariant
import com.yihuijian.mobile.core.ui.LmButton
import com.yihuijian.mobile.core.ui.LmCard
import com.yihuijian.mobile.core.ui.LmColors
import com.yihuijian.mobile.core.ui.LmConfirmSheet
import com.yihuijian.mobile.core.ui.LmMono
import com.yihuijian.mobile.core.ui.LmNavBar
import com.yihuijian.mobile.core.ui.LmSegmented
import com.yihuijian.mobile.core.ui.LmSlider
import com.yihuijian.mobile.core.ui.LmTextField
import com.yihuijian.mobile.core.ui.SectionHeader
import com.yihuijian.mobile.core.ui.dashedBorder
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import java.util.Locale
import kotlin.math.roundToInt

private data class DeleteTarget(val kind: String, val id: String, val name: String)

@Composable
fun DigitalScreen(controller: AppController) {
    val scope = rememberCoroutineScope()
    var avatarTab by remember { mutableStateOf("preset") }
    var myAvatars by remember { mutableStateOf(MockData.myAvatars) }
    var avatarId by remember { mutableStateOf("a1") }

    var voiceTab by remember { mutableStateOf("preset") }
    var myVoices by remember { mutableStateOf(MockData.myVoices) }
    var voiceId by remember { mutableStateOf("v1") }

    var speed by remember { mutableStateOf(1f) }
    var template by remember { mutableStateOf("知识付费") }
    var script by remember { mutableStateOf("") }
    var generating by remember { mutableStateOf(false) }
    var deleteTarget by remember { mutableStateOf<DeleteTarget?>(null) }

    val avatarName = MockData.avatars.firstOrNull { it.id == avatarId }?.name
        ?: myAvatars.firstOrNull { it.id == avatarId }?.name
        ?: "知性主播"
    val voiceName = MockData.digitalVoices.firstOrNull { it.id == voiceId }?.name
        ?: myVoices.firstOrNull { it.id == voiceId }?.name
        ?: "温柔知性"

    val oralSec = (108 / speed).roundToInt()
    val totalSec = oralSec + 12
    val ready = script.trim().isNotEmpty()
    val speedText = String.format(Locale.US, "%.1f", speed)

    fun uploadAvatar() {
        val index = myAvatars.size + 1
        val avatar = AvatarOption(
            id = "ma-${System.currentTimeMillis()}",
            name = "我的形象 · 正脸 0$index",
            initial = "我",
            from = 0xFF31456E,
            to = 0xFF16203A,
        )
        myAvatars = myAvatars + avatar
        avatarTab = "mine"
        avatarId = avatar.id
        controller.showToast("已上传正脸视频并保存到「我的形象」")
    }

    fun generateScript(regenerate: Boolean) {
        if (generating) return
        generating = true
        scope.launch {
            delay(1200)
            script = MockData.GENERATED_SCRIPT
            generating = false
            controller.showToast(if (regenerate) "已换一版口播稿" else "口播稿已生成")
        }
    }

    fun confirmDelete() {
        val target = deleteTarget ?: return
        if (target.kind == "avatar") {
            myAvatars = myAvatars.filterNot { it.id == target.id }
            if (avatarId == target.id) {
                avatarId = "a1"
                avatarTab = "preset"
            }
            controller.showToast("已删除形象")
        } else {
            myVoices = myVoices.filterNot { it.id == target.id }
            if (voiceId == target.id) {
                voiceId = "v1"
                voiceTab = "preset"
            }
            controller.showToast("已删除声音")
        }
        deleteTarget = null
    }

    fun start() {
        if (!ready) return
        val taskId = controller.startCreationTask(
            type = TaskType.Digital,
            title = "数字人口播 · $template",
            subtitle = "$avatarName · $voiceName · $speedText×",
        )
        controller.push(Route.Progress(taskId))
    }

    Column(Modifier.fillMaxSize()) {
        LmNavBar(title = "数字人口播", onBack = controller::pop)

        Column(
            modifier = Modifier
                .weight(1f)
                .fillMaxWidth()
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 16.dp)
                .padding(top = 4.dp, bottom = 20.dp),
            verticalArrangement = Arrangement.spacedBy(20.dp),
        ) {
            Text(
                "选择形象与声音，由 AI 生成口播稿，一键生成会说话的${OutputSpec.LABEL}成片（${OutputSpec.RESOLUTION}）。",
                color = LmColors.Ink3,
                fontSize = 13.sp,
                lineHeight = 20.sp,
            )

            Column {
                SectionHeader(
                    title = "形象",
                    action = {
                        Box(Modifier.width(128.dp)) {
                            LmSegmented(
                                options = listOf("preset" to "预置", "mine" to "我的"),
                                value = avatarTab,
                                onChange = { avatarTab = it },
                            )
                        }
                    },
                )
                Row(
                    modifier = Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()),
                    horizontalArrangement = Arrangement.spacedBy(12.dp),
                ) {
                    if (avatarTab == "preset") {
                        MockData.avatars.forEach { avatar ->
                            AvatarItem(avatar, selected = avatarId == avatar.id, onSelect = { avatarId = avatar.id })
                        }
                    } else {
                        myAvatars.forEach { avatar ->
                            AvatarItem(
                                avatar = avatar,
                                selected = avatarId == avatar.id,
                                onSelect = { avatarId = avatar.id },
                                onDelete = { deleteTarget = DeleteTarget("avatar", avatar.id, avatar.name) },
                            )
                        }
                        UploadAvatarItem(onClick = { uploadAvatar() })
                    }
                }
                Text(
                    "上传一段正脸视频，即可生成会说话的数字人；形象保存在「我的」页签。",
                    color = LmColors.Ink3,
                    fontSize = 11.5.sp,
                    lineHeight = 17.sp,
                    modifier = Modifier.padding(top = 6.dp),
                )
            }

            Column {
                SectionHeader(
                    title = "声音与语速",
                    action = {
                        Box(Modifier.width(128.dp)) {
                            LmSegmented(
                                options = listOf("preset" to "预置", "mine" to "我的"),
                                value = voiceTab,
                                onChange = { voiceTab = it },
                            )
                        }
                    },
                )
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    val voices: List<DigitalVoice> = if (voiceTab == "preset") MockData.digitalVoices else myVoices
                    voices.forEach { voice ->
                        VoiceRow(
                            voice = voice,
                            selected = voice.id == voiceId,
                            isMine = voiceTab == "mine",
                            onSelect = { voiceId = voice.id },
                            onPreview = { controller.showToast("正在试听「${voice.name}」") },
                            onDelete = { deleteTarget = DeleteTarget("voice", voice.id, voice.name) },
                        )
                    }
                }

                LmCard(modifier = Modifier.fillMaxWidth().padding(top = 12.dp)) {
                    Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
                            Text("配音语速", color = LmColors.Ink1, fontSize = 14.sp, fontWeight = FontWeight.Medium)
                            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                                Text("$speedText×", color = LmColors.Ink1, fontSize = 15.sp, fontWeight = FontWeight.SemiBold, fontFamily = LmMono)
                                Text(
                                    "恢复默认 1.0×",
                                    color = LmColors.Primary,
                                    fontSize = 12.sp,
                                    fontWeight = FontWeight.Medium,
                                    modifier = Modifier.clickable { speed = 1f },
                                )
                            }
                        }
                        LmSlider(
                            value = speed,
                            onChange = { speed = (it * 10).roundToInt() / 10f },
                            min = 0.5f,
                            max = 2f,
                            step = 0.1f,
                        )
                        Text(
                            buildAnnotatedString {
                                append("预计口播时长 ")
                                withStyle(SpanStyle(fontFamily = LmMono, color = LmColors.Ink2)) { append(formatClock(oralSec)) }
                                append(" · 成片约 ")
                                withStyle(SpanStyle(fontFamily = LmMono, color = LmColors.Ink2)) { append(formatClock(totalSec)) }
                                append("（语速随项目保存）")
                            },
                            color = LmColors.Ink3,
                            fontSize = 12.sp,
                            lineHeight = 18.sp,
                        )
                    }
                }
                Text(
                    "克隆音色由云端同步到「我的」；移动端可切换、试听与删除。",
                    color = LmColors.Ink3,
                    fontSize = 11.5.sp,
                    lineHeight = 17.sp,
                    modifier = Modifier.padding(top = 8.dp),
                )
            }

            Column {
                SectionHeader(title = "包装模板")
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    MockData.digitalTemplates.forEach { item ->
                        val selected = template == item
                        val shape = CircleShape
                        Box(
                            modifier = Modifier
                                .weight(1f)
                                .height(40.dp)
                                .clip(shape)
                                .background(if (selected) LmColors.PrimarySoft else LmColors.Surface1)
                                .border(1.dp, if (selected) LmColors.Primary.copy(alpha = 0.45f) else LmColors.Line, shape)
                                .clickable { template = item },
                            contentAlignment = Alignment.Center,
                        ) {
                            Text(item, color = if (selected) LmColors.Primary else LmColors.Ink3, fontSize = 13.sp, fontWeight = FontWeight.Medium)
                        }
                    }
                }
                Text(
                    "成片固定 ${OutputSpec.LABEL}（${OutputSpec.RESOLUTION}），不提供画幅选择。",
                    color = LmColors.Ink3,
                    fontSize = 11.5.sp,
                    lineHeight = 17.sp,
                    modifier = Modifier.padding(top = 6.dp),
                )
            }

            Column {
                SectionHeader(
                    title = "口播稿",
                    action = { Text("deepseek-flash", color = LmColors.Ink1.copy(alpha = 0.85f), fontSize = 11.sp, fontFamily = LmMono) },
                )
                LmCard(modifier = Modifier.fillMaxWidth()) {
                    Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                        when {
                            generating -> Column(verticalArrangement = Arrangement.spacedBy(8.dp), modifier = Modifier.padding(vertical = 4.dp)) {
                                listOf(0.92f, 1f, 0.86f, 0.6f).forEach { fraction ->
                                    Box(Modifier.fillMaxWidth(fraction).height(14.dp).clip(CircleShape).background(LmColors.Surface2))
                                }
                                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                                    Icon(Icons.Default.AutoAwesome, contentDescription = null, tint = LmColors.Ai, modifier = Modifier.size(13.dp))
                                    Text("AI 正在撰写口播稿…", color = LmColors.Ai, fontSize = 12.sp)
                                }
                            }

                            script.isNotEmpty() -> LmTextField(
                                value = script,
                                onValueChange = { script = it },
                                placeholder = "",
                                modifier = Modifier.fillMaxWidth(),
                                singleLine = false,
                                minHeight = 150.dp,
                                textStyle = androidx.compose.ui.text.TextStyle(fontSize = 13.5.sp, lineHeight = 21.sp),
                            )

                            else -> Box(
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .clip(RoundedCornerShape(12.dp))
                                    .background(LmColors.Surface2.copy(alpha = 0.6f))
                                    .padding(horizontal = 14.dp, vertical = 16.dp),
                            ) {
                                Text(
                                    "点击下方按钮，由 AI 根据所选模板生成口播稿；生成后可手动微调。",
                                    color = LmColors.Ink3,
                                    fontSize = 13.sp,
                                    lineHeight = 20.sp,
                                )
                            }
                        }

                        if (script.isNotEmpty()) {
                            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
                                Text("仅支持 AI 生成 · 可手动微调", color = LmColors.Ink3, fontSize = 11.5.sp)
                                LmButton(
                                    text = "换一版",
                                    onClick = { generateScript(true) },
                                    variant = ButtonVariant.Secondary,
                                    size = ButtonSize.Sm,
                                    enabled = !generating,
                                    icon = Icons.Default.Refresh,
                                )
                            }
                        } else {
                            LmButton(
                                text = if (generating) "生成中…" else "AI 生成口播稿",
                                onClick = { generateScript(false) },
                                modifier = Modifier.fillMaxWidth(),
                                variant = ButtonVariant.Ai,
                                size = ButtonSize.Md,
                                enabled = !generating,
                                icon = Icons.Default.AutoAwesome,
                            )
                        }
                    }
                }
            }
        }

        StickyActionBar(
            status = if (ready) "准备就绪，可以开始生成" else "还差一步：生成口播稿",
            ready = ready,
            buttonText = "生成数字人口播",
            icon = Icons.Default.AutoAwesome,
            onClick = { start() },
        )
    }

    val target = deleteTarget
    LmConfirmSheet(
        open = target != null,
        title = if (target?.kind == "avatar") "删除这个形象？" else "删除这个声音？",
        description = "将删除「${target?.name.orEmpty()}」。删除后不影响已生成的成片；正在使用时将切回默认选项。",
        confirmLabel = "删除",
        danger = true,
        onConfirm = { confirmDelete() },
        onClose = { deleteTarget = null },
    )
}

@Composable
private fun AvatarItem(
    avatar: AvatarOption,
    selected: Boolean,
    onSelect: () -> Unit,
    onDelete: (() -> Unit)? = null,
) {
    Box(Modifier.width(70.dp)) {
        Column(
            modifier = Modifier.fillMaxWidth().clickable(onClick = onSelect),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            Box(
                modifier = Modifier
                    .size(58.dp)
                    .clip(CircleShape)
                    .background(Brush.linearGradient(listOf(Color(avatar.from), Color(avatar.to))))
                    .then(if (selected) Modifier.border(2.dp, LmColors.Primary, CircleShape) else Modifier),
                contentAlignment = Alignment.Center,
            ) {
                Text(avatar.initial, color = Color.White.copy(alpha = 0.9f), fontSize = 19.sp, fontWeight = FontWeight.SemiBold)
            }
            Text(
                avatar.name,
                color = LmColors.Ink2,
                fontSize = 11.sp,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
                modifier = Modifier.padding(top = 6.dp),
            )
        }
        if (onDelete != null) {
            Box(
                modifier = Modifier
                    .align(Alignment.TopEnd)
                    .offset(x = (-2).dp, y = (-4).dp)
                    .size(20.dp)
                    .clip(CircleShape)
                    .background(LmColors.Surface3)
                    .clickable(onClick = onDelete),
                contentAlignment = Alignment.Center,
            ) {
                Icon(Icons.Default.Close, contentDescription = "删除${avatar.name}", tint = LmColors.Ink2, modifier = Modifier.size(11.dp))
            }
        }
    }
}

@Composable
private fun UploadAvatarItem(onClick: () -> Unit) {
    Column(
        modifier = Modifier.width(70.dp).clickable(onClick = onClick),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        Box(
            modifier = Modifier
                .size(58.dp)
                .clip(CircleShape)
                .dashedBorder(LmColors.LineStrong, 29.dp),
            contentAlignment = Alignment.Center,
        ) {
            Text("＋", color = LmColors.Ink3, fontSize = 20.sp)
        }
        Text("上传正脸", color = LmColors.Ink3, fontSize = 11.sp, modifier = Modifier.padding(top = 6.dp))
    }
}

@Composable
private fun VoiceRow(
    voice: DigitalVoice,
    selected: Boolean,
    isMine: Boolean,
    onSelect: () -> Unit,
    onPreview: () -> Unit,
    onDelete: () -> Unit,
) {
    val shape = RoundedCornerShape(13.dp)
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .clip(shape)
            .background(if (selected) LmColors.Primary.copy(alpha = 0.1f) else LmColors.Surface1)
            .border(1.dp, if (selected) LmColors.Primary.copy(alpha = 0.45f) else LmColors.Line, shape)
            .padding(horizontal = 12.dp, vertical = 10.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        Row(
            modifier = Modifier.weight(1f).clickable(onClick = onSelect),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            Box(Modifier.size(36.dp).clip(CircleShape).background(LmColors.Surface2), contentAlignment = Alignment.Center) {
                Icon(Icons.Default.VolumeUp, contentDescription = null, tint = LmColors.Ink2, modifier = Modifier.size(17.dp))
            }
            Column(Modifier.weight(1f)) {
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    Text(
                        voice.name,
                        color = LmColors.Ink1,
                        fontSize = 14.sp,
                        fontWeight = FontWeight.Medium,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.weight(1f, fill = false),
                    )
                    if (selected) Icon(Icons.Default.Check, contentDescription = null, tint = LmColors.Primary, modifier = Modifier.size(14.dp))
                }
                Text(voice.tag, color = LmColors.Ink3, fontSize = 11.5.sp, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.padding(top = 2.dp))
            }
        }
        Box(
            modifier = Modifier.size(32.dp).clip(CircleShape).border(1.dp, LmColors.Line, CircleShape).clickable(onClick = onPreview),
            contentAlignment = Alignment.Center,
        ) {
            Icon(Icons.Default.PlayArrow, contentDescription = "试听${voice.name}", tint = LmColors.Ink2, modifier = Modifier.size(13.dp))
        }
        if (isMine) {
            Box(Modifier.size(32.dp).clip(CircleShape).clickable(onClick = onDelete), contentAlignment = Alignment.Center) {
                Icon(Icons.Default.Delete, contentDescription = "删除${voice.name}", tint = LmColors.Ink3, modifier = Modifier.size(15.dp))
            }
        }
    }
}
