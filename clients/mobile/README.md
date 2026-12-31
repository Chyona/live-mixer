# 宜慧剪移动端

三端均为独立原生工程，界面与交互以 `LiveMix-Design/04-prototype/mobile` 为准：

- `android/`：Kotlin + Jetpack Compose，Gradle 多模块
- `ios/`：Swift + SwiftUI，Xcode 工程
- `harmony/`：ArkTS + ArkUI（HarmonyOS NEXT），DevEco / Hvigor 工程

三端不共享运行时代码，不包含 WebView、Flutter、React Native 或跨端 UI 层。

## 当前实现范围

- **已接入真实服务（官方网关 `api.jcaigc.cn` + 剪映小助手 `capcut-mate`）**：
  - API 密钥准入：输入后向网关 `GET /models` 校验，成功后持久化到本机（Android SharedPreferences / iOS Keychain / HarmonyOS Preferences），未配置时停留在准入页。
  - 直播切片「直播录制」：解析抖音、视频号、快手、B 站直播间链接与 HLS / FLV / MP4 直链，真实拉流录制（HLS 分片合并为 TS、FLV 流落盘、MP4/MOV 直链下载），本地视频通过系统选择器导入；源视频与录制文件持久化到应用私有目录，支持停止录制与删除。
  - 直播切片「一键成片」：提取 AAC 音频并上传 → 豆包 ASR（`volc.seedasr.auc`，异步任务轮询）→ 大模型按时间窗选片（内置 4 套选片提示词，可选模型）→ 按选中区间原生无转码裁剪（Android MediaExtractor/MediaMuxer；iOS AVFoundation；HarmonyOS 内置纯 TS MP4/FLV/TS 重封装器）→ 上传切片 → 生成 1080×1920 草稿、写入字幕 → 云端渲染（`gen_video`）→ 下载成片到本地并生成作品记录。
  - 成片详情：本地真实视频播放、保存到相册、复制发布文案与成片链接；任务支持排队、取消与失败重试（重试会从头重新执行任务）。
- **仍为原型交互模拟**：智能口播、数字人口播、智能混剪的上传、试听、生成与结果（未接入真实生成链路）。
- 交互、文案与深色设计 Token 与原型保持一致；成片固定为 9:16 竖屏 MP4（1080 × 1920），不包含剪映草稿导出、登录、会员、支付与云空间。
- 原型专用调试入口（演示密钥、跳到完成、模拟失败）不进入原生应用。

### 已知边界

- 直播录制与一键成片需保持应用在前台运行，切到后台系统可能暂停网络与任务。
- 直播格式：Android / HarmonyOS 支持 HLS（TS）、FLV(H.264/AAC)、MP4/MOV；iOS 依赖 AVFoundation，支持 HLS(TS) 与 MP4/MOV，不支持 FLV 直链；三端均不支持 RTMP / RTSP 协议录制。
- 一键成片当前只包含「选片 + 裁剪 + 字幕 + 云渲染」，未实现自动转场 / 特效 / 滤镜 / 贴纸 / BGM / 音效 / 双语字幕 / 平台去重 / 倍速与剪映草稿导出。
- HarmonyOS 端的媒体重封装与裁剪在本地同步执行，处理超长素材期间界面可能短暂停顿；Android / iOS 使用系统媒体框架异步处理。
- iOS 为直播源域名配置了受限的 ATS 例外（明文 HTTP）与相册写入权限说明，见 `ios/Resources/Info.plist`。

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

本地模拟器运行最新代码（自动选择 iPhone 模拟器并打开模拟器界面、编译、安装并启动；加 `--test` 先跑单元测试，`--device "iPhone 18 Pro"` 指定设备）：

```bash
cd ios
./scripts/run-simulator.sh --test
```

### HarmonyOS

使用 DevEco Studio 打开 `harmony/`，同步依赖后运行 `entry` 模块。

## 目录约定

- `App` / `android/app` / `harmony/entry` 只做启动、导航和依赖装配。
- `Features` / `android/feature` / `harmony/entry/src/main/ets/features` 按材料、创作、作品、任务、导出、设置拆分页面。
- `Core` / `android/core` / `harmony/entry/src/main/ets/core` 放各平台自己的界面组件、状态与模拟数据，不存在跨端共享内核。
