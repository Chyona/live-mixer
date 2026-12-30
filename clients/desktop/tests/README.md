# LiveMix 客户端测试（Qt Test，零积分）

仅面向桌面客户端 **LiveMix** 的测试代码。**不修改 LiveMix 的任何源码、CMakeLists 或构建产物，也不涉及 backend / frontend / skills 的代码。**

测试工程是一个独立的 CMake 项目，直接编译 `clients/desktop/src` 中的纯逻辑、持久化、网络客户端与
服务源码进行验证；完整的多维度测试方案见 [TEST-PLAN.md](TEST-PLAN.md)。

## 目录

```text
clients/desktop/tests/
  CMakeLists.txt              # 独立 Qt Test 工程（不接入 clients/desktop/CMakeLists.txt）
  TEST-PLAN.md                # 可靠性/稳定性测试方案、维度矩阵、手工与端到端清单
  tst_livemix_core.cpp        # 客户端纯逻辑单元测试
  tst_livemix_api.cpp         # API 客户端 + 本地 mock 集成测试
  tst_livemix_persistence.cpp # 配置 / 剪映目录 / 缓存清理 / SQLite 迁移与崩溃恢复
  tst_livemix_logic.cpp       # 降噪 DSP / 字幕与镜头 fuzz / 数据模型 / ffmpeg 媒体工具
  tst_livemix_resilience.cpp  # 网络超时 / 断连 / 截断 / 重试 / 取消 / 并发 / 下载 / 生图
  tst_livemix_telemetry.cpp   # 心跳 / 上报队列 / 脱敏 / 去重 / 崩溃上报 / 连通性
  tst_livemix_process.cpp     # 子进程日志 / 真实崩溃信号 / 设备指纹
  livemix_probe.cpp           # 进程级测试探针（仅测试使用）
  fake_installer.cpp          # Windows 升级测试专用：模拟静默安装器暂存准备与命名事件握手
  tst_livemix_clip_queue.cpp  # 一键成片任务队列 / 并发 / 取消
  tst_livemix_update.cpp      # 自动升级检查 / 静默下载 / SHA256 / Windows 暂存切换握手与失败兜底 / 升级残留清理
  tst_livemix_remote_services.cpp # 固定域名 TLS 代理拦截：素材/剪映小助手/草稿下载/成片导出
  tst_livemix_ui.cpp          # offscreen 弹窗与视频预览状态（全屏/错误/结束态重播）
  fixtures/                   # 测试专用 CA 与固定域名服务器证书（仅测试使用）
  run-tests.sh                # 一键构建并运行全部套件（含防扣费守卫与 TLS 代理）
  run-soak.sh                 # 连续多轮稳定性循环 + 残留检查
  guard-no-billing.sh         # 环境变量 / mock 账本防扣费守卫
  mock-service-plane/         # 本地 mock 网关（Go 标准库；仅监听回环）
```

## 一键运行

```bash
clients/desktop/tests/run-tests.sh
```

依赖：CMake ≥ 3.21、Qt 6（Core / Gui / Network / Sql / Widgets / Test）、Go ≥ 1.22、python3、curl。
macOS 上脚本会自动通过 `brew --prefix qt` 查找 Qt；Windows（Git Bash + MSVC）上会自动查找
`C:\Qt\<version>\msvc*_64` 并使用 Visual Studio 生成器的 `Debug` 配置；也可显式设置：

```bash
CMAKE_PREFIX_PATH=/path/to/qt clients/desktop/tests/run-tests.sh
```

脚本会自动：检查环境无私钥 → 清理测试专属标准路径 → 在随机空闲端口启动本地 mock 网关与
本地 TLS MITM 代理（导出 `MOCK_HTTPS_PROXY` / `MOCK_CA_CERT`）→ 配置并编译独立测试工程
（含测试探针与 Windows 模拟安装器）→ 运行全部 11 个测试套件 → 校验累计 mock 账本无未匹配路由且 Host 全为回环 →
清理临时目录与测试专属标准路径。

稳定性循环验证：

```bash
clients/desktop/tests/run-soak.sh --iterations 3
# 高配置机器并行加速（每个 worker 独立 mock/代理/标准路径/构建目录）
clients/desktop/tests/run-soak.sh --iterations 10 --parallel 4
# 可选：保留每轮原始日志用于报告
clients/desktop/tests/run-soak.sh --iterations 20 --parallel 4 --keep-logs /tmp/livemix-soak-logs
```

每轮执行完整套件，并检查临时目录不增长、无残留 `livemix_probe` / `mock-service-plane` 进程。
并行模式下每个 worker 通过 `LIVEMIX_TEST_NAMESPACE` 隔离 Qt 标准路径，使用独立的 mock 与
TLS 代理端口、独立临时目录；构建目录通过 `LIVEMIX_TEST_BUILD_DIR` 在多轮间复用增量结果。
建议并行度不超过 CPU 核数的一半（本机实测 `--parallel 4` 稳定，单轮从此前约 58s 变为 4 轮
并行总耗时约 88s）；并行会放大 wall-clock 抖动，发版验收仍建议再串行跑一次。

## 当前测试覆盖

以下“测试函数”不含各套件的 `initTestCase` / `cleanupTestCase` 等 Qt Test 生命周期钩子；
全量合计 **198 个测试函数 / 220 passed**（mock、TLS 代理、本机 ffmpeg 均可用时；Windows 上若
本机正在运行 `LiveMixStudio.exe`，更新套件的待安装校验与安装模拟用例会按设计跳过；Windows
更新套件的模拟安装器启动/握手用例需要管理员权限，未提权时会自动跳过）。

### tst_livemix_core（21 个函数，纯逻辑，无网络）

| 模块（clients/desktop/src） | 覆盖内容 |
|---|---|
| `data/ClipTypes` | `verbose_json` 分句/逐词时间线/说话人（含 `additions.speaker` 与对象包装）/置信度解析、无分句兜底、空结果、缓存 JSON 往返、旧缓存逐词推导、任务步骤名 |
| `services/CaptionTiming` | 均衡拆条、词级时间对齐、词流对不上时回退、数字/英文不被拆开、Unicode 标点清理 |
| `services/SrtExport` | 直播全文导出 SRT：时间码格式、乱序/空句段整理、缺结束时间补齐、多行文本规范化、空转写返回空 |
| `oral/OralTrimPlan` | 剪口气：语气词与片尾静音删除、200ms 收尾余量、超 25% 语气词整体拒绝、过短保留兜底、越界词序号忽略 |
| `mixcut/MixcutEditPlanBuilder` + `MixcutTypes` | 主镜头目标数量边界、字幕预设、字幕条数/字数/时间边界、主镜头无重叠连续覆盖、转场清除、缺失 clip 丢弃与空档补齐、画中画边界 |
| `core/MediaUtils` | 时长/字节格式、目录包含判断、递归目录大小、HLS `#EXTINF` 总时长、文件名清理、权限错误文案识别 |
| `data/LlmModels` | 文档模型清单数量与 ID 唯一性、自动默认模型解析（空串回退 qwen3.8-flash）、厂商别名搜索文本 |

### tst_livemix_api（13 个函数，需本地 mock）

| 模块（clients/desktop/src） | 覆盖内容 |
|---|---|
| `api/HttpClient` | GET `/v1/models`、JSON 解析、`Retry-After` 解析与上限、连接被拒绝、注入 503 的状态/响应头保留、一次性故障恢复 |
| `api/AsrClient` | 异步 ASR 提交 → 轮询 → `verbose_json` 解析；提交 401 立即失败；轮询 500 按 `Retry-After` 退避重试 |
| `api/LlmClient` | 流式 SSE 选片与 token 用量、中英字幕翻译、非法 JSON 优雅失败 |
| `oral/OralAsrClient` | 同步 ASR multipart 上传与转写解析、模型未开通类错误分类 |

### tst_livemix_persistence（33 个函数，无网络）

| 模块（clients/desktop/src） | 覆盖内容 |
|---|---|
| `core/AppConfig` | 默认值与归一化边界、缺失文件自动创建（0600 权限）、全字段往返、损坏/截断 JSON 回退且不覆盖原文件、缺段/错类型回退、v1/v4 旧配置迁移、保存失败、`LIVEMIX_CONFIG_PATH`、草稿目录探测 |
| `core/ServiceEndpoints` | 内置地址拼接、`LIVEMIX_BACKEND_URL` 覆盖与末尾斜杠清理、`backendApiUrl` 前导斜杠 |
| `core/DraftDirectory` | `root_meta_info.json` / `.recycle_bin` 标记、只读目录拒绝、选中根/上级/多级子目录解析、非法输入 |
| `core/CacheCleaner` | 上限 ≤0 不清理、未超限不删除、按最旧优先删除并保留 10 分钟保护期、仅清理 24 小时未变更任务目录并移除空目录 |
| `data/MediaRepository` | 新库 schema 与高版本库拒绝、关闭状态安全失败、素材导入/更新/删除、外键级联、录制/下载中断恢复（HLS 时长、MP4 临时文件、幂等）、草稿与导出路径、任务进度钳制与中断恢复、提示词 CRUD、ASR 整段/分片缓存隔离与损坏、不校验指纹的直播全文读取、旧 schema 迁移、8 线程并发打开读取、4 写 + 4 读线程并发读写 |
| `model/PromptCatalog` | 内置+用户提示词顺序、摘要截断、数据库不可用回退内置 |

### tst_livemix_clip_queue（12 个函数，无网络，需 SQLite）

| 模块（clients/desktop/src） | 覆盖内容 |
|---|---|
| `services/ClipTaskManager` / `ClipTaskRunner` | FIFO 排队与自动续跑、并发上限与同源互斥、参数快照与运行时配置、进度/事件/草稿归属、失败与重试、取消排队与取消运行、退出中断恢复、参数校验、事件缓存任务隔离、队列位置更新、并发度归一化与全局并发预算 |

### tst_livemix_logic（30 个函数，ffmpeg 缺失时媒体用例自动跳过）

| 模块（clients/desktop/src） | 覆盖内容 |
|---|---|
| `core/MediaUtils` | 6 线程并发 `ensureDirectory` 创建共享父目录下子目录 50 轮全部成功（Windows `mkpath` 竞态回归） |
| `media/AudioDenoiser` | 非法输入/参数拒绝、静音保持、原地与异地一致、噪声抑制与语音保留、随机长度/声道数值稳定、30 秒长音频性能 |
| `services/CaptionTiming` | 200 轮随机文本/词时间线不变量（单调、不越界、长度上限）、空/零时长退化 |
| `oral/OralEditPlanBuilder` + `OralTypes` | 字幕 120 轮随机规划不变量、标题截断、关键词高亮、B-Roll 60 轮随机规划边界/重叠/素材校验、空素材与短口播、枚举 key 往返、实例 JSON 往返与旧历史默认值 |
| `mixcut/MixcutEditPlanBuilder` + `MixcutMediaUtils` | 场景区间 300 轮 fuzz（覆盖/上限/合并）、本地质量分与镜头标签、抽帧/拼接校验 |
| `mixcut/MixcutTtsClient` | 文案按句/按长度切分、参数校验（不发网络） |
| `data/DigitalData` / `StudioData` | 语速钳制/标签/文案时长、音色与结果 JSON 往返及缺失字段默认值、格式化/时长解析、素材统计与来源汇总 |
| `oral/OralSfxCatalog`、`mixcut/MixcutSfxCatalog`、`oral/OralCoverPrompts` | 内置目录按资源 ID 对齐、缺货忽略、顺序稳定；封面导演提示词稳定非空 |
| `media/FfmpegLocator`、`MediaProbe`、`FfmpegUtils`、`AsrAudioChunker` | `LIVEMIX_FFMPEG_DIR` 覆盖与回退；合成视频真实探测/包数/时长/尺寸/提 MP3/裁剪/多区间合并/截帧/流信息/缓存路径；HLS 转封装/完整复用/遗留 `index-*.part.mp4` 转正/不完整 MP4 判定；无音轨视频错误处理与裁剪；中文/空格/Emoji 路径；PCM 分片归属区间连续与上下文窗口、Split 二分、Abort、非法参数、WAV 头校验 |

### tst_livemix_resilience（25 个函数，需本地 mock）

| 模块（clients/desktop/src） | 覆盖内容 |
|---|---|
| `api/HttpClient` | hang 超时恢复、连续断连失败、截断响应、非 JSON 响应、`Retry-After` 秒/HTTP-date/边界、取消挂起请求、脱敏诊断、8 线程并发、6 线程并发下载、`downloadToFile` 成功/404/截断/取消/不可写 |
| `api/AsrClient` | 缺 `task_id` 不轮询且不重复提交、200 错误包裹、提交 429 透传 `Retry-After`、等待阶段取消无二次提交、空参数保护 |
| `api/LlmClient` | Markdown 围栏/裸数组/带解释文字/缺字段选片、429 按 `Retry-After` 重试、SSE 截断与断连重试后失败、请求前取消、音效选点与译文部分缺失/数组格式、参数校验、请求体模型字段（自动默认 / 指定模型覆盖选片、翻译、音效）、选片提示词携带说话人（编号归一化 / 已有展示名保留 / 无标签回退） |
| `oral/OralAsrClient` | `file_url` 链路成功与 multipart 字段、500/坏 JSON 失败、缺失文件/空 Key/非法地址保护、回退错误分类 |
| `oral/OralCoverClient` | 提示词生成、生图请求体（模型/参考图/1K/画幅/seed/水印）、503 重试一次、400 不重试、空 data/坏 base64/坏 JSON/504 不重试、参数校验 |

### tst_livemix_telemetry（11 个函数，需本地 mock）

| 模块（clients/desktop/src） | 覆盖内容 |
|---|---|
| `services/TelemetryService` | 关闭自动上报时仅手动反馈发送、取消/已取消消息过滤、同签名去重与不同 detail 区分、降级事件去重、API Key/Bearer/sk 脱敏、日志压缩 ≤60KB 且 UTF-8 安全、离线队列落盘与恢复补发、400 移入 rejected、500 离线并保留待发、429 按 Retry-After 重试、队列上限 50、损坏待发文件丢弃、心跳负载字段、心跳 400/500 行为、崩溃/升级失败记录消费与禁用开关、8 线程并发提交 |
| `services/BackendConnectivity` | `isUnreachableReply` 对 200/404/503/连接拒绝/null 的判定、状态切换与信号去重、重复 start 幂等 |

### tst_livemix_process（10 个函数，子进程探针）

| 模块（clients/desktop/src） | 覆盖内容 |
|---|---|
| `core/Logger` | 分日落盘/格式/源码位置、stderr 镜像、`recentLog` 字节上限与 0/负值、历史日期日志轮转保留 30 份且保留非日期文件、不可写目录降级仍保留内存日志、`setFatalHook` 在 abort 前执行 |
| `core/CrashHandler` | 真实 SIGSEGV / SIGABRT / 未捕获异常 / qFatal 写出崩溃文件、字段校验、fatal 附带近期日志、qFatal 不重复生成 SIGABRT 记录 |
| `core/ClientIdentity` | 首次生成与 0600 权限、持久化复用、损坏内容修复、合法旧格式保留、8 线程并发返回同一指纹 |

### tst_livemix_update（23 个函数，需本地 mock，offscreen）

| 模块（clients/desktop/src） | 覆盖内容 |
|---|---|
| `services/UpdateService` | 静默检查携带指纹、新版本静默下载与 SHA256 落盘待安装元数据/安装包、重复检查幂等、同/旧/预发布/跳过版本、带 `v` 前缀版本下载与展示去重（发现新版本/缺少安装包/检查失败/下载进度/安装提示）、SHA 不匹配、HTTP 500、截断下载、404/坏 JSON/非 0 code/缺版本/缺平台包/500 响应处理、待安装元数据损坏/平台不符/版本不新/非法文件名/非法 SHA/冷却期/尝试次数上限、`pendingUpdateVersion` 过滤非法/旧版本/其他平台元数据、安装包缺失/篡改/空包、达到最大尝试次数放弃、启动时孤儿清理（保留有效待安装包，清理旧安装包/半成品 `.part`/解压目录/临时状态/损坏元数据/手动下载残留） |
| `UpdateService`（Windows 升级模拟，`fake_installer.exe`） | 暂存目录 zip 更新包解压并优先选择 setup 安装器、损坏 zip / 缺少安装器包的官网兜底与清理、未知格式包丢弃、伪装 MZ 启动失败保留待安装状态、命名事件就绪握手后返回退出并全程保持更新提示、安装器失败握手恢复为可重试状态、安装器异常退出弹出官网兜底弹窗并上报、残留 ready/failed 握手事件先重置、冷却期跳过与过期重试、系统时间回拨、上次安装进程异常中断恢复、安装进程存活时等待不并发、检测到 `LiveMixStudio.exe` 旧实例时推迟安装且退出后重试、`install.lock` 释放 |
| `scripts/LiveMixStudio.nsi`（只读契约校验） | 安装器与客户端握手事件名（`LiveMixStudioUpdateSwapReady` / `LiveMixStudioUpdateSwapFailed`）、官网兜底地址一致；暂存目录 `.livemix-new`/`.livemix-old`、关键文件校验（`LiveMixStudio.exe`/`Qt6Core.dll`/`platforms/qwindows.dll`/`Uninstall.exe`）、解压后与目录切换前用 `SetOutPath "$TEMP"` 把安装器工作目录移出暂存目录（避免 Windows 拒绝重命名当前工作目录）、先通知就绪再切换目录、失败信号与回滚结构、失败/卸载清理暂存与备份目录（`/REBOOTOK`）、macOS 失败兜底保留待安装元数据 |

> Windows 模拟安装器用例通过 `ShellExecuteExW`（`runas` + `/S`）启动测试专用
> `fake_installer.exe`，由与安装包同目录的 `fake-installer.ini` 控制就绪/失败/直接退出等行为；
> 握手事件为会话级命名对象，因此相关用例使用全局命名互斥体串行执行，兼容 `run-soak.sh --parallel`。
> 15 分钟级安装器等待超时（`kWindowsInstallerWaitTimeoutMs`）与真实 NSIS 安装器目录切换/回滚仍需
> 实机安装包手工验证（见 TEST-PLAN.md 第 8 节）。

### tst_livemix_remote_services（12 个函数，需本地 mock + TLS 代理）

| 模块（clients/desktop/src） | 覆盖内容 |
|---|---|
| `api/AssetsClient` | `randomBgm`/`listSfx`/`randomImages`/`resourceUrl` 解析、坏数据过滤、数字 ID、查询参数、401/403/业务 code/500 错误保留状态与 body |
| `api/CapCutMateClient` | `uploadFile` multipart 与缺失文件、`createDraft` 递增 ID 与参数、`addVideos`（`video_infos`/`scene_timelines`/转场/缩放）、`addCaptions`/`addAudios`/`addImages` 请求体、`genVideo`/`genVideoStatus`、业务码错误、429 Retry-After 与 503 退避重试、`fetchDraftFiles` 空列表/按草稿注入失败 |
| `services/DraftDownloader` | 成功下载配置与素材、JSON 路径改写为剪映占位符、`material_save_mode=1`、提示文件、暂存目录清理、数据库记录回写；已下载复用不发请求；草稿根目录变更整体迁移；记录不存在/空 draft_id/空文件列表/素材 404 失败且不产出正式目录 |
| `services/DraftDownloadManager` | 单条下载、失败后重试、下载中取消并移除任务；批量 8 条下载 6 路并发与排队上限、完成态快照；单条失败隔离与仅重试失败项；批量取消清理全部任务 |
| `services/VideoExporter` | 完整云端合成→轮询→下载、续传跳过合成并保留已用时间、云端 failed 状态、下载 404 不留半成品、取消后不产出文件与任务清理 |
| `services/VideoExportManager` | 批量 3 路并发与排队、重复批量提示；按草稿注入失败后的失败隔离与仅重试失败项；processing 状态下批量取消与任务清理 |

### tst_livemix_ui（9 个函数，offscreen）

| 模块（clients/desktop/src） | 覆盖内容 |
|---|---|
| `ui/Overlays` | `ModalCard` 展开状态、重复设置不发信号、不可展开卡片忽略、宽度属性 |
| `ui/VideoPreview` | 全屏/还原按钮文案/tooltip/accessibleName/布局策略切换与按钮点击；`InvalidMedia` 提示并禁用播放/进度条；权限错误提示含“完全磁盘访问权限”；通用播放失败显示错误消息；`EndOfMedia` 保留末帧蒙层、重播入口与 `replayFromStart` 状态恢复 |
| `ui/ModelSelect` | 默认「自动」与选中标签；打开浮层、搜索过滤（ID / 中英文厂商别名）、无结果空状态；键盘上下选择 + 回车确认、Esc 只关闭下拉不改选择；点击模型行与「自动」恢复默认、程序化设置有效/未知 ID 回退 |

### mock-service-plane

`clients/desktop/tests/mock-service-plane/` 是客户端测试的本地服务替身，模拟：
`/v1/models`、豆包 ASR 异步任务/轮询与同步识别、Chat Completions（普通 + SSE）、
`/v1/images/generations`、后台版本检查 `/openapi/webui/v1/client-versions/latest`、
更新包下载 `/downloads/*`、心跳与问题上报、剪映小助手 `/openapi/capcut-mate/v1/*`、
素材服务 `/openapi/assets/v1/*` 与 mock 文件下载 `/mockfiles/*`。
提供运行配置（`asr_polls`、`llm_content`、更新版本/安装包/SHA、上报/心跳状态、生图图片、
mock 文件与草稿文件列表、云渲染状态、按草稿失败注入、文件延迟）、
故障注入（`status/delay/hang/disconnect/malformed/truncate`）、请求账本（含 JSON 请求体原文）
与跨 reset 的累计统计；可选启动本地 TLS MITM 代理以拦截固定内置域名。
详见 [mock-service-plane/README.md](mock-service-plane/README.md)。

## 零积分保障

1. `guard-no-billing.sh check-env` 拒绝环境中出现真实 API Key（只接受 `test-*` / `mock-*` 等占位值）。
2. 测试只连接 `127.0.0.1` 上的本地 mock（随机端口）；`run-tests.sh` 全局导出
   `LIVEMIX_BACKEND_URL="$MOCK_URL"`；`tst_livemix_update` 在无 mock 时指向 `127.0.0.1:1`
   而不是真实更新服务；API 测试使用占位 Key。
3. 每个 API 测试前通过 `/__admin/reset` 清空 mock 状态；测试结束后 `guard-no-billing.sh postcheck`
   基于**累计**统计校验：不允许出现未匹配路由请求，且所有请求 Host 必须为回环地址。
4. 测试代码不会读取真实用户配置；只写临时目录与 `LiveMixTests/LiveMixClientTests` 专属的
   Qt 标准路径，运行前后会自动清理。
5. 固定内置域名（capcut-mate / assets）通过本地 TLS MITM 代理拦截：`run-tests.sh` 启动 mock 时
   传入 `-proxy-listen` 与 `fixtures/` 测试证书并导出 `MOCK_HTTPS_PROXY` / `MOCK_CA_CERT`；测试进程
   通过 `QNetworkProxy::setApplicationProxy` 与 `QSslConfiguration::setDefaultConfiguration`
   信任测试 CA，代理只允许 3 个固定测试域名并转发到 mock。不修改系统 hosts/证书，不访问外网；
   环境变量缺失时固定域名用例自动跳过。

## 不改源码如何让真实客户端指向 mock

- **可配置项**：
  - 客户端隔离配置中的 `service.apiUrl` 指向 `http://127.0.0.1:<port>/v1`（LLM/ASR/翻译/生图/上报等共用）；
  - `LIVEMIX_BACKEND_URL=http://127.0.0.1:<port>`（版本检查/更新下载/心跳/上报）。
- **固定内置域名**（`capcut-mate.jcaigc.cn`、`assets.gogoshine.com`、`autosubrt.jcaigc.cn`）：
  不改 LiveMix 源码，由测试进程内的 `QNetworkProxy` 指向本地 TLS MITM 代理，配合测试 CA
  完成离线拦截（见上）；不需要 `mkcert` 或系统 hosts。若需在真实客户端联调，仍可使用
  hosts + mkcert 方案（建议隔离虚拟机）。（`tst_livemix_remote_services` 已覆盖剪映小助手/
  素材客户端与草稿下载、成片导出；oral/mixcut/digital 专用客户端与完整流水线仍见第 8 节。）

## 尚未覆盖（后续可补充）

- 客户端完整页面交互与主窗口流程（offscreen 已覆盖弹窗展开与视频预览状态）。
- 完整多阶段流水线串联（直播切片/智能口播/智能混剪/数字人端到端）与录音实时流重连。
- 真实 NSIS 安装包（需 `makensis` 构建）的实机目录切换/回滚、真实多开互斥与取消 UAC 授权；
  Windows 升级客户端侧握手/失败兜底已由模拟安装器覆盖。
- 真实应用进程的长时间资源采样（可由 `run-soak.sh` 在多轮测试层面提供部分保障）。
- 系统级权限（TCC）、磁盘写满、4GB+ 视频与超长 ASR 音频等边界场景。
