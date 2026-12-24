# LiveMix 客户端 20 轮并行稳定性测试报告（Windows）

- **测试日期**：2026-12-24
- **测试对象**：LiveMix 桌面客户端（仅客户端测试工程 `tests/livemix-client`，编译 `LiveMix/src`；未修改任何客户端源码）
- **测试类型**：自动化离线稳定性循环（0 积分）
- **代码版本**：`main` @ `7d5fe5e`（工作区仅含本次 Windows 测试可移植性适配，见第 2 节；`LiveMix/src` 无改动）
- **结果概览**：20/20 轮完成，200/200 次套件执行；累计 **3537 passed / 83 failed / 40 skipped**；
  其中 80 个为每轮稳定复现的失败，3 个为并发时序偶发失败。

## 1. 测试环境

| 项目 | 配置 |
|---|---|
| 操作系统 | Windows 10 专业版 10.0.19045（Build 19045） |
| 处理器 / 内存 | Intel Core i5-14400（10 核 / 16 逻辑核），31.8 GB |
| 编译器 | MSVC 14.44.35207（Visual Studio 2022 Professional，`Visual Studio 17 2022` x64） |
| Qt | 6.12.0 `msvc2022_64`（Debug） |
| CMake | 4.5.2 |
| Go | go1.25.13 windows/amd64 |
| ffmpeg / ffprobe | ffmpeg 6.1.1-full_build-www.gyan.dev（`C:\Windows\System32`） |
| Python | 3.12.7 embeddable（仅用于运行防扣费守卫与端口分配，未写入仓库） |

并发配置：4 个 worker，每个 worker 顺序执行 5 轮；每轮拥有独立的 `LIVEMIX_TEST_NAMESPACE`、
临时 mock 服务与 TLS MITM 代理端口（随机空闲端口）、测试日志目录。测试工程在计时前已提前以
Debug 配置编译完成（`cmake -S tests/livemix-client -B ... -G "Visual Studio 17 2022" -A x64`）。
每轮执行 10 个套件，共 20 × 10 = 200 次套件执行。

测试期间本机有一个正在运行的客户端实例：
`F:\Project\GitHub\live-mixer\LiveMix\build\Debug\LiveMixStudio.exe`（PID 27064），
导致更新套件中 1 条依赖“无其它实例运行”的用例按设计跳过（见 5.4）。

## 2. Windows 运行适配与测试工程改动

仓库自带的 `run-tests.sh` / `run-soak.sh` 以 macOS/POSIX 为前提（Homebrew Qt 探测、单配置构建产物
路径、`pgrep`、系统 `python3` 等），且本机无系统 Python。本次做了两类**仅测试侧**的适配：

1. **测试源码可移植性修复（8 个文件，均位于 `tests/livemix-client/`，未提交）**
   - `CMakeLists.txt`：MSVC 增加 `/utf-8`；Windows 为 `tst_livemix_logic` / `tst_livemix_ui`
     链接 `Rstrtmgr`（`FfmpegUtils` 使用 Restart Manager）。
   - `livemix_probe.cpp`：Windows Debug CRT 下调用 `_set_abort_behavior` 关闭 `abort()`
     调试对话框（仅影响探针进程，避免用例挂起）。
   - `tst_livemix_logic.cpp`：`LIVEMIX_FFMPEG_DIR` 假可执行文件按平台使用 `ffmpeg.exe`；
     `recordingMp4Path` 用例改用平台真实路径替代 POSIX 风格的 `"/a/b/..."`。
   - `tst_livemix_persistence.cpp`：`setFileAge` 在 Windows 使用
     `CreateFileW(FILE_FLAG_BACKUP_SEMANTICS)` + `SetFileTime` 设置目录/文件时间；修正 Qt 6.12
     两参数 `setFileTime` 编译错误。
   - `tst_livemix_process.cpp`：探针路径在 Windows 带 `.exe`。
   - `tst_livemix_telemetry.cpp`：上报 `platform` 期望值按 OS 推导（`windows` / `macos` / 其它）。
   - `tst_livemix_ui.cpp`：MSVC 成员函数符号修饰含访问级别，改用真实鼠标事件点击重播图元，
     替代 `#define private public` 直接调用私有方法；播放错误用例改用真实测试视频并等待
     `LoadedMedia`，避免异步 `LoadingMedia`/`InvalidMedia` 覆盖注入的错误文案。
   - `tst_livemix_update.cpp`：Windows 使用 `tasklist` 检测 `LiveMixStudio.exe`，使“其它实例正在
     运行则跳过待安装校验”的设计意图在 Windows 生效。
2. **Windows 等价编排脚本（位于仓库外 `C:\Users\Administrator\livemix-test-tools\soak_orchestrator.py`）**
   按 `run-tests.sh` / `run-soak.sh` 的相同流程执行：每轮在回环随机端口启动独立
   `mock-service-plane`（HTTP + TLS MITM 代理）→ 执行 `guard-no-billing.sh preflight` →
   依次运行 10 个 Qt Test 套件（`-o <log>,txt`）→ 读取 mock 累计账本 → 执行
   `guard-no-billing.sh postcheck` → 停止 mock、清理测试临时目录与 Qt 标准路径 → 检查残留进程。
   与 `run-soak.sh` 的差异：单个套件失败不中止后续套件/后续轮次，完整采集 20 轮结果（本次存在
   确定性失败，标准 soak 会在第一轮即退出）。

执行命令：

```bash
python soak_orchestrator.py --iterations 20 --parallel 4 --run-id 20261224-20x4
```

原始日志与逐轮 JSON 结果保留在
`C:\Users\Administrator\livemix-test-tools\soak-results\20261224-20x4`（共 301 个日志文件、20 份
`round-*.json`、`summary.json`，约 1.9 MB）。

## 3. 总体结果

| 指标 | 结果 |
|---|---:|
| 总轮数 / 完成轮数 | 20 / 20 完成（4 worker × 5 轮） |
| 退出码（编排器） | 0（全部轮次执行完，无编排异常） |
| 套件执行次数 | 200（20 × 10），无超时、无套件崩溃中断 |
| 每轮 Qt Test 项数 | 183（162 业务测试函数 + 各套件 `initTestCase` / `cleanupTestCase` / 钩子） |
| 20 轮累计项数 | 3660 |
| 20 轮累计通过 | **3537 passed** |
| 20 轮累计失败 | **83 failed**（80 确定性 + 3 并发偶发） |
| 20 轮累计跳过 | **40 skipped**（每轮 2 条固定跳过） |
| blacklisted | 0 |
| 完全通过的轮次 | 0 / 20（每轮均有确定性失败） |
| 完全通过的套件轮次 | 187 / 200 |
| 总墙钟耗时（不含预编译） | **658.2 秒（约 10 分 58 秒）** |
| 单轮耗时（min–max / 平均 / 标准差） | 129.41–132.41 秒 / 131.01 秒 / 0.87 秒 |

说明：20 轮中 17 轮为 `177 passed / 4 failed / 2 skipped`，3 轮（第 5、9、20 轮）因
`tst_livemix_remote_services` 偶发并发失败为 `176 passed / 5 failed / 2 skipped`。

### 3.1 各套件结果（20 轮汇总）

| 套件 | 每轮通过/失败/跳过 | 20 轮通过 | 20 轮失败 | 20 轮跳过 | 通过轮次 | 单轮耗时 min–max（ms） | 平均耗时（ms） |
|---|---:|---:|---:|---:|---:|---:|---:|
| `tst_livemix_core` | 21 / 0 / 0 | 420 | 0 | 0 | 20 / 20 | 31–141 | 46.1 |
| `tst_livemix_api` | 12 / 0 / 0 | 240 | 0 | 0 | 20 / 20 | 9438–10469 | 9990.7 |
| `tst_livemix_persistence` | 31 / 0 / 1 | 620 | 0 | 20 | 20 / 20 | 329–500 | 380.6 |
| `tst_livemix_logic` | 30 / 1 / 0 | 600 | 20 | 0 | 0 / 20 | 54000–55219 | 54492.1 |
| `tst_livemix_resilience` | 27 / 0 / 0 | 540 | 0 | 0 | 20 / 20 | 9157–10719 | 9936.8 |
| `tst_livemix_telemetry` | 13 / 0 / 0 | 260 | 0 | 0 | 20 / 20 | 6453–6875 | 6582.8 |
| `tst_livemix_process` | 9 / 3 / 0 | 180 | 60 | 0 | 0 / 20 | 30421–30578 | 30480.2 |
| `tst_livemix_update` | 9 / 0 / 1 | 180 | 0 | 20 | 20 / 20 | 3141–3796 | 3303.2 |
| `tst_livemix_remote_services` | 14 / 0 / 0（17 轮）<br>13 / 1 / 0（3 轮） | 277 | 3 | 0 | 17 / 20 | 13625–14313 | 13868.8 |
| `tst_livemix_ui` | 11 / 0 / 0 | 220 | 0 | 0 | 20 / 20 | 953–1141 | 1025.8 |
| **合计（每轮 183 项）** | — | **3537** | **83** | **40** | **187 / 200** | — | — |

### 3.2 每 worker 每轮耗时（秒）

| Worker | 第 1 轮 | 第 2 轮 | 第 3 轮 | 第 4 轮 | 第 5 轮 |
|---|---:|---:|---:|---:|---:|
| w1（轮次 1/5/9/13/17） | 132.41 | 131.72 | 130.94 | 130.05 | 130.58 |
| w2（轮次 2/6/10/14/18） | 132.38 | 132.05 | 131.09 | 130.92 | 131.53 |
| w3（轮次 3/7/11/15/19） | 131.34 | 130.31 | 130.88 | 130.03 | 129.41 |
| w4（轮次 4/8/12/16/20） | 132.39 | 131.03 | 130.08 | 130.72 | 130.34 |

## 4. 失败明细与根因

### 4.1 `TestLiveMixLogic::ffmpegHlsRecordingLifecycle`（20 / 20 轮失败，真实产品缺陷）

- **失败断言**：`tst_livemix_logic.cpp:1832` `QVERIFY(promoted)`（`promoted` 为 `false`）。
- **日志现象**：`promoteFile` 连续 12 次重试 `MoveFileExW` 失败，Win32 错误 32
  （`ERROR_SHARING_VIOLATION`，文件被占用），耗时约 25 秒；Restart Manager 报告占用源文件的
  进程就是测试进程自身（`tst_livemix_logic.exe`）。最终走兜底分支：返回 `index-XXXX.part.mp4`
  路径，`promoted=false`。
- **根因**：`LiveMix/src/media/FfmpegUtils.cpp:1086-1096` 在 `ensureRecordingMp4` 函数栈上创建
  `QTemporaryFile tempOutput` 并调用 `close()`，随后在 `1163` 行对其文件执行 `MoveFileExW`。
  在 Qt 6.12 / Windows 上，`QTemporaryFile::close()` 后对象存活期间底层文件句柄仍被锁定，直到
  对象析构才释放。独立最小复现确认：
  - 普通 `QFile` open+close 后 `MoveFileEx` 成功（`err=0`）；
  - `QTemporaryFile` close 后立即 `MoveFileEx` 失败（`err=32`）；
  - 同一 `QTemporaryFile` 析构后再 `MoveFileEx` 成功（`err=0`）。
- **影响**：Windows 上 HLS 录像首次合成 MP4 时无法转正为 `index.mp4`，返回 `.part.mp4` 路径并
  产生约 25 秒重试延迟；后续任务只能走“遗留 part 重试转正”分支且同样失败。属于跨平台功能缺陷
  （macOS 上因允许对打开文件改名/删除而未暴露）。
- **修复建议（本次未改产品源码）**：在 `ensureRecordingMp4` 中缩短 `QTemporaryFile` 生命周期
  （例如用内层作用域创建临时文件，调用 `setAutoRemove(false)` 后离开作用域析构，再执行
  `promoteFile(tempPath, outputPath)`），或改用不长期持有句柄的临时文件名方案。

### 4.2 `TestLiveMixRemoteServices` 批量草稿下载并发偶发失败（3 / 20 轮，真实产品并发缺陷）

- **失败用例与轮次**：
  - 第 5 轮（w1）：`draftDownloadManagerBatchFailureIsolationAndRetry`，`snapshot.doneCount`
    实际 1、期望 2（`tst_livemix_remote_services.cpp:1184`）；
  - 第 9、20 轮：`draftDownloadManagerBatchConcurrency`，`snapshot.doneCount` 实际 7、
    期望 8（`tst_livemix_remote_services.cpp:1135`）。
- **日志现象**：失败条目的错误为
  `无法创建草稿暂存目录：<draftRoot>/.livemix-staging/<title>_<draftId>`
  （`CapCutMateClient::downloadDraft`，`LiveMix/src/api/CapCutMateClient.cpp:1124-1129`）。
- **根因**：`DraftDownloadManager` 使用多线程并行下载（批量用例并发 3–6 条），多个线程几乎同时
  对同一尚未创建的父目录 `.livemix-staging` 调用 `QDir().mkpath(stagingDir)`。Windows 上
  `QDir::mkpath` 并发创建共享父目录存在竞态，竞争失败线程拿到 `false` 后直接判定下载失败。
  最小复现（6 线程同步启动、创建同一新父目录下的不同子目录）在 Windows 上 300/300 次迭代均出现
  失败（每轮 5/6 线程失败），验证了该竞态。另 `LiveMix/src/services/DraftDownloader.cpp:152`
  的 `QDir().mkpath(m_draftRoot)` 在多下载任务共享根目录时存在同类竞态。
- **影响**：批量下载草稿时偶发个别任务失败（本轮 4 并发压力下 40 次批量用例失败 3 次，约 7.5%），
  与网络/服务无关；一旦触发即整条草稿下载失败，需用户手工重试。
- **修复建议（本次未改产品源码）**：`mkpath` 返回 `false` 时若 `QFileInfo(path).isDir()` 为真则
  视为成功；或在启动批量任务前由单线程预创建 `targetRoot` 与 `.livemix-staging`，并用互斥保护
  目录创建。

### 4.3 `tst_livemix_process` 崩溃上报用例（3 条，20 / 20 轮失败，Windows 平台语义未适配）

| 用例 | 失败原因 | Windows 实际行为 |
|---|---|---|
| `crashSegvWritesReport` | 期望 1 个崩溃文件，实际 0 | 探针调用 `raise(SIGSEGV)`，MSVC CRT 直接以退出码 3 终止，不进入 `SetUnhandledExceptionFilter`；产品 Windows 崩溃处理仅捕获 SEH 未处理异常并写 `kind=exception` |
| `crashAbortWritesReport` | 期望 1 个崩溃文件，实际 0 | 探针调用 `abort()`，CRT 以退出码 3 终止；`CrashHandler` 在 Windows 未安装 SIGABRT 处理；预期 `kind=signal` / `signalName=SIGABRT` 为 POSIX 语义 |
| `crashTerminateWritesReport` | 期望 `kind=terminate`，实际 `kind=exception` | 未捕获 C++ 异常在 MSVC 下以 SEH 异常码 `0xE06D7363` 进入 Windows 过滤器，写出 `kind=exception`、`message=exceptionCode=0xE06D7363` |

补充：`crashFatalWritesSingleReportWithLog` 与 `fatalHookRunsBeforeAbort` 两个用例通过，但在 Windows
Debug 构建下 `qFatal()` 后进程不会在 `runProbe` 的 15 秒等待内退出，由 `runProbe` 超时 `kill()`
后按 `CrashExit` 判定通过；这使 `tst_livemix_process` 每轮耗时固定在约 30.5 秒。建议 Windows 适配时
同步评估该超时退出行为，并让探针按 Windows SEH 语义触发/断言崩溃上报（或对不支持的 `abort`
场景做平台条件跳过）。

### 4.4 固定跳过项（每轮 2 条，20 轮共 40 次）

| 套件 / 用例 | 跳过原因 | 备注 |
|---|---|---|
| `tst_livemix_persistence::recordingServiceRejectsDuplicateUri` | `QSKIP`：依赖 POSIX shell 脚本模拟 ffmpeg（Windows 用例内显式跳过，`tst_livemix_persistence.cpp:1802`） | 测试设计内跳过 |
| `tst_livemix_update::pendingInstallRejectsTamperedOrMissingPackage` | 本机正在运行 `LiveMixStudio.exe`（PID 27064），按设计跳过 | 关闭客户端后可覆盖该用例 |

## 5. 零积分与外连审计

每轮均由 `run-tests.sh` 等价流程执行 `guard-no-billing.sh preflight` 与 `postcheck`，并读取当轮
mock 累计账本（每轮为全新 mock 进程）：

| 指标 | 20 轮累计 / 结果 |
|---|---:|
| `preflight` 通过次数 | 20 / 20 |
| `postcheck` 通过次数 | 20 / 20 |
| mock 累计请求总数 | 6439（每轮 312–323） |
| 未匹配路由请求（`lifetime_unmatched`） | **0** |
| 故障注入命中请求（预期） | 1520 |
| 主动中止请求（预期，含取消/超时） | 180 |
| 非回环 Host 请求 | **0** |
| Host 审计 | 全部为 `127.0.0.1:<随机端口>`（20 个独立端口） |
| 真实 API Key / 付费接口调用 | 0 |

说明：`faulted` 与 `aborted` 来自故障注入及取消/超时用例的预期行为，不是失败；固定域名
（capcut-mate / assets / autosubrt）由每轮本地 mock 的 TLS MITM 代理拦截（白名单域名），未修改
系统 hosts/证书，未访问外网。

## 6. 清理与残留检查

- 20 / 20 轮每轮结束时清理检查均为 0 残留（`leftover_paths` 为空）；全局检查
  `leftover_temp_dirs=[]`、`leftover_standard_paths=[]`。
- 20 轮结束后无残留 `livemix_probe.exe`、`mock-service-plane.exe` 或 `tst_livemix_*` 进程；
  运行中的 `LiveMixStudio.exe`（PID 27064）未被触碰且仍在运行。
- 编排器无异常（`errors` 为空），所有轮次均完整执行 10 个套件并产出结果 JSON；原始日志保留在
  `C:\Users\Administrator\livemix-test-tools\soak-results\20261224-20x4`。

## 7. 结论与建议

**结论**：Windows 下 20 轮 × 10 套件全量循环可稳定执行（轮耗时 129.4–132.4s，波动标准差
0.87s；防扣费守卫 20/20 通过；无端口、进程、临时目录残留），但当前**不是全绿**：

- **2 个真实 Windows 产品缺陷**：
  1. **P0 确定性**：`FfmpegUtils::ensureRecordingMp4` 中 `QTemporaryFile` 句柄生命周期导致
     `MoveFileEx` 被占用，HLS 录像合成 MP4 无法转正（20/20 轮失败，约 25s 无效重试）；
  2. **P1 偶发并发**：`CapCutMateClient::downloadDraft` / `DraftDownloader` 并发 `QDir::mkpath`
     创建共享父目录竞态，批量草稿下载偶发失败（20 轮中 3 轮、40 次批量用例失败 3 次）。
- **3 个 Windows 崩溃测试/探针语义差异**：`raise(SIGSEGV)` / `abort()` / 未捕获 C++ 异常在
  MSVC 下与 POSIX 信号/terminate 语义不同，测试仍按 POSIX 断言，导致 `tst_livemix_process`
  3 条用例每轮失败；同时 `qFatal` 探针在 Debug 下需等待 15s 超时 kill（2 条用例通过但耗时）。
- **2 个固定跳过**：1 条为 Windows 测试设计跳过（POSIX shell 模拟 ffmpeg），1 条因本机
  `LiveMixStudio.exe` 正在运行（关闭客户端后可覆盖）。

**建议后续动作（按优先级）**：
1. 修复 `LiveMix/src/media/FfmpegUtils.cpp` 中 `ensureRecordingMp4` 的临时文件生命周期，复测
   `tst_livemix_logic`（预期由 30 passed / 1 failed 变为 31 passed）。
2. 修复 `CapCutMateClient::downloadDraft` / `DraftDownloader` 的并发目录创建竞态，并以 4 并发
   重跑 `tst_livemix_remote_services` 多轮确认（当前基线 17/20 通过）。
3. 为 `tst_livemix_process` 与 `livemix_probe` 增加 Windows SEH 适配（真实访问违例触发 +
   `kind=exception` 断言），或显式平台跳过不支持的 `abort` 场景，并评估 `qFatal` 调试构建行为。
4. 关闭本机 `LiveMixStudio.exe` 后重跑 `tst_livemix_update`，覆盖被跳过的待安装校验用例；
   如需覆盖 `tst_livemix_persistence` 的 ffmpeg 假进程用例，可补充 Windows 批处理/PE 替身。
5. 本次测试可移植性改动当前在工作区未提交，建议审阅后与产品修复分开提交。
