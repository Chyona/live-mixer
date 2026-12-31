# 宜慧剪移动端 · HarmonyOS

HarmonyOS NEXT 原生应用，使用 ArkTS + ArkUI 实现，界面和交互对应
`LiveMix-Design/04-prototype/mobile`。运行时只依赖系统 ArkUI 能力，不使用 WebView、
跨平台 UI 框架或跨端运行时代码。

## 工程结构

```text
harmony/
├── AppScope/                     # 应用级配置、名称与图标
├── entry/                        # 唯一的 HAP 入口模块
│   └── src/main/ets/
│       ├── entryability/         # Ability 生命周期、系统栏颜色
│       ├── pages/Index.ets       # 准入判断、页面路由、Toast 挂载
│       ├── core/
│       │   ├── model/            # 业务模型
│       │   ├── data/             # 原型演示数据与生成模板
│       │   ├── store/            # 本地状态、导航栈、200ms 任务引擎
│       │   ├── ui/               # 设计 Token、原生组件、Canvas 图标
│       │   ├── platform/         # 系统剪贴板
│       │   └── media/            # 成片规格
│       └── features/
│           ├── auth/             # API 密钥准入
│           ├── home/             # 首页
│           ├── materials/        # 直播切片源视频与添加/成片面板
│           ├── studio/           # 创作中心、口播、数字人、混剪
│           ├── tasks/            # 任务中心、任务进度
│           ├── exports/          # 成片列表、成片详情
│           └── settings/         # 我的、密钥与关于面板
├── oh-package.json5
├── build-profile.json5
└── hvigorfile.ts
```

## 运行

使用 DevEco Studio 5.0 或更新版本打开本目录，配置签名后运行 `entry` 模块。
工程目标为 HarmonyOS NEXT API 12（`compatibleSdkVersion: 5.0.0(12)`）。

当前实现：

- API 密钥准入会请求官方网关 `GET /models` 校验，成功后通过 Preferences 保存在本机。
- 直播切片「直播录制 + 一键成片」已接入真实服务：直播链接解析与 HLS/FLV/MP4 拉流录制、系统文件选择器导入、音频提取上传、豆包 ASR、大模型选片、切片裁剪、剪映小助手草稿/字幕与 `gen_video` 云渲染、成片下载；成片支持 `Video` 组件真实播放、系统弹窗保存到相册与复制成片链接。
- 媒体容器处理由 `core/media/MediaToolkitCore.ets` 的纯 TypeScript 无转码重封装内核完成（MP4/MOV 裁剪、FLV/TS → MP4、AAC 提取），运行在应用主线程，超长素材转换期间界面可能短暂停顿。
- 源视频、任务与成片持久化到应用私有目录（`filesDir`）。
- 智能口播、数字人口播、智能混剪的上传、试听与生成仍按原型模拟；成片固定 9:16 竖屏（1080 × 1920）MP4，不包含剪映草稿与登录/支付流程。
- 需要 `ohos.permission.INTERNET` 权限（见 `module.json5`）。
