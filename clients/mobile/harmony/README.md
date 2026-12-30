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

当前实现与原型保持一致，使用本地演示数据和模拟任务引擎：

- API 密钥仅保存在内存中，验证过程约 700ms，不发起网络请求。
- 上传、相册选择、试听、保存到相册和分享按原型模拟；复制文案使用系统剪贴板。
- 任务每 200ms 推进一次，同一时间仅运行一个，其余按创建时间排队。
- 成片固定 9:16 竖屏（1080 × 1920）MP4，不包含剪映草稿与登录/支付流程。
