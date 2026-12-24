# LiveMix 客户端 Windows 修复后 20 轮并行稳定性测试报告

- **测试日期**：2026-12-24
- **测试对象**：LiveMix 桌面客户端（`LiveMix/src` + `tests/livemix-client`）
- **代码版本**：`main` @ `7d5fe5e` + 本次修复（工作区未提交）
- **执行命令**：

```bash
PATH="/c/Users/Administrator/livemix-test-tools/python:$PATH" \
  tests/livemix-client/run-soak.sh --iterations 20 --parallel 4 \
  --keep-logs /c/Users/Administrator/livemix-test-tools/soak-stock-20261224-20x4-logs
```

## 1. 环境

| 项目 | 配置 |
|---|---|
| 操作系统 | Windows 10 专业版 10.0.19045（Build 19045） |
| 处理器 / 内存 | Intel Core i5-14400（10 核 / 16 逻辑核），31.8 GB |
| 编译器 / Qt | MSVC 14.44.35207（VS 2022 Professional），Qt 6.12.0 `msvc2022_64` Debug |
| CMake / Go / ffmpeg | CMake 4.5.2 / go1.25.13 windows/amd64 / ffmpeg 6.1.1-full_build |
| Python | 3.12.7 embeddable（仅用于运行脚本的端口分配与防扣费守卫） |
| 外部状态 | `LiveMixStudio.exe`（PID 27064，Debug 构建）运行中 |

## 2. 本次修复内容

1. **HLS 录制 MP4 无法转正（P0）**
   - `LiveMix/src/media/FfmpegUtils.cpp`：`ensureRecordingMp4` 将 `QTemporaryFile` 放入内层作用域，
     在 `runFfmpeg` 与 `promoteFile` 前析构并释放 Windows 文件句柄，同时关闭自动删除保留 part 文件。
   - 修复前 `MoveFileExW` 重试 12 次 `ERROR_SHARING_VIOLATION`；修复后首次即转正为 `index.mp4`。
2. **并发 `QDir::mkpath` 竞态（P1）**
   - `LiveMix/src/core/MediaUtils.{h,cpp}` 新增 `MediaUtils::ensureDirectory`（进程内互斥 +
     `mkpath || isDir` + 短重试）。
   - 替换 `CapCutMateClient`、`DraftDownloader`、`VideoExporter`、`OralCapCutClient` 的并发目录创建；
     `DraftDownloadManager::startBatch` 与 `VideoExportManager::startBatch` 预创建共享根目录。
   - 新增回归用例 `TestLiveMixLogic::mediaUtilsEnsureDirectoryConcurrent`（6 线程 × 50 轮）。
3. **Windows 崩溃上报统一（P1）**
   - `LiveMix/src/core/CrashHandler.cpp`：Windows 安装 CRT `SIGSEGV/SIGABRT/SIGILL/SIGFPE` 处理器
     （覆盖 `raise()`、`abort()`、`qFatal` 的 abort 路径，SEH 继续处理真实访问违例）；
     将 MSVC 未捕获 C++ 异常码 `0xE06D7363` 映射为 `kind=terminate` 报告。
   - `tests/livemix-client/livemix_probe.cpp`：关闭 Debug CRT 调试弹窗并重定向 CRT 报告到 stderr，
     解决 `qFatal` 探针 15 秒超时挂起；`tst_livemix_process` 从约 30.5s 降至约 0.5s。
4. **消除跳过项（P2）**
   - `tests/livemix-client/fake_ffmpeg.cpp` + CMake 目标 `fake_ffmpeg`：Windows 下作为
     `ffmpeg.exe` / `ffprobe.exe` 替身，移除 `recordingServiceRejectsDuplicateUri` 的 Windows `QSKIP`。
   - `pendingInstallRejectsTamperedOrMissingPackage` 仅在 `LiveMixStudio.exe` 运行时按设计跳过。
5. **测试工程与脚本 Windows 化**
   - `run-tests.sh` / `run-soak.sh`：支持 Git Bash + MSVC 生成器、自动探测 `C:\Qt\*\msvc*_64`、
     `Debug` 配置输出路径、Windows 下 Qt Test 文件输出、路径转换、Windows Qt 标准路径/临时目录清理
     及 `tasklist` 残留进程检查。
   - `CMakeLists.txt`：手动 moc 输出改为按目标命名，修复 Windows MSBuild 并行构建写同一 moc 文件
     导致的 `Permission denied` 竞态；补齐 `fake_ffmpeg` 与各测试依赖。
   - 同步更新 `tests/livemix-client/README.md` 的 Windows 运行说明与测试计数。

## 3. 总体结果

| 指标 | 结果 |
|---|---:|
| 完成轮数 | **20 / 20 通过**（4 worker × 5 轮） |
| 套件执行次数 | **200 / 200**（20 × 10） |
| 每轮 Qt Test 项数 | 184（163 业务测试函数 + 生命周期钩子） |
| 20 轮累计通过 | **3660 passed** |
| 20 轮累计失败 | **0 failed** |
| 20 轮累计跳过 | **20 skipped**（仅更新套件 1 条，因 `LiveMixStudio.exe` 运行中） |
| blacklisted | 0 |
| 每轮通过构成 | 183 passed / 0 failed / 1 skipped |
| 首轮耗时（含 CMake 配置与首次编译） | 213–224 秒 |
| 后续轮次耗时 | 88–91 秒 |
| 总墙钟耗时 | 约 582 秒（约 9 分 42 秒） |

### 各套件结果（20 轮汇总）

| 套件 | 每轮通过/失败/跳过 | 20 轮通过 | 20 轮失败 | 20 轮跳过 | 单轮耗时 min–max（ms） | 平均耗时（ms） |
|---|---:|---:|---:|---:|---:|---:|
| `tst_livemix_core` | 21 / 0 / 0 | 420 | 0 | 0 | 9–20 | 12.6 |
| `tst_livemix_api` | 12 / 0 / 0 | 240 | 0 | 0 | 8925–10710 | 9668.1 |
| `tst_livemix_persistence` | 32 / 0 / 0 | 640 | 0 | 0 | 424–577 | 468.4 |
| `tst_livemix_logic` | 32 / 0 / 0 | 640 | 0 | 0 | 27473–28628 | 27883.0 |
| `tst_livemix_resilience` | 27 / 0 / 0 | 540 | 0 | 0 | 9344–10609 | 9961.8 |
| `tst_livemix_telemetry` | 13 / 0 / 0 | 260 | 0 | 0 | 6443–6619 | 6519.2 |
| `tst_livemix_process` | 12 / 0 / 0 | 240 | 0 | 0 | 477–592 | 533.0 |
| `tst_livemix_update` | 9 / 0 / 1 | 180 | 0 | 20 | 3107–3263 | 3186.9 |
| `tst_livemix_remote_services` | 14 / 0 / 0 | 280 | 0 | 0 | 13533–14107 | 13842.5 |
| `tst_livemix_ui` | 11 / 0 / 0 | 220 | 0 | 0 | 894–1364 | 1027.0 |
| **合计** | **183 / 0 / 1** | **3660** | **0** | **20** | — | — |

### 每 worker 每轮耗时（秒）

| Worker | 第 1 轮 | 第 2 轮 | 第 3 轮 | 第 4 轮 | 第 5 轮 |
|---|---:|---:|---:|---:|---:|
| w1 | 217 | 90 | 90 | 91 | 89 |
| w2 | 221 | 88 | 89 | 89 | 91 |
| w3 | 224 | 88 | 90 | 88 | 90 |
| w4 | 213 | 89 | 90 | 89 | 88 |

## 4. 零积分与外连审计

| 指标 | 结果 |
|---|---:|
| `guard-no-billing.sh` preflight / postcheck | 20 / 20 通过 |
| mock 累计请求总数 | 6460 |
| 未匹配路由请求 | 0 |
| 故障注入命中请求（预期） | 1520 |
| 主动中止请求（预期） | 180 |
| 非回环 Host 请求 | 0（全部为 `127.0.0.1:<随机端口>`） |
| 真实 API Key / 付费接口调用 | 0 |

## 5. 清理与残留检查

- `run-soak.sh` 全部 worker 成功后检查通过并退出码 0；无残留 `livemix_probe.exe` /
  `mock-service-plane.exe` / `tst_livemix_*` 进程。
- 额外检查：无残留 `livemix-client-tests-*`、`livemix-soak-*`、`LiveMixClientTests_*` 临时目录，
  无残留 `LiveMixTests_*` Qt 标准路径。
- 运行中的 `LiveMixStudio.exe`（PID 27064）未被影响。
- 原始 20 份 worker 日志保留在
  `C:\Users\Administrator\livemix-test-tools\soak-stock-20261224-20x4-logs`（`w{1..4}-i{1..5}.log`），
  soak 命令输出为 `C:\Users\Administrator\livemix-test-tools\soak-stock-20261224-20x4.out`。

## 6. 剩余说明

1. **更新套件 1 条跳过**：`TestLiveMixUpdate::pendingInstallRejectsTamperedOrMissingPackage`
   因本机运行中的 `LiveMixStudio.exe` 按设计跳过（20/20 轮）。关闭客户端后重跑
   `tst_livemix_update` 即可覆盖，预期全量达到 **184 passed / 0 failed / 0 skipped**。
2. **主程序链接步骤**：修改后的产品源码（含 `OralCapCutClient.cpp`、`CrashHandler.cpp`、
   `FfmpegUtils.cpp`、`MediaUtils.cpp` 等）已在 `LiveMix/build` Debug 配置下通过编译；
   链接 `LiveMixStudio.exe` 因该文件正被运行中的实例占用而无法写入，关闭客户端后重新执行
   `cmake --build LiveMix/build --config Debug` 即可完成链接。
