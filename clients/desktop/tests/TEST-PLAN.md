# LiveMix 客户端稳定性与可靠性测试方案

> 范围：仅桌面客户端 **LiveMix**（`clients/desktop/src`）。测试代码全部位于 `clients/desktop/tests/`，
> 不修改 LiveMix 源码 / CMakeLists / 构建产物，也不涉及 `skills`、`backend`、`frontend`。
> 全程 0 积分：所有网络请求只发往本地回环 mock 网关（含本地 TLS MITM 代理），
> 不使用真实 API Key 或付费接口，也不修改系统 hosts / 证书信任设置。

## 1. 测试目标

| 目标 | 说明 |
|---|---|
| **功能可靠** | 纯逻辑在边界输入、畸形输入与随机输入下不崩溃、不产生越界/重叠/错位结果。 |
| **故障可恢复** | 网络超时、断连、截断、5xx/429、坏 JSON、损坏本地文件、崩溃中断等场景能安全失败并可恢复。 |
| **数据不丢不坏** | 配置、SQLite 数据、ASR 缓存、待上报队列、待安装更新包在异常退出/损坏后保持一致性。 |
| **资源可控** | 并发任务、长音频、大量上报、批量下载/导出、旧日志/缓存/临时目录有上限，不留孤儿文件与进程。 |
| **零意外计费** | mock 账本累计审计 + 环境守卫 + 固定域名代理白名单，确保测试不会触达真实付费服务。 |

## 2. 多维度测试设计

| 维度 | 关注点 | 自动化载体 |
|---|---|---|
| **D1 逻辑与算法不变量** | ASR 解析、字幕拆条、口播剪口/B-Roll/字幕规划、混剪主镜头/画中画/场景区间、降噪 DSP、数据模型 JSON 迁移 | `tst_livemix_core`、`tst_livemix_logic` |
| **D2 配置与数据持久化** | 默认值/归一化、版本迁移、损坏配置回退、原子保存与权限、SQLite schema/CRUD/外键级联/旧库迁移、ASR 缓存隔离与损坏、缓存清理保护期 | `tst_livemix_persistence` |
| **D3 崩溃恢复与进程健壮性** | 中断录制/下载/任务恢复、配置与缓存目录探测、真实 SIGSEGV/SIGABRT/terminate/qFatal 崩溃记录、日志分日落盘/30 份轮转/不可写目录降级、设备指纹损坏修复与并发 | `tst_livemix_persistence`、`tst_livemix_process` + `livemix_probe` |
| **D4 网络容错与故障注入** | 请求超时、hang 取消、连接中断、响应截断、非 JSON、429 Retry-After 重试、5xx 离线切换、SSE 截断、下载 404/截断/取消、生图 503 重试/504 不重试 | `tst_livemix_resilience`、`tst_livemix_api` |
| **D5 遥测与后台链路** | 上报开关与手动反馈、去重窗口、敏感信息脱敏与日志压缩边界、离线队列落盘/上限/损坏清理/恢复补发、400 隔离、429 退避、500 离线、心跳负载、崩溃记录消费、多线程并发上报、连通性状态机 | `tst_livemix_telemetry` |
| **D6 自动升级** | 版本比较（含预发布/跳过）、带 `v` 前缀版本与展示去重、静默下载、SHA256 校验、HTTP 错误/截断拒绝落盘、幂等、待安装元数据/平台/版本/冷却/次数/安装包完整性校验；Windows 暂存目录 zip 更新包解压与安装器选择、命名事件就绪/失败握手、异常退出与残留事件重置、安装器启动失败/损坏包官网兜底、旧实例/安装存活/冷却/重试与锁释放状态机、启动时升级残留清理（孤儿安装包/解压目录/半成品/临时状态）、安装器脚本与客户端握手及清理契约 | `tst_livemix_update` + `fake_installer.exe` |
| **D7 本地媒体与外部进程** | ffprobe 探测、ffmpeg 提音频/裁剪/多区间拼接/截帧、HLS 转封装/复用/遗留 part 转正/完整性、无音轨与中文/Emoji 路径、ASR PCM 分片边界/上下文/二分/中止、WAV 写出、混剪抽帧/拼接 | `tst_livemix_logic`（缺少 ffmpeg 时跳过相关用例） |
| **D8 并发与长时稳定** | 多线程 HTTP 并发、4 写 + 4 读线程并发读写同一 SQLite、6 线程并发下载、8 线程并发上报、8 线程并发生成指纹、30 秒音频降噪、随机化 fuzz、55 条离线队列上限、完整套件循环验证 | `tst_livemix_resilience`、`tst_livemix_persistence`、`tst_livemix_telemetry`、`tst_livemix_logic`、`tst_livemix_process`、`run-soak.sh` |
| **D9 独立性与防扣费** | 真实密钥环境检查、mock 仅回环、请求账本未匹配路由审计、累计 Host 审计、更新测试强制指向 mock、固定域名 TLS 代理白名单 | `guard-no-billing.sh`、`run-tests.sh`、mock `lifetime_*` |
| **D10 固定域名服务与草稿/导出链路** | 本地 TLS MITM 代理拦截 `capcut-mate/assets`；素材服务解析与错误映射；剪映小助手上传/建草稿/添加视频/图片/字幕/音频/云渲染/文件列表/429/503 重试；草稿下载成功/复用/迁移/失败、批量 6 路并发/失败隔离/仅重试失败项/取消；成片导出成功/续传/失败/取消、批量 3 路并发/失败隔离/重试/取消 | `tst_livemix_remote_services` |
| **D11 GUI 与视频预览状态** | ModalCard 展开状态与信号；VideoPreviewCard 全屏/还原按钮文案、提示与布局策略；InvalidMedia / 权限拒绝 / 通用播放失败的提示与控件禁用；EndOfMedia 保留末帧蒙层与重播状态恢复（offscreen） | `tst_livemix_ui` |

## 3. 自动化套件清单

| 可执行文件 | 测试函数数 | Qt 统计通过数* | 主要覆盖 |
|---|---:|---:|---|
| `tst_livemix_core` | 21 | 23 | 原有纯逻辑：ASR 解析/缓存、字幕均衡拆条、口播剪口、混剪计划、MediaUtils |
| `tst_livemix_api` | 13 | 15 | 原有 API：HttpClient/AsrClient/LlmClient/OralAsrClient |
| `tst_livemix_persistence` | 33 | 35 | ConfigStore、ServiceEndpoints、DraftDirectory、CacheCleaner、MediaRepository（迁移/恢复/缓存/并发读写）、PromptCatalog |
| `tst_livemix_clip_queue` | 12 | 14 | 一键成片任务队列 FIFO/并发/同源互斥、参数快照、进度与草稿归属、失败重试、取消、退出中断恢复、并发预算 |
| `tst_livemix_logic` | 30 | 32 | AudioDenoiser、字幕/镜头 fuzz、场景区间 fuzz、音效目录、Digital/Studio/Oral 数据模型、TTS 文本切分、ffmpeg/ffprobe/AsrAudioChunker/HLS 录制生命周期/媒体边界 |
| `tst_livemix_resilience` | 25 | 27 | HttpClient/AsrClient/LlmClient/OralAsrClient/OralCoverClient 故障注入矩阵、并发请求与并发下载 |
| `tst_livemix_telemetry` | 11 | 13 | 上报队列/去重/脱敏/限流/隔离/心跳/崩溃消费/多线程并发上报/BackendConnectivity |
| `tst_livemix_process` | 10 | 12 | 日志落盘与轮转、fatal hook、真实信号崩溃报告、设备指纹 |
| `tst_livemix_update` | 23 | 25 | 版本检查、静默下载、校验、版本前缀展示、待安装元数据与安装包校验、启动时升级残留孤儿清理；Windows 暂存目录 zip 更新包、命名事件握手、失败兜底弹窗/上报、冷却/重试/多实例/锁状态机、NSIS 脚本握手与残留清理契约（offscreen） |
| `tst_livemix_remote_services` | 12 | 14 | TLS 代理拦截固定域名后的 AssetsClient、CapCutMateClient、DraftDownloader/Manager、VideoExporter/Manager |
| `tst_livemix_ui` | 9 | 11 | offscreen ModalCard / VideoPreviewCard 全屏、错误提示、结束态与重播状态、ModelSelect |
| **合计** | **199** | **221** | 221 通过 / 0 失败 / 0 跳过（mock、TLS 代理、本机 ffmpeg 均可用时；Windows 需管理员权限且未运行 LiveMixStudio.exe 时） |

\* Qt Test 统计包含每个套件的 `initTestCase` / `cleanupTestCase`。`tst_livemix_update` 与
`tst_livemix_ui` 在 `QT_QPA_PLATFORM=offscreen` 下运行（用例自身设置）。

> Windows 升级模拟用例通过 `ShellExecuteExW("runas", "/S")` 启动测试专用 `fake_installer.exe`：
> 可配置就绪/失败/直接退出/休眠行为，借助命名事件 `LiveMixStudioUpdateSwapReady` /
> `LiveMixStudioUpdateSwapFailed`、marker 文件与待安装元数据断言安装握手与状态机；未提权或本机
> 正在运行 `LiveMixStudio.exe` 时自动跳过。握手事件是会话级命名对象，用例内部使用全局命名互斥体
> 串行化，兼容 `run-soak.sh --parallel`。

> 依赖：CMake ≥ 3.21、Qt 6（Core/Gui/Network/Sql/Svg/Test/Widgets/Multimedia/MultimediaWidgets）、
> Go ≥ 1.22、python3、curl；本地媒体与视频预览用例额外需要 ffmpeg/ffprobe
> （优先 `LIVEMIX_FFMPEG_DIR`，其次 PATH / Homebrew）。

## 4. 故障注入用例矩阵

mock-service-plane 支持 `status / delay / hang / disconnect / malformed / truncate`，
`times/skip` 可注入一次性或连续故障；以下为自动化断言的核心组合：

| 故障 | 目标客户端 | 断言要点 |
|---|---|---|
| `hang` + 短超时 | HttpClient | 在超时窗口内返回 `networkOk=false`、`HTTP 0`、错误含“超时”，后续请求恢复 |
| `hang` + `shouldAbort` | HttpClient / AsrClient / `downloadToFile` | 取消在约 120ms 轮询内生效，错误含“取消”，不落目标文件；已提交 ASR 不重复提交 |
| `disconnect` ×2 | HttpClient / LlmClient | Qt 自动重放一次幂等 GET 后仍失败；LlmClient 重试一次后返回错误，不产出半成品 |
| `truncate` | HttpClient / LlmClient / `downloadToFile` / UpdateService 下载 | `networkOk=false`；半截 JSON 不被当作对象；下载/更新包不 commit、不落待安装 |
| `malformed` | HttpClient / OralAsr / OralCover | HTTP 200 但 JSON 非法时 `json` 为空且优雅失败/由上层校验 |
| `status 400` | 上报 / 生图 / 素材服务 | 上报移入 `rejected/` 不重试；生图失败且只请求一次；素材服务错误保留状态与 body |
| `status 429 + Retry-After` | 上报 / LlmClient / CapCutMateClient | 按 Retry-After 延迟重试并成功，状态保持在线 |
| `status 500/503` | 上报 / 心跳 / 生图 / 检查更新 / CapCutMateClient | 可达性判定与离线切换；生图 503 重试一次、504 不重试；剪映小助手 503 重试后成功 |
| `status 404` | 检查更新 / 下载 / 草稿素材 / 成片下载 | 更新检查无新版本；下载报“文件不存在”且不留文件；草稿素材失败不产出正式目录 |
| `delay` | 并发 HttpClient / 并发下载 / 草稿批量 / 成片批量 | 8 线程 × 3 轮并发全部成功；6/3 路并发上限与排队数可观察 |
| 业务 code 非 0 | AssetsClient / CapCutMateClient | HTTP 200 响应中的错误码/消息原样返回，不当作成功 |
| 按草稿 ID 注入失败 | 草稿/成片批量队列 | 单条失败不影响同批其它项；仅失败项被重试，成功后批次全部完成 |

## 5. 稳定性与不变量验证

- **随机化 fuzz**（固定种子可复现）：字幕拆条/规划 120 轮、镜头规划 60 轮、场景区间 300 轮、
  字幕时间对齐 200 轮、降噪随机长度/声道 80 轮、TTS 文案切分边界。断言时间单调、不重叠、
  不越界、文本非空，不出现 NaN/Inf 或无限递归。
- **并发**：8 线程 HTTP、4 写 + 4 读线程并发读写 SQLite、6 线程并发下载、
  8 线程并发上报、8 线程首次生成设备指纹；草稿下载 6 路并发、成片导出 3 路并发与排队上限。
- **上限与配额**：离线待上报队列最多保留 50 份；日志最多保留 30 个日期文件；上报压缩日志
  ≤60KB 且 UTF-8 截断安全；缓存清理保留 10 分钟保护期内文件与 24 小时内任务目录。
- **真实进程崩溃**：子进程探针逐个触发 SIGSEGV / abort / 未捕获异常 / qFatal，校验崩溃文件
  字段、单次记录不重复、fatal 记录附带近期日志；日志不可写时降级到 stderr 且 `recentLog` 可用。
- **本地媒体**：基于 ffmpeg 生成合成视频与 HLS 流，真实执行探测、提取 MP3、裁剪、多区间合并、
  截帧、HLS 转封装/复用/遗留 `index-*.part.mp4` 转正/完整性判断、无音轨视频、中文/Emoji 路径、
  PCM 分片（含 Split/Abort/非法参数/WAV 头校验）。
- **固定域名链路**：本地 TLS MITM 代理仅允许 `capcut-mate.jcaigc.cn` / `assets.gogoshine.com` /
  `autosubrt.jcaigc.cn`，使用测试 CA 签发证书并注入测试进程的默认 SSL 配置；覆盖素材服务解析、
  剪映小助手接口与重试、草稿下载本地化/复用/迁移、成片合成/续传/下载与批量队列。
- **offscreen UI**：ModalCard 展开信号、VideoPreviewCard 全屏/还原按钮与布局策略、
  InvalidMedia/权限/播放失败提示与控制条禁用、EndOfMedia 结束态蒙层与重播状态恢复。
- **Windows 升级安装（模拟安装器）**：真实复制/解压 zip 更新包（含嵌套目录与非 setup exe 干扰项），
  以 `ShellExecuteExW` 启动模拟安装器，覆盖命名事件就绪握手后保持提示并退出、失败握手恢复可重试、
  异常退出/残留事件重置后的官网兜底弹窗与 `update_failed` 上报队列、冷却期/过期重试/时间回拨、
  上次安装进程中断恢复、安装进程存活不并发、旧 `LiveMixStudio.exe` 占用时推迟并在退出后重试、
  `install.lock` 释放，以及安装器脚本与客户端握手事件名/兜底地址、安装器工作目录移出暂存目录的顺序契约校验。
- **循环验证**：`run-soak.sh --iterations N [--parallel P]` 连续运行完整套件，每轮检查退出码、
  防扣费审计、临时目录不增长，结束后统一检查无残留 `livemix_probe` 与 `mock-service-plane` 进程。
  并行模式下每个 worker 通过 `LIVEMIX_TEST_NAMESPACE` 使用独立的 Qt 标准路径
  （`LiveMixTests_<ns>` / `LiveMixClientTests_<ns>`）、独立 mock 与 TLS 代理端口、独立临时目录
  和独立构建目录（`LIVEMIX_TEST_BUILD_DIR` 复用增量构建），不会互相清理或覆盖。

## 6. 零积分与外连阻断

1. `guard-no-billing.sh check-env`：启动测试前拒绝环境中出现疑似真实密钥。
2. `preflight`：校验 mock 地址为回环地址且 `/health` 可用。
3. 客户端配置 `service.apiUrl` 与 `LIVEMIX_BACKEND_URL` 均指向本地 mock；`run-tests.sh`
   全局导出 `LIVEMIX_BACKEND_URL="$MOCK_URL"`；`tst_livemix_update` 在未提供 mock 时把
   后台地址指向 `http://127.0.0.1:1`（失败关闭），不会回落到真实更新服务。
4. `postcheck`：基于 mock **跨 `/__admin/reset` 的累计统计** 检查 `lifetime_unmatched=0`
   且 `lifetime_hosts` 全部为回环地址；修复了旧版只看最后一次 reset 后账本的盲区。
5. 测试只写临时目录与 `LiveMixTests/LiveMixClientTests` 专属 Qt 标准路径，`run-tests.sh`
   前后清理这些路径，不触碰正式应用 `LiveMix/LiveMix Studio` 的配置/缓存/日志。
6. 固定内置域名：mock 随测试启动本地 TLS MITM 代理（`-proxy-listen` + 仓库内测试证书
   `clients/desktop/tests/fixtures/`），测试进程通过 `QNetworkProxy` 把请求导向该代理并用
   `QSslConfiguration::setDefaultConfiguration` 信任测试 CA；代理只允许 3 个固定测试域名，
   终止 TLS 后将请求交给 mock 路由并把 Host 规范为回环地址，不修改系统 hosts、不安装系统证书、
   不访问外网；`MOCK_HTTPS_PROXY` / `MOCK_CA_CERT` 未提供时相关用例自动跳过。

## 7. 运行方式

```bash
# 全量离线测试（推荐）
clients/desktop/tests/run-tests.sh

# 稳定性循环（默认 3 轮）
clients/desktop/tests/run-soak.sh --iterations 3

# 并行加速：4 个 worker 同时跑 10 轮（每个 worker 独立 mock/代理/标准路径/构建目录）
clients/desktop/tests/run-soak.sh --iterations 10 --parallel 4

# 单独运行（需先启动 mock，或设置 MOCK_URL；固定域名用例还需代理环境变量）
cmake -S clients/desktop/tests -B /tmp/livemix-client-tests -DCMAKE_PREFIX_PATH=/opt/homebrew/opt/qt
cmake --build /tmp/livemix-client-tests -j 8
MOCK_URL=http://127.0.0.1:18080 /tmp/livemix-client-tests/tst_livemix_resilience
```

## 8. 尚未自动化的场景（手工 / 端到端补充方案）

以下场景仍未纳入自动化套件、也尚未执行（已完成自动化的部分见“已自动化”括注），
建议在隔离虚拟机中按清单验证：

| 场景 | 建议步骤 / 断言 |
|---|---|
| **GUI 主流程与页面交互** | 真机启动 LiveMixStudio：添加素材、拖拽导入、切页、任务中心刷新、结果页固定页头与滚动；设置页与设计稿 1:1 对照；弹窗打开/关闭与全屏过渡动画。（已自动化：ModalCard/VideoPreviewCard 的展开、错误提示、结束态与重播状态） |
| **完整长任务流水线（0 积分）** | 配置 `service.apiUrl` 与 `LIVEMIX_BACKEND_URL` 指向 mock，固定域名走本地 TLS 代理；跑完整的直播切片/智能口播/智能混剪/数字人流水线，校验 ASR 分片缓存命中 0 次调用、超时不重复提交、断网恢复续跑、取消后不写脏草稿。（已自动化：固定域名的 CapCutMateClient/AssetsClient、草稿下载本地化、成片导出与批量队列；完整多阶段流水线串联仍手工） |
| **直播录制实时流** | 本地 loopback 推流：断流重连、时间戳跳变、录制中退出恢复、长时间录制磁盘增长。（已自动化：合成 HLS 的 `ensureRecordingMp4` 转封装/复用/遗留 part 转正/完整性、无音轨与中文/Emoji 路径） |
| **草稿下载 / 成片导出弹窗** | 真机批量导出弹窗：关闭弹窗不中断任务、进度条/状态栏/结果卡片同步、重试按钮交互。（已自动化：6 路草稿 / 3 路成片批处理并发、单条失败隔离、仅重试失败项、取消、缓存复用/迁移） |
| **真实自动升级安装** | 签名 DMG/NSIS 覆盖安装成功与失败回退、真实 NSIS 暂存目录切换与 15 分钟安装器等待超时、`install.lock` 多开互斥、安装中重启恢复、取消管理员授权进入冷却期、安装脚本退出码上报。（已自动化：检查/下载/SHA256/待安装元数据与安装包校验；Windows 客户端侧命名事件握手、zip 更新包解压选择、失败/异常退出/超时外的状态机与官网兜底弹窗/上报，通过模拟安装器 `fake_installer.exe` 驱动；NSIS 脚本握手事件名、工作目录移出暂存目录顺序与关键结构做只读契约校验） |
| **长时稳定性（2–4 小时）** | 真实客户端循环跑 mock 任务，每 15 分钟采样 RSS / 句柄 / 子进程数 / 缓存目录大小；系统睡眠唤醒、Wi-Fi 断开恢复、反复开关设置页与弹窗。（已自动化：测试套件 3 轮 soak 与并发/长音频用例） |
| **磁盘与权限异常** | TCC 拒绝访问、磁盘剩余空间不足（缓存清理/保存/导出）、只读输出目录下导出。 |
| **媒体边界素材** | 4GB+ 长视频、VFR/可变帧率、损坏 MP4、超长 ASR 音频（>1 小时）、HLS 含不连续时间戳、单文件 >100MB。（已自动化：损坏/垃圾文件、无音轨视频、中文/Emoji 路径、短视频 HLS 分片） |
| **隐私与脱敏人工审计** | 检查真实日志/崩溃报告/上报 JSON 不含 API Key、Bearer 令牌、签名 URL query；关闭自动上报后仅手动反馈可发送。（已自动化：常见兜底脱敏、日志压缩边界；组合格式见第 9 节缺口） |

## 9. 测试过程中观察到的产品行为（未修改源码，建议关注）

以下行为已由现有用例按“当前实现”验证或规避；不阻塞测试通过，但属于后续可靠性/安全改进候选：

1. **上报脱敏组合格式存在遗漏**：`TelemetryService.cpp` 的 `redactText` 中
   `(?i)(authorization\s*[:=]\s*)\S+` 只替换 `Authorization:` 后的第一个空白分隔词，
   `Authorization: Bearer <token>` 会变成 `Authorization: *** <token>`，令牌仍以明文留在
   日志/上报详情中；单独出现 `Bearer <token>` 或 `sk-xxxx` 则会正确脱敏。建议同时考虑
   带认证方案的组合写法。
2. **上报积压 >20 条时的补发节奏**：`flushPending()` 每轮最多发送 20 条，成功回调删除文件后
   不会立即调度下一轮，剩余队列需等待下一次心跳/配置刷新/失败重试触发。大批离线积压
   （上限 50 条）可能长时间滞留，建议成功后若仍有积压则继续调度。
3. **中断恢复残留临时文件**：`MediaRepository::recoverInterrupted()` 仅在正式 MP4 缺失时清理
   `.part` / `.normalizing.mp4`；正式文件已存在时残留临时文件不会被清理。
4. **配置路径空白未归一化**：`ConfigStore::normalized()` 对 `service.apiUrl` 等执行 `trimmed()`，
   但 `storage.recordingDir/exportDir/cacheDir` 仅做 `QDir::cleanPath`，通过 `setConfig()` 写入
   带首尾空格的路径会原样持久化（`load()` 时才会 trim）。界面通常传入干净路径，影响有限。
5. **任务更新对不存在的 ID 返回成功**：`updateClipTask()` / `incrementClipTaskDrafts()` /
   `finishClipTask()` 在 SQL 执行成功但影响 0 行时仍返回 `true`，调用方无法感知记录已不存在。
6. **`shortOralCaption()` 无逗号超长句**：首句超过 `maxLength` 且不含逗号时会原样返回整句
   （不截断、不追加省略号），可能影响结果页标题展示宽度。
7. **`detectSceneCuts()` 失败与“无切点”不可区分**：ffmpeg 输入缺失/执行失败时仍返回 `true`
   且 `cuts` 为空，上层只能得到兜底结果，无法上报解析失败。
8. **HTTP 错误友好文案分支不可达**：`AssetsClient::checkResponse` 与
   `CapCutMateClient::checkEnvelope` 先判断 `!response.networkOk`；但 Qt 对 HTTP 401/403/5xx
   会把 QNetworkReply 标记为错误（`networkOk=false`），导致 401 鉴权、403 权限、HTTP 500 等
   专用中文提示分支实际走不到，错误信息只保留 Qt 文案并追加带状态码/响应体的技术诊断。
   （自动化用例已按实际行为断言状态码/响应体仍在错误中保留。）

## 10. 退出准则

- `run-tests.sh` 全部 11 个套件通过（220 passed / 0 failed / 0 skipped，mock、TLS 代理、
  本机 ffmpeg、Windows 管理员权限均可用时），累计账本 `unmatched=0` 且 Host 全为回环。
- `run-soak.sh --iterations 3` 或 `run-soak.sh --iterations 10 --parallel 4` 连续通过，
  无临时目录/进程/测试专属标准路径残留。
- 每次改动客户端网络、持久化、更新、遥测、媒体处理、草稿下载/成片导出、固定域名客户端或
  视频预览逻辑后，至少运行全量套件；涉及真实安装器、完整流水线或系统权限的改动，按第 8 节
  清单补充手工验证。
