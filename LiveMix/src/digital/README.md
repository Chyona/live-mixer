# 数字人口播流水线（Digital Pipeline）

本目录是数字人口播的真实生成实现，与直播切片、智能口播（`src/oral/`）、
智能混剪（`src/mixcut/`）完全解耦：只复用 `HttpClient`、`FfmpegUtils`、
`MediaUtils` 等通用底层能力，不修改也不调用它们的业务代码。

输入：预置数字人或上传的正脸视频 + AI 口播稿 + 所选音色 + 包装模板。
输出：口型同步的 MP4 成片 + 可继续编辑的剪映草稿。

## 预置数字人

- 预置配置内置在 `DigitalData.cpp`：`resource_id`、名称与性别写死，不读取
  外部配置；示例项目使用的「示例形象」仍只用于界面演示。
- 首次选择或生成时，`AvatarCache::ensureVideo` 通过素材服务 OpenAPI
  `GET /openapi/assets/v1/resources/{resource_id}`（AK/SK 签名）换取视频
  地址，下载到 `AppDataLocation/digital/avatars/<id>.mp4`，并写入同名的
  `.json` 元数据、截取首帧作为缩略图；之后直接复用本地文件，不重复下载。
- 形象卡内联展示 3 个快捷位（姓名 + 性别标识 + 选中勾）；预置形象超过 3 个时
  标题行出现「全部 N 个」入口，打开形象库弹窗，支持名称搜索、性别筛选与确认应用。
- 形象卡上的「预览形象」在主窗口内用 `VideoPreviewCard` 播放本地缓存视频；
  未下载时按钮先触发下载，完成后自动预览。

## 四步流水线

1. **解析文案**（`PipelineService::prepareAvatar`）
   - 校验形象文件与文案；示例形象不可用于真实生成；
   - 预置数字人若还没有本地缓存，先按 resource_id 下载并复用；
   - 用 ffmpeg 统一为目标画幅（1080×1920 / 1920×1080）、30fps、H.264，
     最长取前 60 秒，满足数字人接口对时长、边长、帧率与体积的要求；
   - 通过剪映小助手 `upload_file` 上传人像视频，拿到公网 URL。

2. **合成语音**（`PipelineService::prepareVoice`）
   - 预置音色使用豆包 `seed-tts-2.0`，复刻音色使用创建时的
     `cosyvoice-v3.5-flash`；
   - 长文案按句切成 ≤600 字分段合成，再用 ffmpeg 拼接；
   - 结果按「模型 + 音色 + 文案」缓存在 `cache/digital/tts/`，重试不重复计费；
   - 校验配音 2–120 秒，上传到剪映小助手供口型驱动与字幕对齐使用。

3. **驱动数字人**（`PipelineService::driveAvatar`）
   - 网关 `POST /v1/video/generations`，模型 `videoretalk`，入参
     `video_url + audio_url + video_extension=true`；
   - 每 3 秒轮询 `GET /v1/video/generations/{task_id}`，直到
     `succeeded / failed / expired`；任务超过 30 分钟未取到终态视为超时。

4. **渲染成片**（`PipelineService::composeDraft`）
   - 字幕时间线：调用 autosubrt `asr/text/align`，把口播稿对齐到配音；
     失败时按文案长度与配音时长本地估算，不阻断成片；
   - 剪映小助手：`create_draft` → `add_videos`（画面静音）→ `add_audios`
     （配音单独成轨，保证有声且不重复）→ 片头标题 → 关键词语音高亮字幕 →
     BGM（素材服务随机取一首，音量 0.10，短于成片时循环）→ `gen_video`；
   - 每 4 秒轮询 `gen_video_status`，完成后下载 MP4 到
     `Movies/LiveMix/数字人口播/`，抽取 1 秒帧作为结果页预览；
   - 配置了剪映草稿目录时自动下载草稿，否则草稿保留在云端。

## 文件

| 文件 | 作用 |
| --- | --- |
| `DigitalApiClient.*` | 网关：AI 写稿、TTS、声音复刻、视频对口型、字幕对齐 |
| `DigitalCapCutClient.*` | capcut-mate：视频轨、富文本字幕、云渲染、草稿下载 |
| `DigitalAssetsClient.*` | 独立签名的素材服务（BGM、按 resource_id 取资源地址） |
| `DigitalAvatarCache.*` | 预置数字人本地缓存、元数据与首帧缩略图 |
| `DigitalAvatarDownloadTask.*` | 预置数字人后台下载工作线程 |
| `DigitalMediaUtils.*` | 人像视频标准化、人声样本转码、配音拼接 |
| `DigitalScriptTask.*` | AI 写稿工作线程 |
| `DigitalVoiceCloneTask.*` | 声音复刻工作线程（上传样本 + 轮询状态） |
| `DigitalPipelineService.*` | 四步编排、进度日志、成片/草稿输出 |

## 与界面状态的关系

- 写稿与生成都在独立 `QThread` 中执行，界面线程只负责渲染
  `DigitalData::DigitalRun` 快照；
- 「后台运行」只切页面，任务继续执行，完成后自动回到结果页；
- 开始新项目会取消旧任务；旧线程晚到的信号按 service 实例与 runId 丢弃；
- 复刻音色保存在 `AppDataLocation/digital_voices.json`，重启后可继续使用；
  音色本身在云端训练，删除本地记录不会退还复刻费用。
