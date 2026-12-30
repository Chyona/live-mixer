package com.yihuijian.mobile.feature.settings

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Link
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.yihuijian.mobile.core.data.Api
import com.yihuijian.mobile.core.ui.ButtonSize
import com.yihuijian.mobile.core.ui.ButtonVariant
import com.yihuijian.mobile.core.ui.LmBottomSheet
import com.yihuijian.mobile.core.ui.LmButton
import com.yihuijian.mobile.core.ui.LmColors
import com.yihuijian.mobile.core.ui.LmMono

private val STEPS = listOf(
    "在浏览器打开 jcaigc.cn 并登录",
    "进入控制台查看并复制 API 密钥",
    "返回宜慧剪，粘贴密钥后保存",
)

@Composable
fun GetKeySheet(open: Boolean, onClose: () -> Unit) {
    LmBottomSheet(
        open = open,
        onClose = onClose,
        title = "获取密钥",
        footer = {
            LmButton("我知道了", onClose, Modifier.fillMaxWidth())
        },
    ) {
        Column(verticalArrangement = Arrangement.spacedBy(16.dp), modifier = Modifier.padding(bottom = 8.dp)) {
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .clip(RoundedCornerShape(12.dp))
                    .background(LmColors.Surface2.copy(alpha = 0.6f))
                    .padding(horizontal = 14.dp, vertical = 12.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Box(
                    modifier = Modifier
                        .size(40.dp)
                        .clip(RoundedCornerShape(11.dp))
                        .background(LmColors.PrimarySoft),
                    contentAlignment = Alignment.Center,
                ) {
                    Icon(Icons.Default.Link, contentDescription = null, tint = LmColors.Primary, modifier = Modifier.size(19.dp))
                }
                Spacer(Modifier.width(12.dp))
                Column {
                    Text(Api.KEY_URL, color = LmColors.Ink1, fontSize = 14.sp, fontWeight = FontWeight.Medium)
                    Text("登录后在控制台查看你的 API 密钥", color = LmColors.Ink3, fontSize = 12.sp, modifier = Modifier.padding(top = 2.dp))
                }
            }
            Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                STEPS.forEachIndexed { index, step ->
                    Row(verticalAlignment = Alignment.Top) {
                        Box(
                            modifier = Modifier
                                .size(20.dp)
                                .clip(CircleShape)
                                .background(LmColors.PrimarySoft),
                            contentAlignment = Alignment.Center,
                        ) {
                            Text(
                                "${index + 1}",
                                color = LmColors.Primary,
                                fontSize = 11.sp,
                                fontFamily = LmMono,
                                fontWeight = FontWeight.SemiBold,
                            )
                        }
                        Spacer(Modifier.width(10.dp))
                        Text(step, color = LmColors.Ink2, fontSize = 13.sp, lineHeight = 20.sp)
                    }
                }
            }
            Text(
                "密钥仅保存在本机，用于鉴权调用官方网关，不会上传到其它服务。",
                color = LmColors.Ink3,
                fontSize = 12.sp,
                lineHeight = 18.sp,
            )
        }
    }
}
