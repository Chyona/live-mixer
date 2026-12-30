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
import androidx.compose.foundation.layout.aspectRatio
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
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Image
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Search
import androidx.compose.material.icons.filled.Videocam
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
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.yihuijian.mobile.core.data.AppController
import com.yihuijian.mobile.core.data.Covers
import com.yihuijian.mobile.core.data.MixcutVoice
import com.yihuijian.mobile.core.data.MockData
import com.yihuijian.mobile.core.data.OutputSpec
import com.yihuijian.mobile.core.data.Route
import com.yihuijian.mobile.core.data.TaskType
import com.yihuijian.mobile.core.ui.ButtonSize
import com.yihuijian.mobile.core.ui.ButtonVariant
import com.yihuijian.mobile.core.ui.LmBottomSheet
import com.yihuijian.mobile.core.ui.LmButton
import com.yihuijian.mobile.core.ui.LmCard
import com.yihuijian.mobile.core.ui.LmColors
import com.yihuijian.mobile.core.ui.LmConfirmSheet
import com.yihuijian.mobile.core.ui.LmCoverGradient
import com.yihuijian.mobile.core.ui.LmFilterChip
import com.yihuijian.mobile.core.ui.LmHorizontalDivider
import com.yihuijian.mobile.core.ui.LmNavBar
import com.yihuijian.mobile.core.ui.LmSegmented
import com.yihuijian.mobile.core.ui.LmTextField
import com.yihuijian.mobile.core.ui.SectionHeader
import com.yihuijian.mobile.core.ui.dashedBorder
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

private data class MaterialItem(val id: String, val video: Boolean, val tone: Int)
private data class VoicePick(val id: String)

@Composable
fun MixcutScreen(controller: AppController) {
    val scope = rememberCoroutineScope()
    var materials by remember { mutableStateOf(listOf<MaterialItem>()) }
    var prompt by remember { mutableStateOf("") }
    var style by remember { mutableStateOf("种草") }
    var copy by remember { mutableStateOf("") }
    var copyEdited by remember { mutableStateOf(false) }
    var generatingCopy by remember { mutableStateOf(false) }

    var voiceId by remember { mutableStateOf("mc1") }
    var voiceOpen by remember { mutableStateOf(false) }
    var voiceSearch by remember { mutableStateOf("") }
    var voiceLang by remember { mutableStateOf("全部") }

    var overwriteOpen by remember { mutableStateOf(false) }
    var clearOpen by remember { mutableStateOf(false) }

    val voice = MockData.mixcutVoices.firstOrNull { it.id == voiceId } ?: MockData.mixcutVoices.first()
    val ready = materials.isNotEmpty() && copy.trim().isNotEmpty()
    val status = when {
        materials.isEmpty() -> "还差一步：添加素材"
        copy.trim().isEmpty() -> "还差一步：生成文案"
        else -> "准备就绪，可以开始一键成片"
    }
    val filteredVoices = MockData.mixcutVoices.filter { item ->
        if (voiceLang != "全部" && item.lang != voiceLang) return@filter false
        val query = voiceSearch.trim().lowercase()
        query.isEmpty() || item.name.lowercase().contains(query) || item.scene.lowercase().contains(query) || item.id.lowercase().contains(query)
    }

    fun addMaterial() {
        if (materials.size >= 24) return
        val index = materials.size
        materials = materials + MaterialItem(
            id = "mm-${System.currentTimeMillis()}-$index",
            video = index % 2 == 0,
            tone = index % Covers.gradients.size,
        )
    }

    fun addSampleMaterials() {
        val now = System.currentTimeMillis()
        materials = List(13) { index ->
            MaterialItem("sample-$index-$now", index < 4, index % Covers.gradients.size)
        }
        controller.showToast("已添加 13 个示例素材（4 视频 + 9 图片）")
    }

    fun removeMaterial(id: String) {
        if (materials.size <= 1) {
            clearOpen = true
            return
        }
        materials = materials.filterNot { it.id == id }
    }

    fun runGenerate() {
        if (generatingCopy) return
        generatingCopy = true
        scope.launch {
            delay(1100)
            copy = MockData.copyByStyle.getValue(style)
            copyEdited = false
            generatingCopy = false
            controller.showToast("文案已生成")
        }
    }

    fun requestGenerate() {
        if (prompt.trim().isEmpty()) {
            controller.showToast("请先输入文案提示词")
            return
        }
        if (copy.trim().isNotEmpty() && copyEdited) {
            overwriteOpen = true
            return
        }
        runGenerate()
    }

    fun requestRegenerate() {
        if (copyEdited) {
            overwriteOpen = true
            return
        }
        runGenerate()
    }

    fun start() {
        if (!ready) return
        val taskId = controller.startCreationTask(
            type = TaskType.Mixcut,
            title = "智能混剪 · 口播文案",
            subtitle = "${materials.size} 个素材 · ${voice.name}",
        )
        controller.push(Route.Progress(taskId))
    }

    Column(Modifier.fillMaxSize()) {
        LmNavBar(title = "智能混剪", onBack = controller::pop)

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
                "添加视频或图片素材，输入文案提示词生成口播文案，选择音色后一键生成${OutputSpec.LABEL}成片。",
                color = LmColors.Ink3,
                fontSize = 13.sp,
                lineHeight = 20.sp,
            )

            Column {
                SectionHeader(
                    title = "素材",
                    action = if (materials.isNotEmpty()) {
                        { Text("${materials.size} 个 · 最多 24 个", color = LmColors.Ink3, fontSize = 13.sp) }
                    } else {
                        null
                    },
                )
                if (materials.isEmpty()) {
                    Column(
                        modifier = Modifier
                            .fillMaxWidth()
                            .clip(RoundedCornerShape(14.dp))
                            .dashedBorder(LmColors.LineStrong, 14.dp)
                            .padding(horizontal = 16.dp, vertical = 24.dp),
                        horizontalAlignment = Alignment.CenterHorizontally,
                    ) {
                        Box(Modifier.size(44.dp).clip(CircleShape).background(LmColors.Surface2), contentAlignment = Alignment.Center) {
                            Icon(Icons.Default.Image, contentDescription = null, tint = LmColors.Ink3, modifier = Modifier.size(22.dp))
                        }
                        Text("添加视频或图片素材", color = LmColors.Ink1, fontSize = 14.sp, fontWeight = FontWeight.Medium, modifier = Modifier.padding(top = 8.dp))
                        Text(
                            "支持一次多选并混合上传 MP4 / MOV / JPG / PNG，至少添加 1 个素材。",
                            color = LmColors.Ink3,
                            fontSize = 12.sp,
                            lineHeight = 18.sp,
                            modifier = Modifier.padding(top = 4.dp),
                        )
                        Row(Modifier.padding(top = 12.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            LmButton("添加素材", { addMaterial() }, variant = ButtonVariant.Secondary, size = ButtonSize.Md, icon = Icons.Default.Add)
                            LmButton("用示例素材试剪", { addSampleMaterials() }, variant = ButtonVariant.Ghost, size = ButtonSize.Md)
                        }
                    }
                } else {
                    val tiles: List<MaterialItem?> = materials + if (materials.size < 24) listOf(null) else emptyList()
                    Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                        tiles.chunked(3).forEach { rowItems ->
                            Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                                rowItems.forEach { item ->
                                    if (item == null) {
                                        MixcutAddTile(Modifier.weight(1f)) { addMaterial() }
                                    } else {
                                        MixcutMaterialTile(item, Modifier.weight(1f)) { removeMaterial(item.id) }
                                    }
                                }
                                repeat(3 - rowItems.size) { Spacer(Modifier.weight(1f)) }
                            }
                        }
                    }
                }
            }

            Column {
                SectionHeader(title = "文案")
                LmCard(modifier = Modifier.fillMaxWidth()) {
                    Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                        Column {
                            Text("文案提示词", color = LmColors.Ink3, fontSize = 12.sp, modifier = Modifier.padding(bottom = 6.dp))
                            LmTextField(
                                value = prompt,
                                onValueChange = { prompt = it },
                                placeholder = "输入主题或粘贴原始文案，例如：双十二数码好物推荐",
                                modifier = Modifier.fillMaxWidth(),
                                singleLine = false,
                                minHeight = 76.dp,
                                textStyle = androidx.compose.ui.text.TextStyle(fontSize = 14.sp, lineHeight = 20.sp),
                            )
                        }
                        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            LmSegmented(
                                options = listOf("种草" to "种草", "评测" to "评测", "故事" to "故事"),
                                value = style,
                                onChange = { style = it },
                                modifier = Modifier.weight(1f),
                            )
                            LmButton(
                                text = if (generatingCopy) "生成中" else "生成文案",
                                onClick = { requestGenerate() },
                                variant = ButtonVariant.Ai,
                                size = ButtonSize.Md,
                                enabled = !generatingCopy,
                                icon = Icons.Default.AutoAwesome,
                            )
                        }
                        LmHorizontalDivider()
                        Column {
                            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
                                Text(
                                    "口播文案${if (copyEdited) " · 已手动修改" else ""}",
                                    color = LmColors.Ink3,
                                    fontSize = 12.sp,
                                    modifier = Modifier.padding(bottom = 6.dp),
                                )
                                if (copy.isNotEmpty()) {
                                    Text(
                                        "换一版",
                                        color = LmColors.Primary,
                                        fontSize = 12.sp,
                                        fontWeight = FontWeight.Medium,
                                        modifier = Modifier.clickable { requestRegenerate() },
                                    )
                                }
                            }
                            when {
                                generatingCopy -> Column(
                                    modifier = Modifier
                                        .fillMaxWidth()
                                        .clip(RoundedCornerShape(12.dp))
                                        .background(LmColors.Surface2.copy(alpha = 0.6f))
                                        .padding(horizontal = 14.dp, vertical = 16.dp),
                                    verticalArrangement = Arrangement.spacedBy(8.dp),
                                ) {
                                    listOf(1f, 0.92f, 0.86f, 0.6f).forEach { fraction ->
                                        Box(Modifier.fillMaxWidth(fraction).height(14.dp).clip(CircleShape).background(LmColors.Surface2))
                                    }
                                }

                                copy.isNotEmpty() -> {
                                    LmTextField(
                                        value = copy,
                                        onValueChange = {
                                            copy = it
                                            copyEdited = true
                                        },
                                        placeholder = "",
                                        modifier = Modifier.fillMaxWidth(),
                                        singleLine = false,
                                        minHeight = 132.dp,
                                        textStyle = androidx.compose.ui.text.TextStyle(fontSize = 13.5.sp, lineHeight = 21.sp),
                                    )
                                    Text(
                                        "点击「一键成片」时再自动生成配音并渲染成片 · ${copy.length} 字",
                                        color = LmColors.Ink3,
                                        fontSize = 11.sp,
                                        lineHeight = 16.sp,
                                        modifier = Modifier.padding(top = 6.dp),
                                    )
                                }

                                else -> Text(
                                    "点击「生成文案」后按提示词与风格撰写口播文案，生成后可继续编辑。",
                                    color = LmColors.Ink3,
                                    fontSize = 12.5.sp,
                                    lineHeight = 19.sp,
                                )
                            }
                        }
                    }
                }
            }

            Column {
                SectionHeader(title = "音色")
                LmCard(modifier = Modifier.fillMaxWidth(), padding = PaddingValues(0.dp)) {
                    Row(
                        modifier = Modifier.fillMaxWidth().clickable { voiceOpen = true }.padding(16.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(12.dp),
                    ) {
                        Box(Modifier.size(40.dp).clip(CircleShape).background(LmColors.Surface2), contentAlignment = Alignment.Center) {
                            Icon(Icons.Default.VolumeUp, contentDescription = null, tint = LmColors.Ink2, modifier = Modifier.size(19.dp))
                        }
                        Column(Modifier.weight(1f)) {
                            Text(voice.name, color = LmColors.Ink1, fontSize = 14.sp, fontWeight = FontWeight.Medium)
                            Text("${voice.lang} · ${voice.gender} · ${voice.scene}", color = LmColors.Ink3, fontSize = 11.5.sp, modifier = Modifier.padding(top = 2.dp))
                        }
                        Text("更换", color = LmColors.Primary, fontSize = 13.sp, fontWeight = FontWeight.Medium)
                    }
                }
            }

            Column {
                SectionHeader(title = "成片输出")
                LmCard(modifier = Modifier.fillMaxWidth()) {
                    Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                        listOf(
                            "成片画幅：${OutputSpec.LABEL}（${OutputSpec.RESOLUTION}），素材自动裁切与构图",
                            "导出格式：MP4 成片（保存到相册 / 分享）",
                            "智能字幕 · 关键词高亮",
                            "卡点音效 · 情绪 BGM（人声闪避）",
                            "按文案语义自动挑选素材镜头",
                        ).forEach { line ->
                            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                Icon(Icons.Default.Check, contentDescription = null, tint = LmColors.Success, modifier = Modifier.padding(top = 2.dp).size(14.dp))
                                Text(line, color = LmColors.Ink2, fontSize = 13.sp, lineHeight = 19.sp)
                            }
                        }
                    }
                }
            }
        }

        StickyActionBar(
            status = status,
            ready = ready,
            buttonText = "一键成片",
            icon = Icons.Default.AutoAwesome,
            onClick = { start() },
        )
    }

    LmBottomSheet(open = voiceOpen, onClose = { voiceOpen = false }, title = "音色库") {
        LmTextField(
            value = voiceSearch,
            onValueChange = { voiceSearch = it },
            placeholder = "按名称 / 场景 / 音色 ID 搜索",
            modifier = Modifier.fillMaxWidth(),
            leadingIcon = Icons.Default.Search,
        )
        Row(
            modifier = Modifier.padding(top = 12.dp, bottom = 12.dp),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            listOf("全部", "中文", "外语").forEach { lang ->
                LmFilterChip(lang, voiceLang == lang) { voiceLang = lang }
            }
        }
        Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
            if (filteredVoices.isEmpty()) {
                Text(
                    "没有匹配的音色",
                    color = LmColors.Ink3,
                    fontSize = 13.sp,
                    modifier = Modifier.fillMaxWidth().padding(vertical = 24.dp),
                    textAlign = androidx.compose.ui.text.style.TextAlign.Center,
                )
            } else {
                filteredVoices.forEach { item ->
                    VoicePickerRow(
                        item = item,
                        selected = item.id == voiceId,
                        onSelect = {
                            voiceId = item.id
                            voiceOpen = false
                            controller.showToast("已选择「${item.name}」")
                        },
                        onPreview = { controller.showToast("正在试听「${item.name}」") },
                    )
                }
            }
        }
    }

    LmConfirmSheet(
        open = overwriteOpen,
        title = "覆盖当前文案？",
        description = "你手动修改过口播文案，重新生成会覆盖当前内容。",
        confirmLabel = "重新生成",
        onConfirm = { runGenerate() },
        onClose = { overwriteOpen = false },
    )

    LmConfirmSheet(
        open = clearOpen,
        title = "移除全部素材？",
        description = "移除后已生成的文案也会一并重置。",
        confirmLabel = "移除全部",
        danger = true,
        onConfirm = {
            materials = emptyList()
            copy = ""
            copyEdited = false
            controller.showToast("已移除全部素材")
        },
        onClose = { clearOpen = false },
    )
}

@Composable
private fun MixcutMaterialTile(item: MaterialItem, modifier: Modifier = Modifier, onRemove: () -> Unit) {
    LmCoverGradient(
        index = item.tone,
        modifier = modifier.aspectRatio(1f).clip(RoundedCornerShape(10.dp)).border(1.dp, LmColors.Line, RoundedCornerShape(10.dp)),
    ) {
        Icon(
            if (item.video) Icons.Default.Videocam else Icons.Default.Image,
            contentDescription = null,
            tint = Color.White.copy(alpha = 0.6f),
            modifier = Modifier.align(Alignment.Center).size(20.dp),
        )
        Box(
            modifier = Modifier
                .align(Alignment.BottomStart)
                .padding(4.dp)
                .clip(RoundedCornerShape(4.dp))
                .background(Color.Black.copy(alpha = 0.45f))
                .padding(horizontal = 4.dp, vertical = 2.dp),
        ) {
            Text(if (item.video) "视频" else "图片", color = Color.White.copy(alpha = 0.85f), fontSize = 9.5.sp)
        }
        Box(
            modifier = Modifier
                .align(Alignment.TopEnd)
                .padding(4.dp)
                .size(24.dp)
                .clip(CircleShape)
                .background(Color.Black.copy(alpha = 0.55f))
                .clickable(onClick = onRemove),
            contentAlignment = Alignment.Center,
        ) {
            Icon(Icons.Default.Close, contentDescription = "移除素材", tint = Color.White, modifier = Modifier.size(12.dp))
        }
    }
}

@Composable
private fun MixcutAddTile(modifier: Modifier = Modifier, onClick: () -> Unit) {
    Column(
        modifier = modifier
            .aspectRatio(1f)
            .clip(RoundedCornerShape(10.dp))
            .dashedBorder(LmColors.LineStrong, 10.dp)
            .clickable(onClick = onClick),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.Center,
    ) {
        Icon(Icons.Default.Add, contentDescription = null, tint = LmColors.Ink3, modifier = Modifier.size(20.dp))
        Text("添加素材", color = LmColors.Ink3, fontSize = 11.sp, modifier = Modifier.padding(top = 4.dp))
    }
}

@Composable
private fun VoicePickerRow(item: MixcutVoice, selected: Boolean, onSelect: () -> Unit, onPreview: () -> Unit) {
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
                        item.name,
                        color = LmColors.Ink1,
                        fontSize = 14.sp,
                        fontWeight = FontWeight.Medium,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.weight(1f, fill = false),
                    )
                    if (selected) Icon(Icons.Default.Check, contentDescription = null, tint = LmColors.Primary, modifier = Modifier.size(14.dp))
                }
                Text(
                    "${item.lang} · ${item.gender} · ${item.scene}",
                    color = LmColors.Ink3,
                    fontSize = 11.5.sp,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.padding(top = 2.dp),
                )
            }
        }
        Box(
            modifier = Modifier.size(32.dp).clip(CircleShape).border(1.dp, LmColors.Line, CircleShape).clickable(onClick = onPreview),
            contentAlignment = Alignment.Center,
        ) {
            Icon(Icons.Default.PlayArrow, contentDescription = "试听${item.name}", tint = LmColors.Ink2, modifier = Modifier.size(13.dp))
        }
    }
}
