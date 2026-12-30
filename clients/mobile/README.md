# 宜慧剪移动端

三端均为独立原生工程，界面与交互以 `LiveMix-Design/04-prototype/mobile` 为准：

- `android/`：Kotlin + Jetpack Compose，Gradle 多模块
- `ios/`：Swift + SwiftUI，Xcode 工程
- `harmony/`：ArkTS + ArkUI（HarmonyOS NEXT），DevEco / Hvigor 工程

三端不共享运行时代码，不包含 WebView、Flutter、React Native 或跨端 UI 层。

## 当前实现范围

- API 密钥准入、首页、直播切片与添加直播源、创作中心、智能口播、数字人口播、智能混剪、任务过程、任务中心、成片列表、成片详情、我的与全部设置面板。
- 交互、文案、深色设计 Token、模拟数据与任务计时均与原型保持一致。
- 原型中的上传、录制、试听、保存到相册、分享为本地模拟反馈；复制文案使用系统剪贴板。成片固定为 9:16 竖屏 MP4，不包含剪映草稿、登录、会员、支付与云空间。
- API 密钥与原型一致只保存在当前进程内，未配置时停留在准入页。
- 原型专用调试入口（演示密钥、跳到完成、模拟失败）不进入原生应用。

## 构建

### Android

要求 JDK 17、Android SDK 35。

```bash
cd android
./gradlew assembleDebug
```

### iOS

要求 Xcode 及 iOS 17+ SDK。

```bash
cd ios
xcodebuild -project LiveMix.xcodeproj -scheme LiveMix -sdk iphonesimulator -destination 'generic/platform=iOS Simulator' build
```

### HarmonyOS

使用 DevEco Studio 打开 `harmony/`，同步依赖后运行 `entry` 模块。

## 目录约定

- `App` / `android/app` / `harmony/entry` 只做启动、导航和依赖装配。
- `Features` / `android/feature` / `harmony/entry/src/main/ets/features` 按材料、创作、作品、任务、导出、设置拆分页面。
- `Core` / `android/core` / `harmony/entry/src/main/ets/core` 放各平台自己的界面组件、状态与模拟数据，不存在跨端共享内核。
