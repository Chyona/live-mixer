package com.yihuijian.mobile.core.ui

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.animateDpAsState
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInVertically
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsFocusedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.IntrinsicSize
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.KeyboardArrowLeft
import androidx.compose.material.icons.filled.WarningAmber
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.SheetValue
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.rememberModalBottomSheetState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.PathEffect
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.input.VisualTransformation
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.yihuijian.mobile.core.data.Covers
import com.yihuijian.mobile.core.data.Task
import com.yihuijian.mobile.core.data.TaskStatus
import com.yihuijian.mobile.core.data.ToastMessage
import com.yihuijian.mobile.core.data.currentStageIndex

enum class ButtonVariant { Primary, Ai, Secondary, Ghost, Danger, DangerSolid }

enum class ButtonSize(val height: Dp, val radius: Dp, val horizontal: Dp, val fontSize: TextUnit) {
    Lg(48.dp, 12.dp, 16.dp, 15.sp),
    Md(40.dp, 11.dp, 14.dp, 14.sp),
    Sm(32.dp, 9.dp, 12.dp, 13.sp),
}

@Composable
fun LmButton(
    text: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    variant: ButtonVariant = ButtonVariant.Primary,
    size: ButtonSize = ButtonSize.Lg,
    enabled: Boolean = true,
    icon: ImageVector? = null,
    loading: Boolean = false,
) {
    val shape = RoundedCornerShape(size.radius)
    val background = when (variant) {
        ButtonVariant.Primary -> LmColors.Primary
        ButtonVariant.Ai -> LmColors.Ai
        ButtonVariant.Secondary -> LmColors.Surface2
        ButtonVariant.Ghost -> Color.Transparent
        ButtonVariant.Danger -> LmColors.DangerSoft
        ButtonVariant.DangerSolid -> LmColors.Danger
    }
    val contentColor = when (variant) {
        ButtonVariant.Primary -> Color(0xFF0B0C10)
        ButtonVariant.Ai -> LmColors.AiInk
        ButtonVariant.Secondary, ButtonVariant.Ghost -> LmColors.Ink1
        ButtonVariant.Danger -> LmColors.Danger
        ButtonVariant.DangerSolid -> Color.White
    }
    val borderColor = when (variant) {
        ButtonVariant.Secondary -> LmColors.LineStrong
        ButtonVariant.Danger -> LmColors.Danger.copy(alpha = 0.35f)
        else -> null
    }
    val active = enabled && !loading
    var base = modifier
        .height(size.height)
        .alpha(if (enabled) 1f else 0.45f)
        .clip(shape)
        .background(background)
    if (borderColor != null) base = base.border(1.dp, borderColor, shape)
    Row(
        modifier = base.clickable(enabled = active, onClick = onClick).padding(horizontal = size.horizontal),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.Center,
    ) {
        if (loading) {
            CircularProgressIndicator(modifier = Modifier.size(16.dp), strokeWidth = 2.dp, color = contentColor)
            Spacer(Modifier.width(6.dp))
        } else if (icon != null) {
            Icon(icon, contentDescription = null, modifier = Modifier.size(16.dp), tint = contentColor)
            Spacer(Modifier.width(6.dp))
        }
        Text(
            text = text,
            color = contentColor,
            fontSize = size.fontSize,
            fontWeight = FontWeight.SemiBold,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
        )
    }
}

@Composable
fun LmIconButton(
    icon: ImageVector,
    contentDescription: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    tint: Color = LmColors.Ink2,
    iconSize: Dp = 20.dp,
) {
    Box(
        modifier = modifier.size(44.dp).clip(CircleShape).clickable(onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Icon(icon, contentDescription = contentDescription, modifier = Modifier.size(iconSize), tint = tint)
    }
}

enum class ChipTone { Primary, Ai, Success, Danger, Neutral }

@Composable
fun LmChip(text: String, tone: ChipTone = ChipTone.Neutral, modifier: Modifier = Modifier) {
    val (bg, fg) = when (tone) {
        ChipTone.Primary -> LmColors.PrimarySoft to LmColors.Primary
        ChipTone.Ai -> LmColors.AiSoft to LmColors.Ai
        ChipTone.Success -> LmColors.SuccessSoft to LmColors.Success
        ChipTone.Danger -> LmColors.DangerSoft to LmColors.Danger
        ChipTone.Neutral -> LmColors.Surface2 to LmColors.Ink2
    }
    Box(
        modifier = modifier.clip(CircleShape).background(bg).padding(horizontal = 8.dp, vertical = 2.dp),
    ) {
        Text(text, color = fg, fontSize = 11.sp, lineHeight = 16.sp, fontWeight = FontWeight.Medium, maxLines = 1)
    }
}

@Composable
fun LmCard(
    modifier: Modifier = Modifier,
    padding: PaddingValues = PaddingValues(16.dp),
    content: @Composable ColumnScope.() -> Unit,
) {
    val shape = RoundedCornerShape(16.dp)
    Column(
        modifier = modifier.clip(shape).background(LmColors.Surface1).border(1.dp, LmColors.Line, shape).padding(padding),
        content = content,
    )
}

@Composable
fun SectionHeader(
    title: String,
    modifier: Modifier = Modifier,
    action: (@Composable RowScope.() -> Unit)? = null,
) {
    Row(
        modifier = modifier.fillMaxWidth().padding(bottom = 10.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.SpaceBetween,
    ) {
        Text(title, style = LmType.sectionTitle)
        if (action != null) {
            Row(verticalAlignment = Alignment.CenterVertically, content = action)
        }
    }
}

@Composable
fun <T> LmSegmented(
    options: List<Pair<T, String>>,
    value: T,
    onChange: (T) -> Unit,
    modifier: Modifier = Modifier,
) {
    val shape = RoundedCornerShape(12.dp)
    Row(
        modifier = modifier.clip(shape).background(LmColors.Surface2).border(1.dp, LmColors.Line, shape).padding(4.dp),
    ) {
        options.forEach { (optionValue, label) ->
            val active = optionValue == value
            Box(
                modifier = Modifier
                    .weight(1f)
                    .height(36.dp)
                    .clip(RoundedCornerShape(9.dp))
                    .background(if (active) LmColors.Surface3 else Color.Transparent)
                    .clickable { onChange(optionValue) },
                contentAlignment = Alignment.Center,
            ) {
                Text(
                    label,
                    color = if (active) LmColors.Ink1 else LmColors.Ink3,
                    fontSize = 13.sp,
                    fontWeight = FontWeight.Medium,
                    maxLines = 1,
                )
            }
        }
    }
}

@Composable
fun LmFilterChip(text: String, active: Boolean, onClick: () -> Unit) {
    val shape = CircleShape
    val bg = if (active) LmColors.PrimarySoft else LmColors.Surface1
    val border = if (active) LmColors.Primary.copy(alpha = 0.4f) else LmColors.Line
    Box(
        modifier = Modifier
            .height(32.dp)
            .clip(shape)
            .background(bg)
            .border(1.dp, border, shape)
            .clickable(onClick = onClick)
            .padding(horizontal = 12.dp),
        contentAlignment = Alignment.Center,
    ) {
        Text(text, color = if (active) LmColors.Primary else LmColors.Ink3, fontSize = 13.sp, fontWeight = FontWeight.Medium)
    }
}

@Composable
fun LmCheckbox(checked: Boolean, onChange: (Boolean) -> Unit, label: String) {
    Box(
        modifier = Modifier.size(44.dp).clip(CircleShape).clickable { onChange(!checked) },
        contentAlignment = Alignment.Center,
    ) {
        val shape = RoundedCornerShape(6.dp)
        Box(
            modifier = Modifier
                .size(20.dp)
                .clip(shape)
                .background(if (checked) LmColors.Primary else LmColors.Surface2)
                .border(1.dp, if (checked) LmColors.Primary else LmColors.LineStrong, shape),
            contentAlignment = Alignment.Center,
        ) {
            if (checked) {
                Icon(Icons.Default.Check, contentDescription = label, modifier = Modifier.size(12.dp), tint = Color(0xFF0B0C10))
            }
        }
    }
}

@Composable
fun LmSwitch(checked: Boolean, onChange: (Boolean) -> Unit, label: String) {
    Box(
        modifier = Modifier
            .size(width = 46.dp, height = 28.dp)
            .clip(CircleShape)
            .background(animateColorAsState(if (checked) LmColors.Primary else LmColors.Surface3, label = "switchTrack").value)
            .clickable { onChange(!checked) },
    ) {
        val offset by animateDpAsState(if (checked) 21.dp else 3.dp, label = "switchThumb")
        Box(
            modifier = Modifier
                .offset(x = offset, y = 3.dp)
                .size(22.dp)
                .clip(CircleShape)
                .background(Color.White),
        )
    }
}

@Composable
fun LmSwitchRow(
    title: String,
    desc: String?,
    checked: Boolean,
    onChange: (Boolean) -> Unit,
    children: (@Composable () -> Unit)? = null,
) {
    Column {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .heightIn(min = 56.dp)
                .clickable { onChange(!checked) }
                .padding(vertical = 8.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            Column(Modifier.weight(1f)) {
                Text(title, color = LmColors.Ink1, fontSize = 15.sp, fontWeight = FontWeight.Medium)
                if (desc != null) {
                    Text(desc, color = LmColors.Ink3, fontSize = 12.5.sp, lineHeight = 18.sp, modifier = Modifier.padding(top = 2.dp))
                }
            }
            LmSwitch(checked, onChange, title)
        }
        if (children != null) {
            Column(Modifier.padding(bottom = 8.dp)) { children() }
        }
    }
}

@Composable
fun LmProgressBar(value: Float, modifier: Modifier = Modifier, tone: Color = LmColors.Primary) {
    Box(modifier.fillMaxWidth().height(6.dp).clip(CircleShape).background(LmColors.Surface3)) {
        Box(
            modifier = Modifier
                .fillMaxWidth((value / 100f).coerceIn(0f, 1f))
                .fillMaxHeight()
                .clip(CircleShape)
                .background(tone),
        )
    }
}

@Composable
fun LmSlider(
    value: Float,
    onChange: (Float) -> Unit,
    modifier: Modifier = Modifier,
    min: Float = 0f,
    max: Float = 1f,
    step: Float = 0.1f,
) {
    val steps = (((max - min) / step).toInt() - 1).coerceAtLeast(0)
    Slider(
        value = value,
        onValueChange = onChange,
        modifier = modifier,
        valueRange = min..max,
        steps = steps,
        colors = SliderDefaults.colors(
            thumbColor = LmColors.Ink1,
            activeTrackColor = LmColors.Primary,
            inactiveTrackColor = LmColors.Surface3,
            activeTickColor = Color.Transparent,
            inactiveTickColor = Color.Transparent,
        ),
    )
}

@Composable
fun LmTextField(
    value: String,
    onValueChange: (String) -> Unit,
    placeholder: String,
    modifier: Modifier = Modifier,
    singleLine: Boolean = true,
    isPassword: Boolean = false,
    minHeight: Dp = 48.dp,
    leadingIcon: ImageVector? = null,
    textStyle: TextStyle = TextStyle(fontSize = 14.sp, lineHeight = 20.sp),
    isError: Boolean = false,
    onDone: (() -> Unit)? = null,
) {
    val shape = RoundedCornerShape(12.dp)
    val interactionSource = remember { MutableInteractionSource() }
    val focused by interactionSource.collectIsFocusedAsState()
    BasicTextField(
        value = value,
        onValueChange = onValueChange,
        modifier = modifier
            .heightIn(min = minHeight)
            .clip(shape)
            .background(LmColors.Surface2)
            .border(1.dp, if (isError) LmColors.Danger else if (focused) LmColors.Primary else LmColors.Line, shape),
        textStyle = textStyle.copy(color = LmColors.Ink1),
        singleLine = singleLine,
        maxLines = if (singleLine) 1 else Int.MAX_VALUE,
        visualTransformation = if (isPassword) PasswordVisualTransformation() else VisualTransformation.None,
        cursorBrush = SolidColor(LmColors.Primary),
        interactionSource = interactionSource,
        keyboardOptions = KeyboardOptions(
            keyboardType = if (isPassword) KeyboardType.Password else KeyboardType.Text,
            imeAction = if (singleLine) ImeAction.Done else ImeAction.Default,
        ),
        keyboardActions = KeyboardActions(onDone = { onDone?.invoke() }),
        decorationBox = { inner ->
            Row(
                modifier = Modifier.padding(horizontal = 14.dp, vertical = if (singleLine) 0.dp else 12.dp),
                verticalAlignment = if (singleLine) Alignment.CenterVertically else Alignment.Top,
            ) {
                if (leadingIcon != null) {
                    Icon(leadingIcon, contentDescription = null, tint = LmColors.Ink3, modifier = Modifier.size(17.dp))
                    Spacer(Modifier.width(10.dp))
                }
                Box(Modifier.weight(1f)) {
                    if (value.isEmpty()) {
                        Text(placeholder, color = LmColors.Ink3, style = textStyle.copy(color = LmColors.Ink3))
                    }
                    inner()
                }
            }
        },
    )
}

@Composable
fun LmNavBar(title: String, onBack: (() -> Unit)? = null, right: @Composable RowScope.() -> Unit = {}) {
    Box(Modifier.fillMaxWidth().height(48.dp)) {
        if (onBack != null) {
            LmIconButton(
                icon = Icons.Default.KeyboardArrowLeft,
                contentDescription = "返回",
                onClick = onBack,
                modifier = Modifier.align(Alignment.CenterStart),
                tint = LmColors.Ink1,
                iconSize = 26.dp,
            )
        }
        Text(
            title,
            style = LmType.navTitle,
            textAlign = TextAlign.Center,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.align(Alignment.Center).fillMaxWidth().padding(horizontal = 56.dp),
        )
        Row(
            modifier = Modifier.align(Alignment.CenterEnd).padding(end = 4.dp),
            verticalAlignment = Alignment.CenterVertically,
            content = right,
        )
    }
}

@Composable
fun PageTitle(eyebrow: String?, title: String, right: (@Composable RowScope.() -> Unit)? = null) {
    Row(
        modifier = Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, top = 4.dp, bottom = 12.dp),
        verticalAlignment = Alignment.Bottom,
        horizontalArrangement = Arrangement.SpaceBetween,
    ) {
        Column(Modifier.weight(1f)) {
            if (eyebrow != null) {
                Text(eyebrow, color = LmColors.Ink3, fontSize = 13.sp, modifier = Modifier.padding(bottom = 2.dp))
            }
            Text(title, style = LmType.pageTitle)
        }
        if (right != null) Row(verticalAlignment = Alignment.CenterVertically, content = right)
    }
}

@Composable
fun EmptyState(
    icon: ImageVector,
    title: String,
    desc: String? = null,
    action: (@Composable () -> Unit)? = null,
) {
    Column(
        modifier = Modifier.fillMaxWidth().padding(horizontal = 24.dp, vertical = 40.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        Box(Modifier.size(56.dp).clip(CircleShape).background(LmColors.Surface2), contentAlignment = Alignment.Center) {
            Icon(icon, contentDescription = null, tint = LmColors.Ink3, modifier = Modifier.size(26.dp))
        }
        Spacer(Modifier.height(12.dp))
        Text(title, color = LmColors.Ink1, fontSize = 15.sp, fontWeight = FontWeight.SemiBold)
        if (desc != null) {
            Text(desc, color = LmColors.Ink3, fontSize = 13.sp, lineHeight = 19.sp, textAlign = TextAlign.Center, modifier = Modifier.padding(top = 4.dp))
        }
        if (action != null) Box(Modifier.padding(top = 16.dp)) { action() }
    }
}

@Composable
fun LmCoverGradient(index: Int, modifier: Modifier = Modifier, content: @Composable BoxScope.() -> Unit) {
    val (from, to) = Covers.colors(index)
    Box(
        modifier = modifier.background(Brush.linearGradient(listOf(Color(from), Color(to)))),
        content = content,
    )
}

@Composable
fun LmHorizontalDivider() {
    HorizontalDivider(color = LmColors.Line, thickness = 1.dp)
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun LmBottomSheet(
    open: Boolean,
    onClose: () -> Unit,
    title: String,
    dismissible: Boolean = true,
    footer: (@Composable () -> Unit)? = null,
    content: @Composable ColumnScope.() -> Unit,
) {
    if (!open) return
    val sheetState = rememberModalBottomSheetState(
        skipPartiallyExpanded = true,
        confirmValueChange = { it != SheetValue.Hidden || dismissible },
    )
    val maxHeight = (LocalConfiguration.current.screenHeightDp * 0.88f).dp
    ModalBottomSheet(
        onDismissRequest = { if (dismissible) onClose() },
        sheetState = sheetState,
        containerColor = LmColors.Surface1,
        scrimColor = Color(0x9E040509),
        shape = RoundedCornerShape(topStart = 22.dp, topEnd = 22.dp),
        tonalElevation = 0.dp,
        dragHandle = {
            Box(Modifier.padding(top = 10.dp).size(width = 36.dp, height = 4.dp).clip(CircleShape).background(LmColors.LineStrong))
        },
    ) {
        Box(Modifier.fillMaxWidth()) {
            Column(Modifier.fillMaxWidth().heightIn(max = maxHeight)) {
                Row(
                    modifier = Modifier.fillMaxWidth().padding(start = 20.dp, end = 8.dp, top = 4.dp),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.SpaceBetween,
                ) {
                    Text(title, color = LmColors.Ink1, fontSize = 17.sp, fontWeight = FontWeight.SemiBold)
                    LmIconButton(Icons.Default.Close, contentDescription = "关闭", onClick = onClose, tint = LmColors.Ink3)
                }
                Column(
                    modifier = Modifier
                        .weight(1f, fill = false)
                        .verticalScroll(rememberScrollState())
                        .padding(horizontal = 20.dp)
                        .padding(bottom = if (footer != null) 16.dp else 20.dp),
                    content = content,
                )
                if (footer != null) {
                    LmHorizontalDivider()
                    Box(Modifier.fillMaxWidth().padding(horizontal = 20.dp, vertical = 12.dp)) { footer() }
                }
            }
            val host = LocalToastHost.current
            val currentToast = host?.toast
            if (host != null && currentToast != null) {
                LmToastBanner(
                    item = currentToast,
                    onDismiss = host.onDismiss,
                    modifier = Modifier.align(Alignment.BottomCenter).padding(bottom = 96.dp),
                )
            }
        }
    }
}

data class ToastHostState(
    val toast: ToastMessage?,
    val onDismiss: () -> Unit,
)

val LocalToastHost = staticCompositionLocalOf<ToastHostState?> { null }

@Composable
fun LmConfirmSheet(
    open: Boolean,
    title: String,
    description: String,
    confirmLabel: String = "确认",
    danger: Boolean = false,
    onConfirm: () -> Unit,
    onClose: () -> Unit,
) {
    LmBottomSheet(
        open = open,
        onClose = onClose,
        title = title,
        dismissible = false,
        footer = {
            Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                LmButton("取消", onClose, Modifier.weight(1f), variant = ButtonVariant.Secondary)
                LmButton(
                    confirmLabel,
                    {
                        onConfirm()
                        onClose()
                    },
                    Modifier.weight(1f),
                    variant = if (danger) ButtonVariant.DangerSolid else ButtonVariant.Primary,
                )
            }
        },
    ) {
        Text(description, color = LmColors.Ink2, fontSize = 14.sp, lineHeight = 22.sp)
    }
}

@Composable
fun LmToastViewport(toast: ToastMessage?, onDismiss: () -> Unit) {
    Box(
        modifier = Modifier
            .fillMaxSize()
            .padding(horizontal = 16.dp, vertical = 84.dp)
            .navigationBarsPadding(),
        contentAlignment = Alignment.BottomCenter,
    ) {
        AnimatedVisibility(
            visible = toast != null,
            enter = fadeIn() + slideInVertically { it / 2 },
            exit = fadeOut(),
        ) {
            toast?.let { item ->
                LmToastBanner(item = item, onDismiss = onDismiss)
            }
        }
    }
}

@Composable
fun LmToastBanner(item: ToastMessage, onDismiss: () -> Unit, modifier: Modifier = Modifier) {
    val shape = RoundedCornerShape(14.dp)
    Row(
        modifier = modifier
            .widthIn(max = 360.dp)
            .clip(shape)
            .background(LmColors.Surface2.copy(alpha = 0.95f))
            .border(1.dp, LmColors.LineStrong, shape)
            .padding(horizontal = 14.dp, vertical = 12.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Text(
            item.message,
            color = LmColors.Ink1,
            fontSize = 13.sp,
            lineHeight = 18.sp,
            maxLines = 2,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.weight(1f, fill = false),
        )
        val actionLabel = item.actionLabel
        if (actionLabel != null) {
            Text(
                actionLabel,
                color = LmColors.Primary,
                fontSize = 13.sp,
                fontWeight = FontWeight.SemiBold,
                modifier = Modifier.clickable {
                    val action = item.action
                    onDismiss()
                    action?.invoke()
                },
            )
        }
    }
}

@Composable
fun LmStageList(task: Task) {
    val currentIndex = task.currentStageIndex()
    Column {
        task.stages.forEachIndexed { index, stage ->
            val isDone = task.status == TaskStatus.Done || index < currentIndex
            val isFailed = task.status == TaskStatus.Failed && index == currentIndex
            val isRunning = task.status == TaskStatus.Running && index == currentIndex
            val isCurrent = isFailed || isRunning
            val isQueued = task.status == TaskStatus.Queued

            Row(Modifier.fillMaxWidth().height(IntrinsicSize.Min)) {
                Column(
                    modifier = Modifier.width(24.dp).fillMaxHeight(),
                    horizontalAlignment = Alignment.CenterHorizontally,
                ) {
                    Box(
                        modifier = Modifier
                            .size(24.dp)
                            .clip(CircleShape)
                            .then(
                                when {
                                    isDone -> Modifier.background(LmColors.SuccessSoft)
                                    isRunning -> Modifier.border(2.dp, LmColors.Primary, CircleShape)
                                    isFailed -> Modifier.background(LmColors.DangerSoft)
                                    else -> Modifier.border(1.dp, LmColors.LineStrong, CircleShape)
                                },
                            ),
                        contentAlignment = Alignment.Center,
                    ) {
                        when {
                            isDone -> Icon(Icons.Default.Check, contentDescription = null, tint = LmColors.Success, modifier = Modifier.size(14.dp))
                            isFailed -> Icon(Icons.Default.WarningAmber, contentDescription = null, tint = LmColors.Danger, modifier = Modifier.size(13.dp))
                            isRunning -> Box(Modifier.size(8.dp).clip(CircleShape).background(LmColors.Primary))
                            else -> Text("${index + 1}", color = LmColors.Ink3, fontSize = 12.sp, fontWeight = FontWeight.SemiBold)
                        }
                    }
                    if (index < task.stages.lastIndex) {
                        Box(
                            Modifier
                                .padding(vertical = 4.dp)
                                .width(1.dp)
                                .weight(1f)
                                .background(if (isDone) LmColors.Success.copy(alpha = 0.4f) else LmColors.Line),
                        )
                    }
                }
                Column(
                    Modifier
                        .weight(1f)
                        .padding(start = 12.dp, bottom = if (index < task.stages.lastIndex) 20.dp else 4.dp),
                ) {
                    Row(
                        modifier = Modifier.fillMaxWidth().height(24.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween,
                    ) {
                        Text(
                            stage.label,
                            color = when {
                                isCurrent -> LmColors.Ink1
                                isDone -> LmColors.Ink2
                                else -> LmColors.Ink3
                            },
                            fontSize = 15.sp,
                            fontWeight = FontWeight.Medium,
                        )
                        Text(
                            when {
                                isDone -> "已完成"
                                isFailed -> "失败"
                                isRunning -> "${task.progress.toInt()}%"
                                isQueued -> "排队中"
                                else -> "未开始"
                            },
                            color = LmColors.Ink3,
                            fontSize = 12.sp,
                            fontFamily = LmMono,
                        )
                    }
                    if (isCurrent && stage.logs.isNotEmpty()) {
                        Column(
                            modifier = Modifier
                                .padding(top = 8.dp)
                                .fillMaxWidth()
                                .clip(RoundedCornerShape(12.dp))
                                .background(LmColors.Surface2.copy(alpha = 0.7f))
                                .padding(horizontal = 12.dp, vertical = 10.dp),
                            verticalArrangement = Arrangement.spacedBy(6.dp),
                        ) {
                            stage.logs.forEach { line ->
                                Row(verticalAlignment = Alignment.Top) {
                                    Box(
                                        Modifier.padding(top = 7.dp).size(4.dp).clip(CircleShape)
                                            .background(LmColors.Primary.copy(alpha = 0.7f)),
                                    )
                                    Spacer(Modifier.width(8.dp))
                                    Text(line, color = LmColors.Ink3, fontSize = 12.sp, lineHeight = 18.sp)
                                }
                            }
                            val failReason = task.failReason
                            if (isFailed && failReason != null) {
                                Text(
                                    failReason,
                                    color = LmColors.Danger,
                                    fontSize = 12.sp,
                                    lineHeight = 18.sp,
                                    modifier = Modifier.padding(top = 4.dp),
                                )
                            }
                        }
                    }
                }
            }
        }
    }
}


fun Modifier.dashedBorder(
    color: Color,
    radius: Dp,
    width: Dp = 1.dp,
    dash: Dp = 4.dp,
    gap: Dp = 4.dp,
): Modifier = drawBehind {
    drawRoundRect(
        color = color,
        cornerRadius = CornerRadius(radius.toPx()),
        style = Stroke(
            width = width.toPx(),
            pathEffect = PathEffect.dashPathEffect(floatArrayOf(dash.toPx(), gap.toPx())),
        ),
    )
}
