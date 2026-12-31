package com.yihuijian.mobile.core.data.media

import android.net.Uri
import com.yihuijian.mobile.core.data.net.Http
import com.yihuijian.mobile.core.data.net.HttpResponse
import org.json.JSONArray
import org.json.JSONObject
import java.net.URL
import java.util.Locale

enum class StreamKind { DirectFile, Hls, Flv }

data class ResolvedStream(
    val url: String,
    val kind: StreamKind,
    val headers: Map<String, String>,
    val title: String?,
    val fileExtension: String,
)

class ResolveException(message: String) : Exception(message)

object LinkResolver {
    private const val PAGE_LIMIT = 16 * 1024 * 1024
    private const val API_LIMIT = 2 * 1024 * 1024

    fun linkTitle(value: String): String =
        value.trim().replace(Regex("^https?://", RegexOption.IGNORE_CASE), "").take(32)

    fun normalizeInput(raw: String): String {
        val value = raw.trim()
        if (Regex("^\\d{4,20}$").matches(value)) return "https://live.douyin.com/$value"
        if (Regex("^(https?|rtmp|rtmps|rtsp)://", RegexOption.IGNORE_CASE).containsMatchIn(value)) return value
        if (value.contains(".") && !value.contains(" ")) {
            val host = value.substringBefore('/').lowercase(Locale.ROOT)
            val scheme = if (host.endsWith("douyin.com") || host.endsWith("kuaishou.com") ||
                host.endsWith("bilibili.com") || host.endsWith("b23.tv") ||
                host.endsWith("weixin.qq.com") || host.endsWith("jcaigc.cn")
            ) "https://" else "http://"
            return scheme + value
        }
        return value
    }

    fun resolve(rawInput: String, cancel: com.yihuijian.mobile.core.data.net.CancelFlag? = null): ResolvedStream {
        val input = normalizeInput(rawInput)
        val scheme = runCatching { URL(input).protocol.lowercase(Locale.ROOT) }.getOrDefault("")
        if (scheme == "rtmp" || scheme == "rtmps" || scheme == "rtsp") {
            throw ResolveException("移动端暂不支持 RTMP/RTSP 直播录制，请使用 HLS 或 MP4 链接")
        }
        if (scheme != "http" && scheme != "https") {
            throw ResolveException("不支持的直播地址格式")
        }
        val url = URL(input)
        val host = url.host.lowercase(Locale.ROOT)
        val path = url.path.lowercase(Locale.ROOT)
        return when {
            host == "live.douyin.com" || host == "v.douyin.com" -> resolveDouyin(input, cancel)
            host == "channels.weixin.qq.com" && (path.endsWith("/pages/live") || path.contains("/pages/live/")) ->
                resolveWechatChannels(input, cancel)
            host == "live.kuaishou.com" || host == "v.kuaishou.com" -> resolveKuaishou(input, cancel)
            host == "live.bilibili.com" || host == "b23.tv" -> resolveBilibili(input, cancel)
            else -> resolveDirect(input, cancel)
        }
    }

    // ---- 通用工具 -----------------------------------------------------------

    private fun jsonObjectAt(text: String, start: Int): String {
        var depth = 0
        var inString = false
        var index = start
        while (index < text.length) {
            val ch = text[index]
            if (inString) {
                if (ch == '\\') {
                    index += 1
                } else if (ch == '"') {
                    inString = false
                }
                index += 1
                continue
            }
            when (ch) {
                '"' -> inString = true
                '{' -> depth += 1
                '}' -> {
                    depth -= 1
                    if (depth == 0) return text.substring(start, index + 1)
                }
            }
            index += 1
        }
        return ""
    }

    private fun jsonObjectAtKey(text: String, key: String, from: Int = 0, keyPosOut: IntArray? = null): String {
        val needle = "\"$key\":"
        var searchFrom = from
        while (true) {
            val keyPos = text.indexOf(needle, searchFrom)
            if (keyPos < 0) return ""
            searchFrom = keyPos + needle.length
            var bracePos = searchFrom
            while (bracePos < text.length && text[bracePos].isWhitespace()) bracePos += 1
            if (bracePos >= text.length || text[bracePos] != '{') continue
            val obj = jsonObjectAt(text, bracePos)
            if (obj.isNotEmpty()) {
                keyPosOut?.set(0, keyPos)
                return obj
            }
        }
    }

    private fun ensureStreamReachable(
        streamUrl: String,
        headers: Map<String, String>,
        label: String,
        cancel: com.yihuijian.mobile.core.data.net.CancelFlag?,
    ) {
        val probe = Http.probe(streamUrl, headers, connectTimeoutMs = 8000, readTimeoutMs = 8000, cancel = cancel)
        if (probe.status == 0) {
            throw ResolveException("${label}直播间流无法连接：${probe.error ?: "网络错误"}")
        }
        if (probe.status == 403) {
            throw ResolveException("${label}直播间流拒绝访问（HTTP 403，可能已下播或链接已失效）")
        }
        if (probe.status >= 400) {
            throw ResolveException("${label}直播间流不可用（HTTP ${probe.status}，可能已下播）")
        }
        if (probe.status !in 200..299) {
            throw ResolveException("${label}直播间流无法连接（HTTP ${probe.status}）")
        }
    }

    private fun redirectsLocation(response: HttpResponse): String = response.finalUrl

    // ---- 通用直链 -----------------------------------------------------------

    private fun resolveDirect(input: String, cancel: com.yihuijian.mobile.core.data.net.CancelFlag?): ResolvedStream {
        val headers = mapOf("User-Agent" to "LiveMixStudio/1.0", "Accept" to "*/*")
        val probe = Http.probe(
            input,
            headers + ("Range" to "bytes=0-8191"),
            connectTimeoutMs = 8000,
            readTimeoutMs = 8000,
            cancel = cancel,
            readMax = 8192,
        )
        if (probe.status == 0) {
            val path = runCatching { URL(input).path.lowercase(Locale.ROOT) }.getOrDefault("")
            if (path.endsWith(".mp4") || path.endsWith(".m4v") || path.endsWith(".mov")) {
                return ResolvedStream(input, StreamKind.DirectFile, headers, linkTitle(input), directExt(path))
            }
            if (path.endsWith(".m3u8")) {
                return ResolvedStream(input, StreamKind.Hls, headers, linkTitle(input), "ts")
            }
            throw ResolveException("无法连接直播源：${probe.error ?: "网络错误"}")
        }
        if (probe.status >= 400) {
            throw ResolveException("直播源不可用（HTTP ${probe.status}）")
        }
        val path = runCatching { URL(probe.finalUrl).path.lowercase(Locale.ROOT) }.getOrDefault("")
        val contentType = probe.contentType
        val prefixText = String(probe.bytes, Charsets.UTF_8).removePrefix("\uFEFF").trimStart()
        val isHls = contentType.contains("mpegurl") || contentType.contains("m3u8") || prefixText.startsWith("#EXTM3U")
        val isDirect = contentType.startsWith("video/mp4") || contentType.startsWith("video/quicktime") ||
            contentType.startsWith("application/mp4") || contentType.startsWith("video/x-m4v") ||
            (probe.bytes.size >= 12 && String(probe.bytes, 4, 4, Charsets.ISO_8859_1) == "ftyp")
        if (isHls) {
            return ResolvedStream(probe.finalUrl, StreamKind.Hls, headers, linkTitle(input), "ts")
        }
        if (isDirect || path.endsWith(".mp4") || path.endsWith(".m4v") || path.endsWith(".mov")) {
            return ResolvedStream(probe.finalUrl, StreamKind.DirectFile, headers, linkTitle(input), directExt(path))
        }
        if (contentType.startsWith("video/x-flv") || path.endsWith(".flv")) {
            return ResolvedStream(probe.finalUrl, StreamKind.Flv, headers, linkTitle(input), "flv")
        }
        return ResolvedStream(probe.finalUrl, StreamKind.Flv, headers, linkTitle(input), "flv")
    }

    private fun directExt(path: String): String = when {
        path.endsWith(".m4v") -> "m4v"
        path.endsWith(".mov") -> "mov"
        else -> "mp4"
    }

    // ---- 抖音 ---------------------------------------------------------------

    private fun resolveDouyin(input: String, cancel: com.yihuijian.mobile.core.data.net.CancelFlag?): ResolvedStream {
        val pageHeaders = mapOf(
            "User-Agent" to Http.BROWSER_UA,
            "Accept" to "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8",
            "Accept-Language" to "zh-CN,zh;q=0.9",
            "Referer" to "https://live.douyin.com/",
        )
        val response = Http.request(input, headers = pageHeaders, connectTimeoutMs = 15000, readTimeoutMs = 25000, maxBytes = PAGE_LIMIT, cancel = cancel)
        if (response.code == 0 && response.body.isEmpty()) {
            throw ResolveException("抖音直播间解析失败：${response.error ?: "网络错误"}")
        }
        if (response.code >= 400) {
            throw ResolveException("抖音直播间解析失败：页面返回 HTTP ${response.code}（房间不存在或链接已失效）。")
        }
        val finalUrl = response.finalUrl
        val finalHost = runCatching { URL(finalUrl).host.lowercase(Locale.ROOT) }.getOrDefault("")
        if (finalHost != "live.douyin.com") {
            throw ResolveException("抖音直播间解析失败：该链接不是有效的抖音直播间地址。")
        }
        val finalPath = runCatching { URL(finalUrl).path }.getOrDefault("")
        val roomId = Regex("^/(\\d+)").find(finalPath)?.groupValues?.get(1).orEmpty()
        if (roomId.isEmpty()) {
            throw ResolveException("抖音直播间解析失败：无法从链接中识别直播间号。")
        }
        val html = String(response.body, Charsets.UTF_8).replace("\\\"", "\"")
        var streamUrl = ""
        var kind = StreamKind.Hls
        // 移动端优先 HLS（各系统原生媒体栈兼容性更好）
        streamUrl = pullUrlMap(html, "hls_pull_url_map")
        if (streamUrl.isEmpty()) {
            val match = Regex("\"hls_pull_url\"\\s*:\\s*\"([^\"]+)\"").find(html)
            if (match != null) streamUrl = douyinDecodeUrl(match.groupValues[1])
        }
        if (streamUrl.isEmpty()) {
            val match = Regex("https?://[^\"]*\\.m3u8[^\"]*").find(html)
            if (match != null) streamUrl = douyinDecodeUrl(match.value)
        }
        if (streamUrl.isEmpty()) {
            streamUrl = pullUrlMap(html, "flv_pull_url")
            if (streamUrl.isNotEmpty()) kind = StreamKind.Flv
        }
        if (streamUrl.isEmpty()) {
            throw ResolveException("抖音直播间解析失败：未找到直播流，可能未开播、已下播，或该直播需要登录才能观看。")
        }
        val streamHeaders = mapOf(
            "User-Agent" to Http.BROWSER_UA,
            "Accept" to "*/*",
            "Range" to "bytes=0-4095",
            "Referer" to "https://live.douyin.com/",
        )
        ensureStreamReachable(streamUrl, streamHeaders, "抖音", cancel)
        val recordHeaders = mapOf("User-Agent" to Http.BROWSER_UA, "Accept" to "*/*", "Referer" to "https://live.douyin.com/")
        return ResolvedStream(
            url = streamUrl,
            kind = kind,
            headers = recordHeaders,
            title = "抖音直播 $roomId",
            fileExtension = if (kind == StreamKind.Hls) "ts" else "flv",
        )
    }

    private fun douyinDecodeUrl(url: String): String = url
        .replace("\\u0026", "&")
        .replace("\\u002F", "/")
        .replace("\\u003D", "=")
        .replace("\\/", "/")

    private fun pullUrlMap(html: String, key: String): String {
        val needle = "\"$key\":"
        var from = 0
        while (true) {
            val keyPos = html.indexOf(needle, from)
            if (keyPos < 0) return ""
            from = keyPos + needle.length
            var bracePos = from
            while (bracePos < html.length && html[bracePos].isWhitespace()) bracePos += 1
            if (bracePos >= html.length || html[bracePos] != '{') continue
            val objText = jsonObjectAt(html, bracePos)
            if (objText.isEmpty()) continue
            val obj = runCatching { JSONObject(objText) }.getOrNull() ?: continue
            val url = qualityUrl(obj)
            if (url.isNotEmpty()) return url
        }
    }

    private fun qualityUrl(urls: JSONObject): String {
        for (quality in listOf("HD1", "FULL_HD1", "SD1", "SD2")) {
            val url = urls.optString(quality)
            if (url.startsWith("http", ignoreCase = true)) return url
        }
        val keys = urls.keys()
        while (keys.hasNext()) {
            val url = urls.optString(keys.next())
            if (url.startsWith("http", ignoreCase = true)) return url
        }
        return ""
    }

    // ---- 视频号 -------------------------------------------------------------

    private fun resolveWechatChannels(input: String, cancel: com.yihuijian.mobile.core.data.net.CancelFlag?): ResolvedStream {
        val uri = Uri.parse(input)
        val exportId = uri.getQueryParameter("eid")?.trim().orEmpty()
        val shortUri = uri.getQueryParameter("id")?.trim().orEmpty()
        if (exportId.isEmpty() && shortUri.isEmpty()) {
            throw ResolveException("视频号直播间解析失败：链接缺少直播间参数。")
        }
        val payload = JSONObject().put("baseReq", JSONObject()).put("needQrcodeUrl", false)
        if (exportId.isNotEmpty()) payload.put("exportId", exportId)
        if (shortUri.isNotEmpty()) payload.put("shortUri", shortUri)
        val headers = mapOf(
            "User-Agent" to Http.BROWSER_UA,
            "Accept" to "application/json, text/plain, */*",
            "Origin" to "https://channels.weixin.qq.com",
            "Referer" to input,
        )
        val response = Http.postJson(
            "https://channels.weixin.qq.com/finder-preview/api/live/get_live_info",
            payload,
            bearer = null,
            connectTimeoutMs = 15000,
            readTimeoutMs = 20000,
            cancel = cancel,
            maxBytes = API_LIMIT,
        )
        if (response.code == 0) {
            throw ResolveException("视频号直播间解析失败：${response.error ?: "网络错误"}")
        }
        if (response.code >= 400) {
            throw ResolveException("视频号直播间解析失败：接口返回 HTTP ${response.code}（链接可能已失效）。")
        }
        val root = response.json() ?: throw ResolveException("视频号直播间解析失败：直播信息格式异常。")
        var errCode = root.optInt("errCode", 0)
        var errMsg = root.optString("errMsg").trim()
        if (errMsg.isEmpty()) errMsg = root.optJSONObject("error")?.optString("message")?.trim().orEmpty()
        if (errCode != 0) {
            throw ResolveException("视频号直播间解析失败：${errMsg.ifEmpty { "接口返回错误。" }}")
        }
        val liveInfo = root.optJSONObject("data")?.optJSONObject("liveInfo")
        if (liveInfo == null || liveInfo.length() == 0) {
            throw ResolveException(
                "视频号直播间解析失败：${if (errMsg.isEmpty()) "未获取到直播信息，可能未开播、已下播，或链接已失效。" else "$errMsg（链接可能已失效）"}",
            )
        }
        val noPermission = liveInfo.optBoolean("noPermission", false)
        if (noPermission) {
            val wording = liveInfo.optString("noPermissionWording").trim()
            throw ResolveException("视频号直播间解析失败：${wording.ifEmpty { "无观看权限。" }}")
        }
        val liveStatus = liveInfo.optInt("liveStatus", 0)
        if (liveStatus == 2) throw ResolveException("视频号直播间解析失败：直播已结束。")
        if (liveStatus != 1) throw ResolveException("视频号直播间解析失败：当前未开播。")
        var streamUrl = liveInfo.optJSONObject("hlsStreamInfo")?.optString("liveCdnUrl")?.trim().orEmpty()
        var kind = StreamKind.Hls
        if (streamUrl.isEmpty()) {
            streamUrl = liveInfo.optJSONObject("flvStreamInfo")?.optString("liveCdnUrl")?.trim().orEmpty()
            if (streamUrl.isNotEmpty()) kind = StreamKind.Flv
        }
        if (streamUrl.isEmpty()) {
            throw ResolveException("视频号直播间解析失败：暂未找到可用直播流。")
        }
        streamUrl = preferHttps(streamUrl)
        val streamHeaders = mapOf(
            "User-Agent" to Http.BROWSER_UA,
            "Accept" to "*/*",
            "Range" to "bytes=0-4095",
            "Referer" to "https://channels.weixin.qq.com/",
        )
        ensureStreamReachable(streamUrl, streamHeaders, "视频号", cancel)
        val authorName = liveInfo.optJSONObject("authorInfo")?.optString("nickname")?.trim().orEmpty()
        return ResolvedStream(
            url = streamUrl,
            kind = kind,
            headers = mapOf(
                "User-Agent" to Http.BROWSER_UA,
                "Accept" to "*/*",
                "Referer" to "https://channels.weixin.qq.com/",
            ),
            title = if (authorName.isNotEmpty()) "视频号直播 $authorName" else linkTitle(input),
            fileExtension = if (kind == StreamKind.Hls) "ts" else "flv",
        )
    }

    private fun preferHttps(url: String): String =
        if (url.startsWith("http://", ignoreCase = true)) "https://" + url.substring(7) else url

    // ---- 快手 ---------------------------------------------------------------

    private fun resolveKuaishou(input: String, cancel: com.yihuijian.mobile.core.data.net.CancelFlag?): ResolvedStream {
        val headers = mapOf(
            "User-Agent" to Http.BROWSER_UA,
            "Accept" to "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8",
            "Accept-Language" to "zh-CN,zh;q=0.9",
            "Referer" to "https://live.kuaishou.com/",
        )
        val response = Http.request(input, headers = headers, connectTimeoutMs = 15000, readTimeoutMs = 25000, maxBytes = PAGE_LIMIT, cancel = cancel)
        if (response.code == 0 && response.body.isEmpty()) {
            throw ResolveException("快手直播间解析失败：${response.error ?: "网络错误"}")
        }
        if (response.code >= 400) {
            throw ResolveException("快手直播间解析失败：页面返回 HTTP ${response.code}（链接可能已失效）。")
        }
        val html = response.text()
        var live = false
        var knownLiveState = false
        val livingPos = html.indexOf("\"isLiving\":")
        if (livingPos >= 0) {
            var valuePos = livingPos + "\"isLiving\":".length
            while (valuePos < html.length && html[valuePos].isWhitespace()) valuePos += 1
            if (html.startsWith("true", valuePos)) {
                live = true
                knownLiveState = true
            } else if (html.startsWith("false", valuePos)) {
                knownLiveState = true
            }
        }
        val keyPos = IntArray(1) { -1 }
        val liveText = jsonObjectAtKey(html, "liveStream", 0, keyPos)
        val errorText = jsonObjectAtKey(html, "errorType", maxOf(0, keyPos[0]))
        var errorType = 0
        var errorTitle = ""
        if (errorText.isNotEmpty()) {
            val errorObj = runCatching { JSONObject(errorText) }.getOrNull()
            if (errorObj != null) {
                errorType = errorObj.optInt("type", 0)
                errorTitle = errorObj.optString("title").trim()
            }
        }
        if (errorType == 2 || errorTitle.contains("请求过快")) {
            throw ResolveException("快手直播间解析失败：请求过快，请稍后重试。")
        }
        if (liveText.isEmpty()) {
            if (knownLiveState && !live) {
                throw ResolveException("快手直播间解析失败：当前未开播或直播已结束。")
            }
            throw ResolveException("快手直播间解析失败：未找到直播流，可能未开播、已下播，或链接已失效。")
        }
        val liveStream = runCatching { JSONObject(liveText) }.getOrNull()
            ?: throw ResolveException("快手直播间解析失败：直播信息格式异常。")
        val authorText = jsonObjectAtKey(html, "author", maxOf(0, keyPos[0]))
        val authorName = runCatching { JSONObject(authorText).optString("name").trim() }.getOrDefault("")
        val playUrls = liveStream.optJSONObject("playUrls") ?: JSONObject()
        val h264 = playUrls.optJSONObject("h264") ?: JSONObject()
        var streamUrl = httpsUrl(h264.optString("hlsPlayUrl"))
        var kind = StreamKind.Hls
        if (streamUrl.isEmpty()) streamUrl = httpsUrl(liveStream.optString("hlsPlayUrl"))
        if (streamUrl.isEmpty()) {
            val flv = kuaishouFlvUrl(h264)
            if (flv.isNotEmpty()) {
                streamUrl = preferHttps(flv)
                kind = StreamKind.Flv
            }
        }
        if (streamUrl.isEmpty()) {
            val hevcFlv = kuaishouFlvUrl(playUrls.optJSONObject("hevc") ?: JSONObject())
            if (hevcFlv.isNotEmpty()) {
                streamUrl = preferHttps(hevcFlv)
                kind = StreamKind.Flv
            }
        }
        if (streamUrl.isEmpty()) {
            throw ResolveException("快手直播间解析失败：暂未找到可用直播流，可能主播尚未推流。")
        }
        val streamHeaders = mapOf(
            "User-Agent" to Http.BROWSER_UA,
            "Accept" to "*/*",
            "Range" to "bytes=0-4095",
            "Referer" to "https://live.kuaishou.com/",
        )
        ensureStreamReachable(streamUrl, streamHeaders, "快手", cancel)
        return ResolvedStream(
            url = streamUrl,
            kind = kind,
            headers = mapOf(
                "User-Agent" to Http.BROWSER_UA,
                "Accept" to "*/*",
                "Referer" to "https://live.kuaishou.com/",
            ),
            title = if (authorName.isNotEmpty()) "快手直播 $authorName" else linkTitle(input),
            fileExtension = if (kind == StreamKind.Hls) "ts" else "flv",
        )
    }

    private fun httpsUrl(value: String): String {
        val trimmed = value.trim()
        return if (trimmed.startsWith("http", ignoreCase = true)) preferHttps(trimmed) else ""
    }

    private fun kuaishouFlvUrl(quality: JSONObject): String {
        for (key in listOf("flvPlayUrl", "playUrl")) {
            val url = quality.optString(key).trim()
            if (url.startsWith("http", ignoreCase = true)) return url
        }
        val reps = quality.optJSONObject("adaptationSet")?.optJSONArray("representation") ?: JSONArray()
        var bestUrl = ""
        var bestBitrate = -1
        var bestHidden = true
        for (i in 0 until reps.length()) {
            val rep = reps.optJSONObject(i) ?: continue
            val url = rep.optString("url").trim()
            if (!url.startsWith("http", ignoreCase = true)) continue
            val hidden = rep.optBoolean("hidden", false)
            val bitrate = rep.optInt("bitrate", 0)
            val better = bestUrl.isEmpty() || (bestHidden && !hidden) ||
                (bestHidden == hidden && bitrate > bestBitrate)
            if (better) {
                bestUrl = url
                bestBitrate = bitrate
                bestHidden = hidden
            }
        }
        return bestUrl
    }

    // ---- B站 ----------------------------------------------------------------

    private fun resolveBilibili(input: String, cancel: com.yihuijian.mobile.core.data.net.CancelFlag?): ResolvedStream {
        var roomId = bilibiliRoomId(input)
        if (roomId.isEmpty()) {
            val pageHeaders = mapOf(
                "User-Agent" to Http.BROWSER_UA,
                "Accept" to "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8",
                "Accept-Language" to "zh-CN,zh;q=0.9",
                "Referer" to "https://live.bilibili.com/",
            )
            val page = Http.request(input, headers = pageHeaders, connectTimeoutMs = 15000, readTimeoutMs = 20000, maxBytes = API_LIMIT, cancel = cancel)
            if (page.code == 0) throw ResolveException("B站直播间解析失败：${page.error ?: "网络错误"}")
            if (page.code >= 400) throw ResolveException("B站直播间解析失败：页面返回 HTTP ${page.code}（链接可能已失效）。")
            val host = runCatching { URL(page.finalUrl).host.lowercase(Locale.ROOT) }.getOrDefault("")
            if (host != "live.bilibili.com") {
                throw ResolveException("B站直播间解析失败：该链接不是有效的B站直播间地址。")
            }
            roomId = bilibiliRoomId(page.finalUrl)
            if (roomId.isEmpty()) throw ResolveException("B站直播间解析失败：无法从链接中识别直播间号。")
        }
        val apiHeaders = mapOf(
            "User-Agent" to Http.BROWSER_UA,
            "Accept" to "application/json, text/plain, */*",
            "Accept-Language" to "zh-CN,zh;q=0.9",
            "Referer" to "https://live.bilibili.com/",
        )
        val infoResp = Http.getJson(
            "https://api.live.bilibili.com/room/v1/Room/get_info?room_id=$roomId",
            headers = apiHeaders,
            connectTimeoutMs = 15000,
            readTimeoutMs = 20000,
            cancel = cancel,
            maxBytes = API_LIMIT,
        )
        if (infoResp.code == 0) throw ResolveException("B站直播间解析失败：${infoResp.error ?: "网络错误"}")
        if (infoResp.code >= 400) throw ResolveException("B站直播间解析失败：接口返回 HTTP ${infoResp.code}（链接可能已失效）。")
        val infoRoot = infoResp.json() ?: throw ResolveException("B站直播间解析失败：直播间信息格式异常。")
        val infoCode = infoRoot.optInt("code", -1)
        if (infoCode != 0) {
            val message = infoRoot.optString("msg").ifEmpty { infoRoot.optString("message") }.trim()
            throw ResolveException("B站直播间解析失败：${message.ifEmpty { "接口返回错误。" }}")
        }
        val infoData = infoRoot.optJSONObject("data")
        if (infoData == null || infoData.length() == 0) {
            throw ResolveException("B站直播间解析失败：未获取到直播间信息，可能房间不存在或链接已失效。")
        }
        val realRoomId = infoData.optLong("room_id", 0)
        if (realRoomId > 0) roomId = realRoomId.toString()
        val roomTitle = infoData.optString("title").trim()
        if (infoData.optInt("live_status", 0) != 1) {
            throw ResolveException("B站直播间解析失败：当前未开播或直播已结束。")
        }
        val playUrl = "https://api.live.bilibili.com/xlive/web-room/v2/index/getRoomPlayInfo" +
            "?room_id=$roomId&protocol=0,1&format=0,1,2&codec=0,1&qn=10000&platform=web&ptype=8&dolby=5&panorama=1"
        val playResp = Http.getJson(playUrl, headers = apiHeaders, connectTimeoutMs = 15000, readTimeoutMs = 20000, cancel = cancel, maxBytes = API_LIMIT)
        if (playResp.code == 0) throw ResolveException("B站直播间解析失败：${playResp.error ?: "网络错误"}")
        if (playResp.code >= 400) throw ResolveException("B站直播间解析失败：接口返回 HTTP ${playResp.code}（链接可能已失效）。")
        val playRoot = playResp.json() ?: throw ResolveException("B站直播间解析失败：播放地址格式异常。")
        val playCode = playRoot.optInt("code", -1)
        if (playCode != 0) {
            val message = playRoot.optString("msg").ifEmpty { playRoot.optString("message") }.trim()
            throw ResolveException("B站直播间解析失败：${message.ifEmpty { "接口返回错误。" }}")
        }
        val playData = playRoot.optJSONObject("data")
        if (playData == null || playData.length() == 0) {
            throw ResolveException("B站直播间解析失败：未获取到播放地址，可能链接已失效。")
        }
        if (playData.optInt("live_status", 0) != 1) {
            throw ResolveException("B站直播间解析失败：当前未开播或直播已结束。")
        }
        val stream = bilibiliStreamFromPlayInfo(playData)
            ?: throw ResolveException("B站直播间解析失败：暂未找到可用直播流，可能主播尚未推流。")
        val streamHeaders = mapOf(
            "User-Agent" to Http.BROWSER_UA,
            "Accept" to "*/*",
            "Range" to "bytes=0-4095",
            "Referer" to "https://live.bilibili.com/",
        )
        ensureStreamReachable(stream.first, streamHeaders, "B站", cancel)
        return ResolvedStream(
            url = stream.first,
            kind = stream.second,
            headers = mapOf(
                "User-Agent" to Http.BROWSER_UA,
                "Accept" to "*/*",
                "Referer" to "https://live.bilibili.com/",
            ),
            title = if (roomTitle.isNotEmpty()) roomTitle else "B站直播 $roomId",
            fileExtension = if (stream.second == StreamKind.Hls) "ts" else "flv",
        )
    }

    private fun bilibiliRoomId(url: String): String {
        val path = runCatching { URL(url).path }.getOrDefault("")
        return Regex("^/(?:h5/|blanc/)?(\\d+)(?:/|$)").find(path)?.groupValues?.get(1).orEmpty()
    }

    private fun bilibiliCodecObject(streams: JSONArray, protocol: String, format: String, codec: String): JSONObject? {
        for (i in 0 until streams.length()) {
            val stream = streams.optJSONObject(i) ?: continue
            if (stream.optString("protocol_name") != protocol) continue
            val formats = stream.optJSONArray("format") ?: continue
            for (j in 0 until formats.length()) {
                val formatObj = formats.optJSONObject(j) ?: continue
                if (formatObj.optString("format_name") != format) continue
                val codecs = formatObj.optJSONArray("codec") ?: continue
                for (k in 0 until codecs.length()) {
                    val codecObj = codecs.optJSONObject(k) ?: continue
                    if (codecObj.optString("codec_name") == codec) return codecObj
                }
            }
        }
        return null
    }

    private fun bilibiliStreamUrl(codec: JSONObject): String {
        val baseUrl = codec.optString("base_url").trim()
        val urlInfos = codec.optJSONArray("url_info") ?: return ""
        for (i in 0 until urlInfos.length()) {
            val info = urlInfos.optJSONObject(i) ?: continue
            var host = info.optString("host").trim()
            val extra = info.optString("extra").trim()
            if (host.isEmpty()) continue
            if (host.startsWith("//")) host = "https:$host"
            var url = when {
                baseUrl.startsWith("http", ignoreCase = true) -> baseUrl
                baseUrl.startsWith("/") -> host + baseUrl
                baseUrl.isNotEmpty() -> "$host/$baseUrl"
                else -> host
            }
            if (extra.isNotEmpty()) {
                url = when {
                    url.endsWith("?") || url.endsWith("&") -> url + extra
                    url.contains("?") -> "$url&$extra"
                    else -> "$url?$extra"
                }
            }
            if (url.startsWith("http", ignoreCase = true)) return url
        }
        return ""
    }

    private fun bilibiliStreamFromPlayInfo(data: JSONObject): Pair<String, StreamKind>? {
        val streams = data.optJSONObject("playurl_info")?.optJSONObject("playurl")?.optJSONArray("stream") ?: return null
        val candidates = listOf(
            Triple(Triple("http_hls", "ts", "avc"), StreamKind.Hls, ""),
            Triple(Triple("http_hls", "fmp4", "avc"), StreamKind.Hls, ""),
            Triple(Triple("http_stream", "flv", "avc"), StreamKind.Flv, ""),
            Triple(Triple("http_hls", "ts", "hevc"), StreamKind.Hls, ""),
            Triple(Triple("http_stream", "flv", "hevc"), StreamKind.Flv, ""),
        )
        for (candidate in candidates) {
            val (key, kind) = candidate.first to candidate.second
            val codec = bilibiliCodecObject(streams, key.first, key.second, key.third) ?: continue
            val url = bilibiliStreamUrl(codec)
            if (url.isNotEmpty()) return url to kind
        }
        return null
    }
}
