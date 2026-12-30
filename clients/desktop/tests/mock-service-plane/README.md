# mock-service-plane

LiveMix 客户端测试专用的**本地 mock 网关**（Go 标准库，无第三方依赖，仅监听回环地址）。
模拟客户端测试实际使用的推理网关、后台客户端接口与生图接口，并提供请求账本、运行配置、
故障注入与跨 reset 的累计统计。所有测试请求都只应发往这里，不访问任何真实付费服务。

## 启动

```bash
cd clients/desktop/tests/mock-service-plane
go run . -listen 127.0.0.1:18080 -asr-polls 0 -verbose
```

| 参数 | 默认值 | 说明 |
|---|---|---|
| `-listen` | `127.0.0.1:18080` | 监听地址（仅建议回环地址） |
| `-faults` | 空 | 启动时加载的故障注入 JSON（数组或 `{"faults":[...]}`） |
| `-asr-polls` | `1` | 异步 ASR 返回结果前返回 `processing` 的轮询次数 |
| `-llm-content` | 空 | 覆盖 chat/completions 返回内容 |
| `-verbose` | `false` | 打印每个业务请求 |
| `-proxy-listen` | 空 | 本地 TLS MITM 代理监听地址（如 `127.0.0.1:18081`）；留空关闭 |
| `-tls-cert` | 空 | 代理 TLS 证书（测试用 `clients/desktop/tests/fixtures/server.crt`） |
| `-tls-key` | 空 | 代理 TLS 私钥（测试用 `clients/desktop/tests/fixtures/server.key`） |

通常由 `clients/desktop/tests/run-tests.sh` 自动在随机空闲端口启动，并同时开启 TLS 代理与
导出 `MOCK_HTTPS_PROXY` / `MOCK_CA_CERT`。

## 模拟的接口

### 推理网关（`/v1`）

| 方法与路径 | 行为 |
|---|---|
| `GET /v1/models` | 返回固定模型列表 |
| `POST /v1/audio/transcriptions/tasks` | multipart 提交异步 ASR，返回 `task_id` |
| `GET /v1/audio/transcriptions/tasks/{id}` | 前 N 次返回 `processing`，之后返回 `verbose_json`（4 句 + 逐词时间线） |
| `POST /v1/audio/transcriptions` | 同步 ASR（multipart，`file` 或 `file_url`），返回相同转写结果 |
| `POST /v1/chat/completions` | 非流式 / SSE 流式（含 `reasoning_content`、`usage`、`[DONE]`）；按提示词返回选片 `indices`、`translations`、口播稿、封面提示词 |
| `POST /v1/images/generations` | 返回 `data[0].b64_json`（默认 1×1 PNG；可用 `image_b64` 覆盖） |

### 剪映小助手 / 素材服务 / mock 文件

| 方法与路径 | 行为 |
|---|---|
| `POST /openapi/capcut-mate/v1/upload_file` | 返回 `{"code":0,"url":"https://capcut-mate.jcaigc.cn/mockfiles/uploaded.bin"}` |
| `POST /openapi/capcut-mate/v1/create_draft` | 返回递增的 `draft_id` 与 `draft_url` |
| `POST /openapi/capcut-mate/v1/add_*` | `add_videos/add_images/add_sticker/add_captions/add_effects/add_filters/add_audios/add_keyframes/add_masks` 返回 `{"code":0}` |
| `POST /openapi/capcut-mate/v1/gen_video` | 返回 `{"code":0}`；命中 `capcut_fail_drafts` 时返回 `code=5001` |
| `POST /openapi/capcut-mate/v1/gen_video_status` | 按 `capcut_video_mode` 返回 `processing/pending`、`failed`（`capcut_video_error`）、`unknown` 或 `completed`（`video_url` 指向 `/mockfiles/exports/<draft_id>.mp4`） |
| `GET /openapi/capcut-mate/v1/get_draft?draft_id=...` | 返回 `capcut_get_draft_files` 生成的 `files` URL 列表 |
| `GET /openapi/assets/v1/bgm/random` | 返回 BGM 列表（`data.items`） |
| `GET /openapi/assets/v1/images/random` | 返回图片列表（含缺 `file_url` 的坏数据，验证客户端过滤） |
| `GET /openapi/assets/v1/sfx` | 返回音效列表（含缺时长/缺 ID 的坏数据，验证客户端过滤） |
| `GET /openapi/assets/v1/resources/{id}` | 返回 `file_url`（`id=missing-url` 返回空地址） |
| `GET /mockfiles/*` | 返回 `mock_files` 中对应 key 的内容；支持 `Range: bytes=0-0`（206 + `Content-Range`）与 `mock_file_delay_ms` 延迟 |
| `CONNECT host:443`（代理监听） | 仅允许 `capcut-mate.jcaigc.cn` / `assets.gogoshine.com` / `autosubrt.jcaigc.cn`，用测试证书终止 TLS 后交给同一 mock 路由处理 |

### 后台客户端接口（`/openapi/webui/v1`）

| 方法与路径 | 行为 |
|---|---|
| `GET /openapi/webui/v1/client-versions/latest` | 版本检查；按运行配置返回 `{"code":0,"data":{"version",...,"macosAppleUrl","macosAppleSha256",...}}`，下载地址指向本 mock 的 `/downloads/...` |
| `GET /downloads/*` | 返回 `update_package`（默认 `mock-update-package-v1\n`）作为更新包 |
| `POST /openapi/webui/v1/clients/heartbeat` | 心跳，默认 200 `{"code":0,"ok":true}` |
| `POST /openapi/webui/v1/client-reports` | 问题上报，默认 200 `{"code":0,"ok":true}` |

## 管理接口（不记入账本）

| 方法与路径 | 说明 |
|---|---|
| `GET /health` | 健康检查 |
| `GET /__admin/requests[?since=seq]` | 当前账本（方法、路径、Query、状态、字节数、耗时、Body 哈希/预览、JSON 请求体原文、命中的故障） |
| `GET /__admin/stats` | 当前统计 + 累计统计：`total_requests`、`unmatched_requests`、`faulted_requests`、`aborted_requests`、路由计数、Host；以及跨 reset 的 `lifetime_requests`、`lifetime_unmatched`、`lifetime_faulted`、`lifetime_aborted`、`lifetime_counts`、`lifetime_hosts` |
| `POST /__admin/reset` | 清空当前账本、故障与 ASR 任务状态（保留运行配置与累计统计） |
| `GET/POST/DELETE /__admin/faults` | 查看 / 设置（按 ID 覆盖）/ 清空故障规则 |
| `DELETE /__admin/faults/{id}` | 删除单条故障 |
| `GET/POST /__admin/config` | 查看 / 修改运行配置 |
| `POST /__admin/assert` | 对当前账本做断言，成功 200、失败 409 |

`/__admin/reset` 保留运行配置（`asr_polls`、`llm_content` 以及下方后台/生图配置），测试在
`init()` 中会显式重置这些字段；`lifetime_*` 不会随 reset 清空，供防扣费守卫在整套测试结束后审计。

### 运行配置（`POST /__admin/config`）

| 字段 | 说明 |
|---|---|
| `asr_polls` | 异步 ASR 轮询 N 次后返回结果 |
| `llm_content` | 覆盖所有 chat/completions 返回内容（错误注入/路径覆盖测试） |
| `update_version` | 版本检查返回的远程版本；非空时自动附带本 mock 的安装包地址与 SHA256 |
| `update_notes` | 版本说明 |
| `update_package` | 更新包内容（字符串） |
| `update_sha256` | 覆盖返回给客户端的 SHA256（默认按 `update_package` 计算） |
| `update_response` | 原样返回的版本检查 JSON（用于非法 JSON / 缺字段 / 缺安装包场景） |
| `update_status` | 版本检查 HTTP 状态码（非 0 时直接返回该状态） |
| `report_status` / `report_body` | 问题上报接口的状态码与响应体 |
| `heartbeat_status` | 心跳接口状态码 |
| `image_b64` | 生图接口返回的 base64 图片（默认 1×1 PNG） |
| `mock_files` | `/mockfiles/<key>` 的内容映射（JSON 字符串值），用于草稿 JSON、素材与成片文件 |
| `capcut_get_draft_files` | `get_draft` 返回的 `/mockfiles/` key 列表 |
| `capcut_video_mode` | 云渲染状态：`completed`（默认）/ `processing` / `pending` / `failed` / `unknown` |
| `capcut_video_progress` | 云渲染进度（默认按状态取值） |
| `capcut_video_error` | `failed` 状态的 `error_message` |
| `capcut_fail_drafts` | 按草稿 ID 注入业务错误 `code=5001`（`get_draft` / `gen_video` / `gen_video_status`），清空数组后重试可成功 |
| `mock_file_delay_ms` | `/mockfiles/*` 响应前延迟毫秒数（用于并发/取消观察） |

### 故障注入

```json
{
  "id": "chat-429",
  "method": "POST",
  "path": "/v1/chat/completions",
  "skip": 1,
  "times": 1,
  "action": "status",
  "status": 429,
  "headers": { "Retry-After": "1" },
  "body": "{\"error\":{\"message\":\"rate limited\"}}"
}
```

- `path`：精确匹配、`*` 全部、或尾部通配符 `/v1/audio/transcriptions/tasks/*`、`/downloads/*`。
- `skip`：跳过前 N 个匹配请求；`times`：命中次数（`0` 表示无限）。
- `action`：`status`、`delay`（`delay_ms` 后继续）、`hang`（挂起 `hang_ms` 后断开/返回 `status`）、
  `disconnect`、`malformed`、`truncate`（声明完整 `Content-Length`，发送 `truncate_bytes` 字节后断开）。
- 故障注入在路由之前生效，因此可作用于推理、后台、下载与生图接口；账本会记录命中的故障 ID。
