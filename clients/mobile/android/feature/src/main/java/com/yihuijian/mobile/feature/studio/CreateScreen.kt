package com.yihuijian.mobile.feature.studio

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.ContentCut
import androidx.compose.material.icons.filled.Face
import androidx.compose.material.icons.filled.KeyboardArrowRight
import androidx.compose.material.icons.filled.Mic
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.yihuijian.mobile.core.data.AppController
import com.yihuijian.mobile.core.data.Route
import com.yihuijian.mobile.core.ui.ButtonSize
import com.yihuijian.mobile.core.ui.LmButton
import com.yihuijian.mobile.core.ui.LmCard
import com.yihuijian.mobile.core.ui.LmColors
import com.yihuijian.mobile.core.ui.LmNavBar

private data class StudioModule(
    val route: Route,
    val title: String,
    val desc: String,
    val steps: List<String>,
    val icon: ImageVector,
    val background: Color,
    val tint: Color,
)

private val MODULES = listOf(
    StudioModule(
        route = Route.Oral,
        title = "智能口播",
        desc = "上传一段真人口播，选择包装模板与声音，一键成片；相关素材可选。",
        steps = listOf("上传口播", "模板与声音", "一键包装"),
        icon = Icons.Default.Mic,
        background = LmColors.PrimarySoft,
        tint = LmColors.Primary,
    ),
    StudioModule(
        route = Route.Digital,
        title = "数字人口播",
        desc = "正脸视频或预置形象 + AI 口播稿 + 声音，生成会说话的数字人成片。",
        steps = listOf("形象与声音", "AI 写口播稿", "生成成片"),
        icon = Icons.Default.Face,
        background = LmColors.SuccessSoft,
        tint = LmColors.Success,
    ),
    StudioModule(
        route = Route.Mixcut,
        title = "智能混剪",
        desc = "多段视频与图片素材，输入文案提示词，自动配音、字幕与镜头匹配。",
        steps = listOf("添加素材", "生成文案", "一键成片"),
        icon = Icons.Default.ContentCut,
        background = LmColors.AiSoft,
        tint = LmColors.Ai,
    ),
)

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun CreateScreen(controller: AppController) {
    Column(Modifier.fillMaxSize()) {
        LmNavBar(title = "创作中心", onBack = controller::pop)
        Column(
            modifier = Modifier
                .weight(1f)
                .fillMaxWidth()
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 16.dp)
                .padding(bottom = 24.dp),
        ) {
            Text(
                "选择一种创作方式，手机也能随时开始；统一输出 9:16 竖屏成片（1080 × 1920），生成完成后成片自动保存并进入作品库。",
                color = LmColors.Ink3,
                fontSize = 13.sp,
                lineHeight = 20.sp,
                modifier = Modifier.padding(top = 4.dp, bottom = 16.dp),
            )
            Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                MODULES.forEach { module ->
                    LmCard(modifier = Modifier.fillMaxWidth()) {
                        Column(verticalArrangement = Arrangement.spacedBy(14.dp)) {
                            Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                                Box(
                                    modifier = Modifier
                                        .size(44.dp)
                                        .clip(RoundedCornerShape(13.dp))
                                        .background(module.background),
                                    contentAlignment = Alignment.Center,
                                ) {
                                    Icon(module.icon, contentDescription = null, tint = module.tint, modifier = Modifier.size(22.dp))
                                }
                                Column(Modifier.weight(1f)) {
                                    Text(module.title, color = LmColors.Ink1, fontSize = 16.sp, fontWeight = FontWeight.SemiBold)
                                    Text(
                                        module.desc,
                                        color = LmColors.Ink3,
                                        fontSize = 12.5.sp,
                                        lineHeight = 19.sp,
                                        modifier = Modifier.padding(top = 4.dp),
                                    )
                                }
                            }
                            FlowRow(
                                horizontalArrangement = Arrangement.spacedBy(6.dp),
                                verticalArrangement = Arrangement.spacedBy(6.dp),
                            ) {
                                module.steps.forEachIndexed { index, step ->
                                    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                                        Box(
                                            modifier = Modifier
                                                .clip(CircleShape)
                                                .background(LmColors.Surface2)
                                                .padding(horizontal = 10.dp, vertical = 4.dp),
                                        ) {
                                            Text("${index + 1} · $step", color = LmColors.Ink2, fontSize = 11.5.sp)
                                        }
                                        if (index < module.steps.lastIndex) {
                                            Icon(
                                                Icons.Default.KeyboardArrowRight,
                                                contentDescription = null,
                                                tint = LmColors.Ink3,
                                                modifier = Modifier.size(12.dp),
                                            )
                                        }
                                    }
                                }
                            }
                            LmButton(
                                text = "开始",
                                onClick = { controller.push(module.route) },
                                modifier = Modifier.fillMaxWidth(),
                                size = ButtonSize.Md,
                            )
                        }
                    }
                }
            }
            Text(
                "直播录制与一键成片在首页 · 直播切片",
                color = LmColors.Ink3,
                fontSize = 12.sp,
                textAlign = TextAlign.Center,
                modifier = Modifier.fillMaxWidth().padding(top = 16.dp),
            )
        }
    }
}
