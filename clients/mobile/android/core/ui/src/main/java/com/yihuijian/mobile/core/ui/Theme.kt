package com.yihuijian.mobile.core.ui

import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Typography
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.sp

object LmColors {
    val Bg0 = Color(0xFF08090D)
    val Window = Color(0xFF101218)
    val Surface1 = Color(0xFF14171F)
    val Surface2 = Color(0xFF1A1E28)
    val Surface3 = Color(0xFF222734)
    val Line = Color(0xFF242938)
    val LineStrong = Color(0xFF343B4E)
    val Ink1 = Color(0xFFE9ECF4)
    val Ink2 = Color(0xFF9BA2B5)
    val Ink3 = Color(0xFF62697E)
    val Primary = Color(0xFF6E8BFF)
    val PrimaryHover = Color(0xFF849CFF)
    val PrimarySoft = Color(0x246E8BFF)
    val Ai = Color(0xFFFFB224)
    val AiSoft = Color(0x21FFB224)
    val Success = Color(0xFF3ECF8E)
    val SuccessSoft = Color(0x213ECF8E)
    val Danger = Color(0xFFF6465D)
    val DangerSoft = Color(0x21F6465D)
    val Warn = Color(0xFFF5A623)
    val AiInk = Color(0xFF1A1204)
}

val LmMono = FontFamily.Monospace

private val LmColorScheme = darkColorScheme(
    primary = LmColors.Primary,
    onPrimary = Color(0xFF0B0C10),
    background = LmColors.Window,
    onBackground = LmColors.Ink1,
    surface = LmColors.Surface1,
    onSurface = LmColors.Ink1,
    surfaceVariant = LmColors.Surface2,
    onSurfaceVariant = LmColors.Ink2,
    outline = LmColors.Line,
    error = LmColors.Danger,
)

private val LmTypography = Typography(
    bodyLarge = TextStyle(fontSize = 15.sp, lineHeight = 22.sp, color = LmColors.Ink1),
    bodyMedium = TextStyle(fontSize = 14.sp, lineHeight = 20.sp, color = LmColors.Ink1),
    bodySmall = TextStyle(fontSize = 12.sp, lineHeight = 18.sp, color = LmColors.Ink3),
)

@Composable
fun YihuijianTheme(content: @Composable () -> Unit) {
    MaterialTheme(
        colorScheme = LmColorScheme,
        typography = LmTypography,
        content = content,
    )
}

object LmType {
    val pageTitle = TextStyle(fontSize = 26.sp, lineHeight = 32.sp, fontWeight = FontWeight.Bold, color = LmColors.Ink1)
    val navTitle = TextStyle(fontSize = 17.sp, lineHeight = 22.sp, fontWeight = FontWeight.SemiBold, color = LmColors.Ink1)
    val sectionTitle = TextStyle(fontSize = 15.sp, lineHeight = 21.sp, fontWeight = FontWeight.SemiBold, color = LmColors.Ink1)
    val body = TextStyle(fontSize = 14.sp, lineHeight = 20.sp, color = LmColors.Ink1)
    val body2 = TextStyle(fontSize = 13.sp, lineHeight = 20.sp, color = LmColors.Ink2)
    val caption = TextStyle(fontSize = 12.sp, lineHeight = 18.sp, color = LmColors.Ink3)
    val small = TextStyle(fontSize = 11.5.sp, lineHeight = 17.sp, color = LmColors.Ink3)
}
