#pragma once

// macOS 原生窗口辅助：让预览全屏窗口在不进入系统全屏（不新建 Space）的
// 情况下覆盖菜单栏与 Dock，并从卡片原始位置平滑放大。
class QWidget;

namespace MacWindowHelper {

// 将窗口层级提升到菜单栏/Dock 之上，关闭系统阴影与隐式窗口动画。
void prepareCoverFullscreen(QWidget *window);
void restoreWindowLevel(QWidget *window);

} // namespace MacWindowHelper
