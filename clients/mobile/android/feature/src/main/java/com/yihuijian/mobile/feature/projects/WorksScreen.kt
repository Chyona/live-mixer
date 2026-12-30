package com.yihuijian.mobile.feature.projects

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.SmartDisplay
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.yihuijian.mobile.core.data.AppController
import com.yihuijian.mobile.core.data.Route
import com.yihuijian.mobile.core.data.Work
import com.yihuijian.mobile.core.data.formatClock
import com.yihuijian.mobile.core.data.formatRelative
import com.yihuijian.mobile.core.ui.ButtonSize
import com.yihuijian.mobile.core.ui.EmptyState
import com.yihuijian.mobile.core.ui.LmButton
import com.yihuijian.mobile.core.ui.LmColors
import com.yihuijian.mobile.core.ui.LmCoverGradient
import com.yihuijian.mobile.core.ui.LmMono
import com.yihuijian.mobile.core.ui.PageTitle

@Composable
fun WorksScreen(controller: AppController) {
    val works = controller.state.works
    Column(
        modifier = Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState())
            .padding(bottom = 24.dp),
    ) {
        PageTitle(eyebrow = "${works.size} 个成片 · 自动保存", title = "成片")
        Column(Modifier.fillMaxWidth().padding(horizontal = 16.dp)) {
            if (works.isEmpty()) {
                EmptyState(
                    icon = Icons.Default.SmartDisplay,
                    title = "还没有成片",
                    desc = "完成一次创作后，成片会自动出现在这里。",
                    action = {
                        LmButton("去创作", { controller.push(Route.Create) }, size = ButtonSize.Md)
                    },
                )
            } else {
                Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    works.chunked(2).forEach { rowItems ->
                        Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                            rowItems.forEach { work ->
                                WorkGridCard(
                                    work = work,
                                    modifier = Modifier.weight(1f),
                                    onClick = { controller.push(Route.WorkDetail(work.id)) },
                                )
                            }
                            if (rowItems.size == 1) Spacer(Modifier.weight(1f))
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun WorkGridCard(work: Work, modifier: Modifier = Modifier, onClick: () -> Unit) {
    Column(modifier = modifier.clickable(onClick = onClick)) {
        LmCoverGradient(
            index = work.cover,
            modifier = Modifier.fillMaxWidth().aspectRatio(9f / 16f).clip(RoundedCornerShape(12.dp)).border(1.dp, LmColors.Line, RoundedCornerShape(12.dp)),
        ) {
            Box(
                modifier = Modifier
                    .align(Alignment.TopStart)
                    .padding(8.dp)
                    .clip(CircleShape)
                    .background(Color.Black.copy(alpha = 0.4f))
                    .padding(horizontal = 8.dp, vertical = 2.dp),
            ) {
                Text("成片", color = LmColors.Ink1, fontSize = 10.sp, lineHeight = 14.sp, fontWeight = FontWeight.Medium)
            }
            Box(
                modifier = Modifier.align(Alignment.Center).size(40.dp).clip(CircleShape).background(Color.Black.copy(alpha = 0.35f)),
                contentAlignment = Alignment.Center,
            ) {
                Icon(Icons.Default.PlayArrow, contentDescription = null, tint = Color.White, modifier = Modifier.size(18.dp))
            }
            Text(
                formatClock(work.durationSec),
                color = LmColors.Ink1,
                fontSize = 10.5.sp,
                fontFamily = LmMono,
                modifier = Modifier
                    .align(Alignment.BottomEnd)
                    .padding(8.dp)
                    .clip(RoundedCornerShape(4.dp))
                    .background(Color.Black.copy(alpha = 0.5f))
                    .padding(horizontal = 6.dp, vertical = 2.dp),
            )
        }
        Text(
            work.title,
            color = LmColors.Ink1,
            fontSize = 13.sp,
            lineHeight = 18.sp,
            fontWeight = FontWeight.Medium,
            maxLines = 2,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.padding(top = 8.dp),
        )
        Text(
            "${work.kind.label} · ${formatRelative(work.createdAt)}",
            color = LmColors.Ink3,
            fontSize = 11.sp,
            modifier = Modifier.padding(top = 4.dp),
        )
    }
}
