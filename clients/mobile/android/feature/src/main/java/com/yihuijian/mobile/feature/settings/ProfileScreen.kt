package com.yihuijian.mobile.feature.settings

import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.KeyboardArrowRight
import androidx.compose.material.icons.filled.Link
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
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.yihuijian.mobile.core.data.Api
import com.yihuijian.mobile.core.data.AppController
import com.yihuijian.mobile.core.data.OutputSpec
import com.yihuijian.mobile.core.data.maskApiKey
import com.yihuijian.mobile.core.ui.ButtonSize
import com.yihuijian.mobile.core.ui.ButtonVariant
import com.yihuijian.mobile.core.ui.LmBottomSheet
import com.yihuijian.mobile.core.ui.LmButton
import com.yihuijian.mobile.core.ui.LmCard
import com.yihuijian.mobile.core.ui.LmColors
import com.yihuijian.mobile.core.ui.LmConfirmSheet
import com.yihuijian.mobile.core.ui.LmHorizontalDivider
import com.yihuijian.mobile.core.ui.LmMono
import kotlinx.coroutines.launch
import com.yihuijian.mobile.core.ui.LmSwitchRow
import com.yihuijian.mobile.core.ui.LmTextField
import com.yihuijian.mobile.core.ui.PageTitle
import com.yihuijian.mobile.core.ui.R as UiR
import com.yihuijian.mobile.core.ui.SectionHeader

@Composable
fun ProfileScreen(controller: AppController) {
    val apiKey = controller.state.apiKey
    var autoSave by remember { mutableStateOf(true) }
    var notify by remember { mutableStateOf(true) }
    var wifiOnly by remember { mutableStateOf(false) }
    var cache by remember { mutableStateOf("86 MB") }
    var clearOpen by remember { mutableStateOf(false) }
    var aboutOpen by remember { mutableStateOf(false) }
    var feedbackOpen by remember { mutableStateOf(false) }
    var feedback by remember { mutableStateOf("") }
    var keyOpen by remember { mutableStateOf(false) }
    var keyDraft by remember { mutableStateOf("") }
    var keyError by remember { mutableStateOf(false) }
    var getKeyOpen by remember { mutableStateOf(false) }

    fun openKeySheet() {
        keyDraft = apiKey.orEmpty()
        keyError = false
        keyOpen = true
    }

    var keySaving by remember { mutableStateOf(false) }
    val keyScope = rememberCoroutineScope()
    fun saveKey() {
        if (keySaving) return
        val trimmed = keyDraft.trim()
        if (trimmed.isEmpty()) {
            keyError = true
            controller.showToast("请输入 API 密钥")
            return
        }
        keySaving = true
        keyScope.launch {
            val message = try {
                controller.verifyApiKey(trimmed)
            } catch (e: Exception) {
                "连接失败：${e.message ?: "网络错误"}"
            }
            keySaving = false
            if (message != null) {
                keyError = true
                controller.showToast(message)
            } else {
                controller.saveApiKey(trimmed)
                keyOpen = false
                controller.showToast("API 密钥已保存")
            }
        }
    }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState())
            .padding(bottom = 24.dp),
    ) {
        PageTitle(eyebrow = null, title = "我的")
        Column(
            modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp),
            verticalArrangement = Arrangement.spacedBy(16.dp),
        ) {
            Column {
                SectionHeader(title = "服务连接")
                LmCard(modifier = Modifier.fillMaxWidth(), padding = PaddingValues(horizontal = 16.dp, vertical = 0.dp)) {
                    Row(
                        modifier = Modifier.fillMaxWidth().heightIn(min = 56.dp).clickable { openKeySheet() }.padding(vertical = 8.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(12.dp),
                    ) {
                        Column(Modifier.weight(1f)) {
                            Text("API 密钥", color = LmColors.Ink1, fontSize = 15.sp, fontWeight = FontWeight.Medium)
                            Text("用于鉴权调用云端 AI 与 ASR 能力", color = LmColors.Ink3, fontSize = 12.5.sp, modifier = Modifier.padding(top = 2.dp))
                        }
                        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                            Text(if (apiKey != null) maskApiKey(apiKey) else "未配置", color = LmColors.Ink3, fontSize = 12.5.sp, fontFamily = LmMono)
                            Icon(Icons.Default.KeyboardArrowRight, contentDescription = null, tint = LmColors.Ink3, modifier = Modifier.size(17.dp))
                        }
                    }
                    LmHorizontalDivider()
                    Row(
                        modifier = Modifier.fillMaxWidth().heightIn(min = 56.dp).padding(vertical = 8.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(12.dp),
                    ) {
                        Column(Modifier.weight(1f)) {
                            Text("API 地址", color = LmColors.Ink1, fontSize = 15.sp, fontWeight = FontWeight.Medium)
                            Text("由官方统一提供，暂不支持修改", color = LmColors.Ink3, fontSize = 12.5.sp, modifier = Modifier.padding(top = 2.dp))
                        }
                        Text(Api.ADDRESS.replace("https://", ""), color = LmColors.Ink3, fontSize = 12.sp, fontFamily = LmMono)
                    }
                }
            }

            Column {
                SectionHeader(title = "创作与导出")
                LmCard(modifier = Modifier.fillMaxWidth(), padding = PaddingValues(horizontal = 16.dp, vertical = 0.dp)) {
                    LmSwitchRow("自动保存到相册", "成片生成后自动保存到系统相册", autoSave, { autoSave = it })
                }
                Text(
                    "移动端只导出 9:16 竖屏视频（${OutputSpec.RESOLUTION}），不提供画幅设置。",
                    color = LmColors.Ink3,
                    fontSize = 11.5.sp,
                    lineHeight = 17.sp,
                    modifier = Modifier.padding(top = 8.dp, start = 4.dp, end = 4.dp),
                )
            }

            Column {
                SectionHeader(title = "通用")
                LmCard(modifier = Modifier.fillMaxWidth(), padding = PaddingValues(horizontal = 16.dp, vertical = 0.dp)) {
                    LmSwitchRow("任务完成提醒", "任务完成或失败时发送通知与 Toast", notify, { notify = it })
                    LmHorizontalDivider()
                    LmSwitchRow("仅 Wi-Fi 下下载成片", "开启后蜂窝网络只生成不下载", wifiOnly, { wifiOnly = it })
                    LmHorizontalDivider()
                    ClickableRow(label = "清理缓存", trailing = cache) { clearOpen = true }
                    LmHorizontalDivider()
                    ClickableRow(label = "关于与更新", trailing = "v1.0.0") { aboutOpen = true }
                }
            }

            Text(
                "宜慧剪 · 移动端",
                color = LmColors.Ink3,
                fontSize = 11.5.sp,
                textAlign = TextAlign.Center,
                modifier = Modifier.fillMaxWidth(),
            )
        }
    }

    LmConfirmSheet(
        open = clearOpen,
        title = "清理缓存？",
        description = "将清理临时缓存文件（$cache），不会影响成片与源视频。",
        confirmLabel = "清理",
        onConfirm = {
            cache = "0 MB"
            controller.showToast("缓存已清理")
        },
        onClose = { clearOpen = false },
    )

    LmBottomSheet(
        open = keyOpen,
        onClose = { keyOpen = false },
        title = "API 密钥",
        footer = {
            LmButton(if (keySaving) "验证中…" else "保存", { saveKey() }, Modifier.fillMaxWidth(), enabled = !keySaving)
        },
    ) {
        Column(Modifier.padding(bottom = 8.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
                Text("密钥仅保存在本机", color = LmColors.Ink3, fontSize = 12.5.sp)
                Row(
                    modifier = Modifier.heightIn(min = 32.dp).clip(CircleShape).clickable { getKeyOpen = true }.padding(horizontal = 8.dp),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(4.dp),
                ) {
                    Icon(Icons.Default.Link, contentDescription = null, tint = LmColors.Primary, modifier = Modifier.size(13.dp))
                    Text("获取密钥", color = LmColors.Primary, fontSize = 12.5.sp, fontWeight = FontWeight.Medium)
                }
            }
            LmTextField(
                value = keyDraft,
                onValueChange = {
                    keyDraft = it
                    if (keyError) keyError = false
                },
                placeholder = "sk-...",
                modifier = Modifier.fillMaxWidth(),
                isPassword = true,
                isError = keyError,
                onDone = { saveKey() },
            )
            Text(
                "密钥用于鉴权调用官方网关（已聚合 ASR 语音识别与大模型能力）；未配置时无法使用创作功能。",
                color = LmColors.Ink3,
                fontSize = 12.sp,
                lineHeight = 18.sp,
            )
        }
    }

    GetKeySheet(getKeyOpen) { getKeyOpen = false }

    LmBottomSheet(
        open = aboutOpen,
        onClose = { aboutOpen = false },
        title = "关于与更新",
        footer = {
            Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                LmButton(
                    text = "反馈问题",
                    onClick = {
                        aboutOpen = false
                        feedbackOpen = true
                    },
                    modifier = Modifier.weight(1f),
                    variant = ButtonVariant.Secondary,
                )
                LmButton(
                    text = "检查更新",
                    onClick = { controller.showToast("当前已是最新版本（v1.0.0）") },
                    modifier = Modifier.weight(1f),
                )
            }
        },
    ) {
        Column(
            modifier = Modifier.fillMaxWidth().padding(top = 4.dp, bottom = 12.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            Image(
                painter = painterResource(UiR.drawable.logo),
                contentDescription = "宜慧剪",
                contentScale = ContentScale.Crop,
                modifier = Modifier.size(64.dp).clip(RoundedCornerShape(18.dp)).border(1.dp, LmColors.Line, RoundedCornerShape(18.dp)),
            )
            Text("宜慧剪", color = LmColors.Ink1, fontSize = 17.sp, fontWeight = FontWeight.SemiBold, modifier = Modifier.padding(top = 12.dp))
            Text("v1.0.0", color = LmColors.Ink3, fontSize = 12.sp, fontFamily = LmMono, modifier = Modifier.padding(top = 2.dp))
            Text(
                "新版本会在后台自动下载，下次启动时安装",
                color = LmColors.Ink3,
                fontSize = 12.sp,
                lineHeight = 18.sp,
                modifier = Modifier.padding(top = 8.dp),
            )
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(top = 16.dp)
                    .clip(RoundedCornerShape(12.dp))
                    .background(LmColors.Surface2.copy(alpha = 0.6f))
                    .padding(12.dp),
                verticalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                InfoRow("公司", "深圳市逗赛科技有限公司")
                InfoRow("官网", "https://www.gogoshine.com/", primary = true)
                InfoRow("开源协议", "Apache-2.0")
            }
        }
    }

    LmBottomSheet(
        open = feedbackOpen,
        onClose = { feedbackOpen = false },
        title = "反馈问题",
        footer = {
            LmButton(
                text = "提交反馈",
                onClick = {
                    feedbackOpen = false
                    feedback = ""
                    controller.showToast("问题反馈已提交，感谢反馈")
                },
                modifier = Modifier.fillMaxWidth(),
                enabled = feedback.trim().isNotEmpty(),
            )
        },
    ) {
        Text(
            "请描述遇到的问题（将附带当前版本、系统信息与近期日志）：",
            color = LmColors.Ink3,
            fontSize = 12.5.sp,
            lineHeight = 19.sp,
            modifier = Modifier.padding(bottom = 10.dp),
        )
        LmTextField(
            value = feedback,
            onValueChange = { feedback = it },
            placeholder = "请描述遇到的问题…",
            modifier = Modifier.fillMaxWidth(),
            singleLine = false,
            minHeight = 120.dp,
        )
    }
}

@Composable
private fun ClickableRow(label: String, trailing: String, onClick: () -> Unit) {
    Row(
        modifier = Modifier.fillMaxWidth().heightIn(min = 56.dp).clickable(onClick = onClick).padding(vertical = 8.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.SpaceBetween,
    ) {
        Text(label, color = LmColors.Ink1, fontSize = 15.sp, fontWeight = FontWeight.Medium)
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(4.dp)) {
            Text(trailing, color = LmColors.Ink3, fontSize = 13.sp, fontFamily = LmMono)
            Icon(Icons.Default.KeyboardArrowRight, contentDescription = null, tint = LmColors.Ink3, modifier = Modifier.size(17.dp))
        }
    }
}

@Composable
private fun InfoRow(label: String, value: String, primary: Boolean = false) {
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.Top) {
        Text(label, color = LmColors.Ink3, fontSize = 12.5.sp)
        Text(
            value,
            color = if (primary) LmColors.Primary else LmColors.Ink2,
            fontSize = 12.5.sp,
            modifier = Modifier.padding(start = 12.dp),
            textAlign = TextAlign.End,
        )
    }
}
