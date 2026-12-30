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
import androidx.compose.material.icons.filled.AutoAwesome
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Image
import androidx.compose.material.icons.filled.Lock
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.UploadFile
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
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.yihuijian.mobile.core.data.AppController
import com.yihuijian.mobile.core.data.Covers
import com.yihuijian.mobile.core.data.MockData
import com.yihuijian.mobile.core.data.OralTemplate
import com.yihuijian.mobile.core.data.OutputSpec
import com.yihuijian.mobile.core.data.Route
import com.yihuijian.mobile.core.ui.ButtonSize
import com.yihuijian.mobile.core.ui.ButtonVariant
import com.yihuijian.mobile.core.ui.LmButton
import com.yihuijian.mobile.core.ui.LmCard
import com.yihuijian.mobile.core.ui.LmColors
import com.yihuijian.mobile.core.ui.LmCoverGradient
import com.yihuijian.mobile.core.ui.LmHorizontalDivider
import com.yihuijian.mobile.core.ui.LmMono
import com.yihuijian.mobile.core.ui.LmNavBar
import com.yihuijian.mobile.core.ui.LmSegmented
import com.yihuijian.mobile.core.ui.LmSwitchRow
import com.yihuijian.mobile.core.ui.LmTextField
import com.yihuijian.mobile.core.ui.SectionHeader
import com.yihuijian.mobile.core.ui.dashedBorder

private data class OralVideo(val name: String, val duration: String)

@Composable
fun OralScreen(controller: AppController) {
    var video by remember { mutableStateOf<OralVideo?>(null) }
    var templateId by remember { mutableStateOf("qingtou") }
    var materials by remember { mutableStateOf(listOf<String>()) }
    var bgm by remember { mutableStateOf(true) }
    var sfx by remember { mutableStateOf(true) }
    var cutBreath by remember { mutableStateOf(true) }
    var extraInstruction by remember { mutableStateOf("") }
    var denoise by remember { mutableStateOf(false) }
    var denoiseLevel by remember { mutableStateOf("标准") }

    fun uploadVideo() {
        video = OralVideo("口播原片_1228.mp4", "01:48")
        controller.showToast("已上传口播视频")
    }

    fun selectTemplate(template: OralTemplate) {
        if (!template.available) {
            controller.showToast("当前版本仅开放『清透讲解』『升学规划』模板，其它模板即将上线")
            return
        }
        templateId = template.id
    }

    fun addMaterial() {
        if (materials.size >= 24) return
        materials = materials + "m-${System.currentTimeMillis()}-${materials.size}"
    }

    fun start() {
        if (video == null) return
        val template = MockData.oralTemplates.firstOrNull { it.id == templateId }
        val taskId = controller.startCreationTask(
            type = com.yihuijian.mobile.core.data.TaskType.Oral,
            title = "智能口播 · 真人口播包装",
            subtitle = "${template?.name ?: "清透讲解"} · ${materials.size} 个相关素材",
        )
        controller.push(Route.Progress(taskId))
    }

    Column(Modifier.fillMaxSize()) {
        LmNavBar(title = "智能口播", onBack = controller::pop)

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
                "上传口播视频，选择包装模板并调整声音，生成 ${OutputSpec.LABEL}成片。",
                color = LmColors.Ink3,
                fontSize = 13.sp,
                lineHeight = 20.sp,
            )

            Column {
                SectionHeader(title = "口播视频")
                if (video == null) {
                    UploadVideoBox(onClick = { uploadVideo() })
                } else {
                    LmCard(modifier = Modifier.fillMaxWidth(), padding = PaddingValues(12.dp)) {
                        Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                            Box(
                                modifier = Modifier
                                    .width(66.dp)
                                    .aspectRatio(9f / 16f)
                                    .clip(RoundedCornerShape(10.dp))
                                    .background(Brush.linearGradient(listOf(Color(0xFF2A3766), Color(0xFF0F1324))))
                                    .clickable { controller.showToast("正在预览口播原片（原型模拟）") },
                                contentAlignment = Alignment.Center,
                            ) {
                                Box(Modifier.size(28.dp).clip(CircleShape).background(Color.Black.copy(alpha = 0.4f)), contentAlignment = Alignment.Center) {
                                    Icon(Icons.Default.PlayArrow, contentDescription = "预览口播原片", tint = Color.White, modifier = Modifier.size(13.dp))
                                }
                            }
                            Column(Modifier.weight(1f).padding(vertical = 2.dp)) {
                                Text(video!!.name, color = LmColors.Ink1, fontSize = 14.sp, fontWeight = FontWeight.Medium, maxLines = 1, overflow = TextOverflow.Ellipsis)
                                Text(video!!.duration, color = LmColors.Ink3, fontSize = 12.sp, fontFamily = LmMono, modifier = Modifier.padding(top = 4.dp))
                                Text(
                                    "成片固定 ${OutputSpec.LABEL}（${OutputSpec.RESOLUTION}），不提供画幅选择",
                                    color = LmColors.Ink3,
                                    fontSize = 11.5.sp,
                                    lineHeight = 17.sp,
                                    modifier = Modifier.padding(top = 4.dp),
                                )
                                Row(Modifier.padding(top = 10.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                    LmButton("替换", { uploadVideo() }, variant = ButtonVariant.Secondary, size = ButtonSize.Sm)
                                    LmButton("移除", { video = null }, variant = ButtonVariant.Ghost, size = ButtonSize.Sm)
                                }
                            }
                        }
                    }
                }
            }

            Column {
                SectionHeader(title = "包装模板", action = { Text("仅开放 2 套", color = LmColors.Ink3, fontSize = 13.sp) })
                Row(
                    modifier = Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()),
                    horizontalArrangement = Arrangement.spacedBy(12.dp),
                ) {
                    MockData.oralTemplates.forEach { template ->
                        TemplateCard(template, selected = template.id == templateId, onClick = { selectTemplate(template) })
                    }
                }
            }

            Column {
                SectionHeader(
                    title = "相关素材（可选）",
                    action = { Text("${materials.size} / 24", color = LmColors.Ink3, fontSize = 13.sp) },
                )
                if (materials.isEmpty()) {
                    AddMaterialBox(onClick = { addMaterial() })
                } else {
                    Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                        materials.chunked(3).forEach { rowItems ->
                            Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                                rowItems.forEachIndexed { index, id ->
                                    MaterialTile(
                                        id = id,
                                        cover = materials.indexOf(id),
                                        modifier = Modifier.weight(1f),
                                        onRemove = { materials = materials.filterNot { it == id } },
                                    )
                                }
                                repeat(3 - rowItems.size) { Spacer(Modifier.weight(1f)) }
                                if (rowItems.size == 3 && materials.size < 24) {
                                    // The add tile occupies the next row below.
                                }
                            }
                        }
                        if (materials.size < 24) {
                            Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                                AddMaterialTile(modifier = Modifier.weight(1f), onClick = { addMaterial() })
                                repeat(2) { Spacer(Modifier.weight(1f)) }
                            }
                        }
                    }
                }
            }

            Column {
                SectionHeader(title = "声音包装")
                LmCard(modifier = Modifier.fillMaxWidth(), padding = PaddingValues(horizontal = 16.dp, vertical = 0.dp)) {
                    LmSwitchRow("BGM", "自动匹配口播节奏的背景音乐", bgm, { bgm = it })
                    LmHorizontalDivider()
                    LmSwitchRow("音效", "转场与关键词提示音效", sfx, { sfx = it })
                    LmHorizontalDivider()
                    LmSwitchRow("剪气口", "删除呼吸声与长停顿，保留 0.4 秒自然换气", cutBreath, { cutBreath = it }) {
                        LmTextField(
                            value = extraInstruction,
                            onValueChange = { extraInstruction = it },
                            placeholder = "额外删除指令（选填）：例如删除语气词、重复的句子或 00:12–00:18",
                            modifier = Modifier.fillMaxWidth(),
                            singleLine = false,
                            minHeight = 72.dp,
                            textStyle = androidx.compose.ui.text.TextStyle(fontSize = 13.sp, lineHeight = 20.sp),
                        )
                    }
                    LmHorizontalDivider()
                    LmSwitchRow("降噪", "抑制环境噪声，人声更清晰", denoise, { denoise = it }) {
                        Box(Modifier.width(210.dp)) {
                            LmSegmented(
                                options = listOf("轻度" to "轻度", "标准" to "标准", "强力" to "强力"),
                                value = denoiseLevel,
                                onChange = { denoiseLevel = it },
                            )
                        }
                    }
                }
                Text(
                    "配置阶段不预测删除数量、片段位置或成片时长，所有处理在点击「一键包装」后执行。",
                    color = LmColors.Ink3,
                    fontSize = 11.5.sp,
                    lineHeight = 17.sp,
                    modifier = Modifier.padding(top = 8.dp),
                )
            }
        }

        StickyActionBar(
            status = if (video != null) "准备就绪，可以开始一键包装" else "还差一步：上传口播视频",
            ready = video != null,
            buttonText = "一键包装",
            icon = Icons.Default.AutoAwesome,
            onClick = { start() },
        )
    }
}

@Composable
private fun UploadVideoBox(onClick: () -> Unit) {
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(16.dp))
            .dashedBorder(LmColors.LineStrong, 16.dp)
            .clickable(onClick = onClick)
            .padding(horizontal = 16.dp, vertical = 28.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        Box(Modifier.size(44.dp).clip(CircleShape).background(LmColors.Surface2), contentAlignment = Alignment.Center) {
            Icon(Icons.Default.UploadFile, contentDescription = null, tint = LmColors.Ink2, modifier = Modifier.size(22.dp))
        }
        Text("上传口播视频", color = LmColors.Ink1, fontSize = 15.sp, fontWeight = FontWeight.Medium, modifier = Modifier.padding(top = 8.dp))
        Text("一段真人口播即可开始；相关素材可按需添加", color = LmColors.Ink3, fontSize = 12.sp, modifier = Modifier.padding(top = 4.dp))
    }
}

@Composable
private fun TemplateCard(template: OralTemplate, selected: Boolean, onClick: () -> Unit) {
    val shape = RoundedCornerShape(12.dp)
    val accent = Color(template.accent)
    Box(
        modifier = Modifier
            .width(118.dp)
            .aspectRatio(9f / 16f)
            .clip(shape)
            .background(Brush.linearGradient(listOf(accent.copy(alpha = 0.2f), Color(0xFF12151F))))
            .border(2.dp, if (selected) LmColors.Primary else LmColors.Line, shape)
            .clickable(onClick = onClick)
            .padding(10.dp),
    ) {
        if (!template.available) {
            Box(Modifier.matchParentSize().background(Color.Black.copy(alpha = 0.28f)))
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
            if (template.available) {
                Box(Modifier.clip(CircleShape).background(Color.Black.copy(alpha = 0.3f)).padding(horizontal = 6.dp, vertical = 2.dp)) {
                    Text("模板", color = Color.White.copy(alpha = 0.85f), fontSize = 9.5.sp)
                }
            } else {
                Row(
                    modifier = Modifier.clip(CircleShape).background(Color.Black.copy(alpha = 0.35f)).padding(horizontal = 6.dp, vertical = 2.dp),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(4.dp),
                ) {
                    Icon(Icons.Default.Lock, contentDescription = null, tint = Color.White.copy(alpha = 0.75f), modifier = Modifier.size(10.dp))
                    Text("即将上线", color = Color.White.copy(alpha = 0.75f), fontSize = 9.5.sp)
                }
            }
            if (selected) {
                Box(Modifier.size(20.dp).clip(CircleShape).background(LmColors.Primary), contentAlignment = Alignment.Center) {
                    Icon(Icons.Default.Check, contentDescription = null, tint = Color(0xFF0B0C10), modifier = Modifier.size(12.dp))
                }
            }
        }
        Text(
            template.name.take(2),
            color = Color.White.copy(alpha = 0.1f),
            fontSize = 26.sp,
            fontWeight = FontWeight.Bold,
            modifier = Modifier.align(Alignment.Center),
        )
        Column(Modifier.align(Alignment.BottomStart)) {
            Text(template.name, color = Color.White.copy(alpha = 0.95f), fontSize = 13.sp, lineHeight = 17.sp, fontWeight = FontWeight.SemiBold)
            Text(template.desc, color = Color.White.copy(alpha = 0.6f), fontSize = 10.5.sp, lineHeight = 14.sp, modifier = Modifier.padding(top = 2.dp))
        }
    }
}

@Composable
private fun AddMaterialBox(onClick: () -> Unit) {
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(14.dp))
            .dashedBorder(LmColors.LineStrong, 14.dp)
            .clickable(onClick = onClick)
            .padding(horizontal = 16.dp, vertical = 24.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        Box(Modifier.size(44.dp).clip(CircleShape).background(LmColors.Surface2), contentAlignment = Alignment.Center) {
            Icon(Icons.Default.Image, contentDescription = null, tint = LmColors.Ink3, modifier = Modifier.size(22.dp))
        }
        Text("添加素材", color = LmColors.Ink1, fontSize = 14.sp, fontWeight = FontWeight.Medium, modifier = Modifier.padding(top = 8.dp))
        Text(
            "可选：上传产品、场景或细节画面，AI 会按口播语义自动插入 B-Roll；不添加也能直接按纯口播成片。",
            color = LmColors.Ink3,
            fontSize = 12.sp,
            lineHeight = 18.sp,
            modifier = Modifier.padding(top = 4.dp),
        )
    }
}

@Composable
private fun MaterialTile(id: String, cover: Int, modifier: Modifier = Modifier, onRemove: () -> Unit) {
    LmCoverGradient(
        index = cover,
        modifier = modifier.aspectRatio(1f).clip(RoundedCornerShape(10.dp)).border(1.dp, LmColors.Line, RoundedCornerShape(10.dp)),
    ) {
        Icon(Icons.Default.Image, contentDescription = null, tint = Color.White.copy(alpha = 0.6f), modifier = Modifier.align(Alignment.Center).size(20.dp))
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
private fun AddMaterialTile(modifier: Modifier = Modifier, onClick: () -> Unit) {
    Column(
        modifier = modifier
            .aspectRatio(1f)
            .clip(RoundedCornerShape(10.dp))
            .dashedBorder(LmColors.LineStrong, 10.dp)
            .clickable(onClick = onClick),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.Center,
    ) {
        Icon(Icons.Default.Image, contentDescription = null, tint = LmColors.Ink3, modifier = Modifier.size(20.dp))
        Text("添加素材", color = LmColors.Ink3, fontSize = 11.sp, modifier = Modifier.padding(top = 4.dp))
    }
}

@Composable
fun StickyActionBar(
    status: String,
    ready: Boolean,
    buttonText: String,
    icon: ImageVector,
    onClick: () -> Unit,
) {
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .background(LmColors.Window.copy(alpha = 0.95f)),
    ) {
        LmHorizontalDivider()
        Column(Modifier.padding(start = 16.dp, end = 16.dp, top = 12.dp, bottom = 12.dp)) {
            Text(
                status,
                color = if (ready) LmColors.Success else LmColors.Ink3,
                fontSize = 12.5.sp,
                fontWeight = if (ready) FontWeight.Medium else FontWeight.Normal,
                modifier = Modifier.padding(bottom = 8.dp),
            )
            LmButton(
                text = buttonText,
                onClick = onClick,
                modifier = Modifier.fillMaxWidth(),
                variant = ButtonVariant.Ai,
                enabled = ready,
                icon = icon,
            )
        }
    }
}
