package com.yihuijian.mobile.core.data.net

import com.yihuijian.mobile.core.data.Api
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject
import java.io.File

class CapCutException(message: String) : Exception(message)

data class CapCutVideoInfo(
    val url: String,
    val startUs: Long,
    val endUs: Long,
)

data class CapCutCaptionInfo(
    val startUs: Long,
    val endUs: Long,
    val text: String,
)

data class CapCutCaptionStyle(
    val font: String = "金陵体",
    val fontSize: Int = 8,
    val textColor: String = "#ffffff",
    val borderColor: String = "#000000",
    val inAnimation: String = "",
    val transformX: Double = 0.0,
    val transformY: Double = -800.0,
)

data class CapCutVideoStatus(
    val status: String,
    val progress: Int,
    val videoUrl: String,
    val errorMessage: String,
)

object CapCutClient {
    private fun endpoint(name: String): String = "${Api.CAPCUT_BASE}/$name"

    private fun checkEnvelope(response: HttpResponse): JSONObject {
        if (response.error != null || response.code == 0) {
            throw CapCutException(response.error ?: "网络请求失败。")
        }
        if (response.code != 200) {
            throw CapCutException("服务返回 HTTP ${response.code}。")
        }
        val payload = response.json() ?: throw CapCutException("服务返回了无法解析的响应。")
        if (payload.length() == 0) throw CapCutException("服务返回了无法解析的响应。")
        val code = payload.optInt("code", -1)
        if (code != 0) {
            val message = payload.optString("message").trim()
            throw CapCutException(message.ifEmpty { "服务返回错误码 $code。" })
        }
        return payload
    }

    private fun retryRequest(
        attempts: Int = 2,
        cancel: CancelFlag? = null,
        block: () -> HttpResponse,
    ): HttpResponse {
        var last: HttpResponse? = null
        for (attempt in 0 until attempts) {
            cancel?.throwIfCancelled()
            val response = block()
            last = response
            val transient = response.code == 0 || response.code >= 500
            if (!transient) return response
            if (attempt + 1 < attempts) {
                Thread.sleep(800)
            }
        }
        return last!!
    }

    private fun fileMime(path: String): String = when (path.substringAfterLast('.', "").lowercase()) {
        "mp3" -> "audio/mpeg"
        "wav" -> "audio/wav"
        "m4a" -> "audio/mp4"
        "aac" -> "audio/aac"
        "mp4", "m4v" -> "video/mp4"
        "mov" -> "video/quicktime"
        "ts" -> "video/mp2t"
        "flv" -> "video/x-flv"
        else -> "application/octet-stream"
    }

    private fun uploadName(path: String): String {
        val ext = path.substringAfterLast('.', "").lowercase()
        return if (ext.isNotEmpty() && ext.length <= 5) "upload.$ext" else "upload.bin"
    }

    fun uploadFile(
        path: String,
        apiKey: String,
        cancel: CancelFlag? = null,
        connectTimeoutMs: Int = 15000,
        readTimeoutMs: Int = 15 * 60 * 1000,
    ): String {
        val file = File(path)
        if (!file.exists()) throw CapCutException("待上传文件不存在：$path")
        val response = retryRequest(2, cancel) {
            Http.postMultipart(
                url = endpoint("upload_file"),
                fields = listOf("apiKey" to apiKey),
                file = UploadFile(path, "file", uploadName(path), fileMime(path)),
                bearer = null,
                connectTimeoutMs = connectTimeoutMs,
                readTimeoutMs = readTimeoutMs,
                cancel = cancel,
            )
        }
        val payload = checkEnvelope(response)
        val remoteUrl = payload.optString("url").trim()
        if (remoteUrl.isEmpty()) throw CapCutException("上传成功但未返回文件 URL。")
        return remoteUrl
    }

    fun createDraft(width: Int, height: Int, cancel: CancelFlag? = null): Pair<String, String> {
        val payload = JSONObject()
            .put("width", maxOf(1, width))
            .put("height", maxOf(1, height))
        val response = retryRequest(2, cancel) {
            Http.postJson(endpoint("create_draft"), payload, cancel = cancel, readTimeoutMs = 60000)
        }
        val json = checkEnvelope(response)
        val draftUrl = json.optString("draft_url")
        val draftId = extractDraftId(draftUrl)
        if (draftUrl.isEmpty() || draftId.isEmpty()) {
            throw CapCutException("创建草稿成功但未返回有效 draft_url。")
        }
        return draftUrl to draftId
    }

    private fun extractDraftId(draftUrl: String): String {
        val query = draftUrl.substringAfter('?', "")
        if (query.isEmpty()) return ""
        return query.split('&').mapNotNull { part ->
            val pieces = part.split('=', limit = 2)
            if (pieces.size == 2 && pieces[0] == "draft_id") pieces[1] else null
        }.firstOrNull().orEmpty()
    }

    fun addVideos(
        draftUrl: String,
        videos: List<CapCutVideoInfo>,
        scaleX: Double = 1.0,
        scaleY: Double = 1.0,
        cancel: CancelFlag? = null,
    ) {
        if (videos.isEmpty()) throw CapCutException("没有可添加到草稿的视频片段。")
        val infos = JSONArray()
        videos.forEach { video ->
            infos.put(
                JSONObject()
                    .put("video_url", video.url)
                    .put("start", video.startUs)
                    .put("end", video.endUs),
            )
        }
        val payload = JSONObject()
            .put("draft_url", draftUrl)
            .put("video_infos", infos.toString())
            .put("scale_x", scaleX)
            .put("scale_y", scaleY)
        val response = retryRequest(2, cancel) {
            Http.postJson(endpoint("add_videos"), payload, cancel = cancel, readTimeoutMs = 120000)
        }
        checkEnvelope(response)
    }

    fun addCaptions(
        draftUrl: String,
        captions: List<CapCutCaptionInfo>,
        style: CapCutCaptionStyle,
        cancel: CancelFlag? = null,
    ) {
        val infos = JSONArray()
        captions.forEach { caption ->
            val text = caption.text.trim()
            if (text.isEmpty() || caption.endUs <= caption.startUs) return@forEach
            val info = JSONObject()
                .put("start", caption.startUs)
                .put("end", caption.endUs)
                .put("text", text)
            if (style.inAnimation.isNotBlank()) info.put("in_animation", style.inAnimation)
            infos.put(info)
        }
        if (infos.length() == 0) return
        val payload = JSONObject()
            .put("draft_url", draftUrl)
            .put("captions", infos.toString())
            .put("text_color", style.textColor)
            .put("font_size", style.fontSize)
            .put("transform_x", style.transformX)
            .put("transform_y", style.transformY)
        if (style.borderColor.isNotBlank()) payload.put("border_color", style.borderColor)
        if (style.font.isNotBlank()) payload.put("font", style.font)
        val response = retryRequest(2, cancel) {
            Http.postJson(endpoint("add_captions"), payload, cancel = cancel, readTimeoutMs = 120000)
        }
        checkEnvelope(response)
    }

    fun genVideo(draftUrl: String, apiKey: String, cancel: CancelFlag? = null) {
        if (draftUrl.isBlank()) throw CapCutException("草稿地址为空，无法导出成片。")
        if (apiKey.isBlank()) throw CapCutException("尚未配置 API 密钥，无法导出成片。")
        val payload = JSONObject()
            .put("apiKey", apiKey.trim())
            .put("draft_url", draftUrl)
        val response = Http.postJson(endpoint("gen_video"), payload, cancel = cancel, readTimeoutMs = 60000)
        checkEnvelope(response)
    }

    fun genVideoStatus(draftUrl: String, cancel: CancelFlag? = null): CapCutVideoStatus {
        if (draftUrl.isBlank()) throw CapCutException("草稿地址为空，无法查询成片状态。")
        val payload = JSONObject().put("draft_url", draftUrl)
        val response = Http.postJson(endpoint("gen_video_status"), payload, cancel = cancel, readTimeoutMs = 60000)
        val json = checkEnvelope(response)
        val status = json.optString("status").trim().lowercase()
        val progress = json.optInt("progress", 0).coerceIn(0, 100)
        val videoUrl = json.optString("video_url").trim()
        var errorMessage = json.optString("error_message").trim()
        if (errorMessage.isEmpty()) errorMessage = json.optString("message").trim()
        return CapCutVideoStatus(status, progress, videoUrl, errorMessage)
    }

    suspend fun awaitVideo(
        draftUrl: String,
        cancel: CancelFlag?,
        onStatus: (Int) -> Unit,
    ): String {
        for (poll in 0 until 600) {
            cancel?.throwIfCancelled()
            delay(if (poll == 0) 1500L else 3000L)
            cancel?.throwIfCancelled()
            val status = withContext(Dispatchers.IO) { genVideoStatus(draftUrl, cancel) }
            when (status.status) {
                "completed" -> {
                    if (status.videoUrl.isEmpty()) throw CapCutException("云端合成完成，但未返回成片地址。")
                    return status.videoUrl
                }
                "failed" -> throw CapCutException(status.errorMessage.ifEmpty { "云端合成失败" })
                "pending", "processing", "" -> onStatus(status.progress)
                else -> throw CapCutException("云端合成返回未知状态：${status.status}")
            }
        }
        throw CapCutException("云端合成超时，请稍后重试。")
    }

    fun downloadVideo(
        url: String,
        dest: File,
        cancel: CancelFlag? = null,
        onProgress: ((received: Long, total: Long) -> Unit)? = null,
    ) {
        try {
            Http.downloadToFile(
                url = url,
                dest = dest,
                connectTimeoutMs = 15000,
                readTimeoutMs = 60000,
                cancel = cancel,
                onProgress = onProgress,
            )
        } catch (e: CancelledException) {
            throw e
        } catch (e: Exception) {
            throw CapCutException("成片下载失败：${e.message ?: "网络错误"}")
        }
    }
}
