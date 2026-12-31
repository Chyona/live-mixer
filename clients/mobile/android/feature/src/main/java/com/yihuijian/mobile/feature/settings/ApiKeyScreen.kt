package com.yihuijian.mobile.feature.settings

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.AutoAwesome
import androidx.compose.material.icons.filled.ContentCut
import androidx.compose.material.icons.filled.Face
import androidx.compose.material.icons.filled.Link
import androidx.compose.material.icons.filled.Mic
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
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.yihuijian.mobile.core.data.AppController
import com.yihuijian.mobile.core.ui.ButtonSize
import com.yihuijian.mobile.core.ui.LmButton
import com.yihuijian.mobile.core.ui.LmColors
import com.yihuijian.mobile.core.ui.LmTextField
import com.yihuijian.mobile.core.ui.R as UiR
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlin.math.roundToInt

private data class FeatureBadge(val icon: ImageVector, val label: String, val tint: Color)

private val FEATURES = listOf(
    FeatureBadge(Icons.Default.AutoAwesome, "直播切片", LmColors.Primary),
    FeatureBadge(Icons.Default.Mic, "智能口播", LmColors.Success),
    FeatureBadge(Icons.Default.Face, "数字人口播", LmColors.Ai),
    FeatureBadge(Icons.Default.ContentCut, "智能混剪", LmColors.Primary),
)

@Composable
fun ApiKeyScreen(controller: AppController) {
    val scope = rememberCoroutineScope()
    var key by remember { mutableStateOf("") }
    var error by remember { mutableStateOf(false) }
    var nudge by remember { mutableIntStateOf(0) }
    var saving by remember { mutableStateOf(false) }
    var getKeyOpen by remember { mutableStateOf(false) }

    val shake = remember { Animatable(0f) }
    val density = LocalDensity.current.density
    LaunchedEffect(nudge) {
        if (nudge > 0) {
            listOf(-4f, 4f, -3f, 3f, 0f).forEach {
                shake.animateTo(it, tween(60))
            }
        }
    }

    fun submit() {
        if (saving) return
        val trimmed = key.trim()
        if (trimmed.isEmpty()) {
            error = true
            nudge += 1
            controller.showToast("请输入 API 密钥")
            return
        }
        error = false
        saving = true
        scope.launch {
            val message = try {
                controller.verifyApiKey(trimmed)
            } catch (e: Exception) {
                "连接失败：${e.message ?: "网络错误"}"
            }
            saving = false
            if (message != null) {
                error = true
                nudge += 1
                controller.showToast(message)
            } else {
                controller.saveApiKey(trimmed)
                controller.showToast("API 密钥已保存，欢迎使用宜慧剪")
            }
        }
    }

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(LmColors.Window)
            .drawBehind {
                drawRect(
                    Brush.radialGradient(
                        colors = listOf(LmColors.Primary.copy(alpha = 0.18f), Color.Transparent),
                        center = Offset(size.width / 2f, 0f),
                        radius = size.width * 0.95f,
                    ),
                )
                drawRect(
                    Brush.radialGradient(
                        colors = listOf(LmColors.Ai.copy(alpha = 0.06f), Color.Transparent),
                        center = Offset(0f, size.height),
                        radius = size.width * 0.85f,
                    ),
                )
            },
    ) {
        Column(Modifier.fillMaxSize()) {
            BoxWithConstraints(Modifier.weight(1f).fillMaxWidth()) {
                val minHeight = maxHeight
                Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .verticalScroll(rememberScrollState())
                        .heightIn(min = minHeight)
                        .padding(horizontal = 24.dp, vertical = 32.dp),
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.Center,
                ) {
                    Image(
                        painter = painterResource(UiR.drawable.logo),
                        contentDescription = "宜慧剪",
                        contentScale = ContentScale.Crop,
                        modifier = Modifier
                            .size(76.dp)
                            .clip(RoundedCornerShape(22.dp))
                            .border(1.dp, Color.White.copy(alpha = 0.1f), RoundedCornerShape(22.dp)),
                    )
                    Spacer(Modifier.height(20.dp))
                    Text(
                        "宜慧剪",
                        color = LmColors.Ink1,
                        fontSize = 28.sp,
                        lineHeight = 36.sp,
                        fontWeight = FontWeight.Bold,
                        letterSpacing = 2.2.sp,
                    )
                    Text("直播切片工作台", color = LmColors.Ink2, fontSize = 14.sp, modifier = Modifier.padding(top = 6.dp))

                    Column(
                        modifier = Modifier.padding(top = 28.dp),
                        verticalArrangement = Arrangement.spacedBy(8.dp),
                        horizontalAlignment = Alignment.CenterHorizontally,
                    ) {
                        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            FEATURES.take(2).forEach { FeaturePill(it) }
                        }
                        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            FEATURES.drop(2).forEach { FeaturePill(it) }
                        }
                    }

                    Text(
                        "无需登录 · 配置 API 密钥即可开始创作\n统一导出 9:16 竖屏成片",
                        color = LmColors.Ink3,
                        fontSize = 12.5.sp,
                        lineHeight = 20.sp,
                        textAlign = TextAlign.Center,
                        modifier = Modifier.padding(top = 32.dp),
                    )
                }
            }

            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(start = 20.dp, end = 20.dp, top = 8.dp, bottom = 14.dp),
            ) {
                Row(
                    modifier = Modifier.fillMaxWidth().padding(horizontal = 4.dp, vertical = 4.dp),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Text("API 密钥", color = LmColors.Ink2, fontSize = 12.5.sp, fontWeight = FontWeight.Medium)
                    Row(
                        modifier = Modifier.height(32.dp).clip(CircleShape).clickable { getKeyOpen = true }.padding(horizontal = 8.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(4.dp),
                    ) {
                        Icon(Icons.Default.Link, contentDescription = null, tint = LmColors.Primary, modifier = Modifier.size(13.dp))
                        Text("获取密钥", color = LmColors.Primary, fontSize = 12.5.sp, fontWeight = FontWeight.Medium)
                    }
                }
                Box(
                    modifier = Modifier.offset {
                        IntOffset((shake.value * density).roundToInt(), 0)
                    },
                ) {
                    LmTextField(
                        value = key,
                        onValueChange = {
                            key = it
                            if (error) error = false
                        },
                        placeholder = "sk-...",
                        modifier = Modifier.fillMaxWidth(),
                        isPassword = true,
                        isError = error,
                        textStyle = androidx.compose.ui.text.TextStyle(fontSize = 14.sp, lineHeight = 20.sp),
                        onDone = { submit() },
                    )
                }
                Spacer(Modifier.height(12.dp))
                LmButton(
                    text = if (saving) "验证中…" else "保存并进入",
                    onClick = { submit() },
                    modifier = Modifier.fillMaxWidth(),
                    enabled = !saving,
                    loading = saving,
                )
                Text(
                    "密钥仅保存在本机，用于鉴权调用云端 AI 与 ASR 能力",
                    color = LmColors.Ink3,
                    fontSize = 11.5.sp,
                    textAlign = TextAlign.Center,
                    modifier = Modifier.fillMaxWidth().padding(top = 10.dp),
                )
            }
        }
    }

    GetKeySheet(getKeyOpen) { getKeyOpen = false }
}

@Composable
private fun FeaturePill(badge: FeatureBadge) {
    Row(
        modifier = Modifier
            .height(36.dp)
            .clip(CircleShape)
            .background(Color.White.copy(alpha = 0.04f))
            .border(1.dp, Color.White.copy(alpha = 0.07f), CircleShape)
            .padding(horizontal = 14.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        Icon(badge.icon, contentDescription = null, tint = badge.tint, modifier = Modifier.size(15.dp))
        Text(badge.label, color = LmColors.Ink2, fontSize = 12.5.sp)
    }
}
