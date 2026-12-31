package com.yihuijian.mobile.core.data.media

import com.yihuijian.mobile.core.data.net.CancelFlag
import com.yihuijian.mobile.core.data.net.CancelledException
import com.yihuijian.mobile.core.data.net.Http
import java.io.BufferedOutputStream
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.net.URL
import java.util.Locale

class RecordException(message: String) : Exception(message)

data class RecordResult(val durationSec: Int)

object StreamRecorder {
    private data class HlsSegment(val seq: Long, val url: String, val durationMs: Long)

    private data class HlsPlaylist(
        val segments: List<HlsSegment>,
        val targetDurationSec: Int,
        val ended: Boolean,
        val masterUrl: String?,
    )

    fun downloadDirect(
        url: String,
        headers: Map<String, String>,
        outFile: File,
        cancel: CancelFlag?,
        onProgress: (Float) -> Unit,
    ): Long {
        return try {
            Http.downloadToFile(
                url = url,
                dest = outFile,
                headers = headers,
                connectTimeoutMs = 15000,
                readTimeoutMs = 60000,
                cancel = cancel,
                onProgress = { received, total ->
                    if (total > 0) {
                        onProgress((received * 100.0 / total).toFloat().coerceIn(0f, 100f))
                    } else {
                        onProgress(0f)
                    }
                },
            )
        } catch (e: CancelledException) {
            throw e
        } catch (e: IOException) {
            if (cancel?.isCancelled == true) throw CancelledException()
            throw RecordException("下载失败：${e.message ?: "网络错误"}")
        }
    }

    fun recordHls(
        streamUrl: String,
        headers: Map<String, String>,
        outFile: File,
        cancel: CancelFlag?,
        onTick: (Int) -> Unit,
    ): RecordResult {
        var mediaUrl = streamUrl
        var playlist = fetchPlaylist(mediaUrl, headers, cancel)
        var guard = 0
        while (playlist.masterUrl != null && guard < 3) {
            mediaUrl = playlist.masterUrl!!
            playlist = fetchPlaylist(mediaUrl, headers, cancel)
            guard += 1
        }
        outFile.parentFile?.mkdirs()
        if (outFile.exists()) outFile.delete()

        val downloaded = HashSet<Long>()
        var durationMs = 0L
        var lastTickSec = -1
        var emptyPolls = 0
        try {
            BufferedOutputStream(FileOutputStream(outFile)).use { output ->
                while (true) {
                    cancel?.throwIfCancelled()
                    var newCount = 0
                    for (segment in playlist.segments) {
                        cancel?.throwIfCancelled()
                        if (downloaded.contains(segment.seq)) continue
                        val bytes = fetchSegment(segment.url, headers, cancel)
                        output.write(bytes)
                        output.flush()
                        downloaded.add(segment.seq)
                        durationMs += segment.durationMs
                        newCount += 1
                        val sec = (durationMs / 1000L).toInt()
                        if (sec != lastTickSec) {
                            lastTickSec = sec
                            onTick(sec.coerceAtLeast(0))
                        }
                    }
                    if (playlist.ended) break
                    if (newCount > 0) {
                        emptyPolls = 0
                    } else {
                        emptyPolls += 1
                    }
                    cancel?.throwIfCancelled()
                    Thread.sleep(maxOf(1000L, minOf(playlist.targetDurationSec * 1000L, 5000L)))
                    cancel?.throwIfCancelled()
                    var retries = 0
                    while (true) {
                        try {
                            playlist = fetchPlaylist(mediaUrl, headers, cancel)
                            break
                        } catch (e: CancelledException) {
                            throw e
                        } catch (e: RecordException) {
                            retries += 1
                            if (retries >= 3 || emptyPolls >= 30) throw e
                            Thread.sleep(1500L)
                            cancel?.throwIfCancelled()
                        }
                    }
                    if (playlist.masterUrl != null) {
                        mediaUrl = playlist.masterUrl
                        playlist = fetchPlaylist(mediaUrl, headers, cancel)
                    }
                }
            }
        } catch (e: CancelledException) {
            throw e
        } catch (e: IOException) {
            if (cancel?.isCancelled == true) throw CancelledException()
            throw RecordException("直播录制失败：${e.message ?: "写入文件失败"}")
        }
        if (outFile.length() <= 0) throw RecordException("直播录制失败：未录制到有效内容")
        return RecordResult((durationMs / 1000L).toInt().coerceAtLeast(1))
    }

    private fun fetchPlaylist(url: String, headers: Map<String, String>, cancel: CancelFlag?): HlsPlaylist {
        val response = Http.request(
            url = url,
            headers = headers + mapOf("Accept" to "*/*"),
            connectTimeoutMs = 15000,
            readTimeoutMs = 20000,
            maxBytes = 4 * 1024 * 1024,
            cancel = cancel,
        )
        cancel?.throwIfCancelled()
        if (!response.ok) {
            throw RecordException("获取直播播放列表失败：${response.error ?: "HTTP ${response.code}"}")
        }
        return parsePlaylist(response.text(), url)
    }

    private fun parsePlaylist(text: String, baseUrl: String): HlsPlaylist {
        val lines = text.removePrefix("\uFEFF").split('\n').map { it.trim() }.filter { it.isNotEmpty() }
        if (lines.isEmpty() || !lines.first().startsWith("#EXTM3U")) {
            throw RecordException("直播流不是有效的 m3u8 播放列表")
        }
        val isMaster = lines.any { it.startsWith("#EXT-X-STREAM-INF") }
        if (isMaster) {
            var bestBandwidth = -1L
            var bestUrl = ""
            var pendingBandwidth = 0L
            var hasPending = false
            for (line in lines) {
                if (line.startsWith("#EXT-X-STREAM-INF")) {
                    val match = Regex("BANDWIDTH=(\\d+)").find(line)
                    pendingBandwidth = match?.groupValues?.get(1)?.toLongOrNull() ?: 0L
                    hasPending = true
                } else if (!line.startsWith("#") && hasPending) {
                    val resolved = runCatching { URL(URL(baseUrl), line).toString() }.getOrDefault("")
                    if (resolved.isNotEmpty() && pendingBandwidth > bestBandwidth) {
                        bestBandwidth = pendingBandwidth
                        bestUrl = resolved
                    }
                    hasPending = false
                }
            }
            if (bestUrl.isEmpty()) throw RecordException("无法从主播放列表中选择清晰度")
            return HlsPlaylist(emptyList(), 4, false, bestUrl)
        }
        var mediaSequence = 0L
        var targetDuration = 4
        var ended = false
        var pendingDurationMs = -1L
        val segments = ArrayList<HlsSegment>()
        for (line in lines) {
            when {
                line.startsWith("#EXT-X-MEDIA-SEQUENCE:") ->
                    mediaSequence = line.removePrefix("#EXT-X-MEDIA-SEQUENCE:").trim().toLongOrNull() ?: 0L
                line.startsWith("#EXT-X-TARGETDURATION:") ->
                    targetDuration = line.removePrefix("#EXT-X-TARGETDURATION:").trim().toDoubleOrNull()?.toInt() ?: 4
                line.startsWith("#EXT-X-ENDLIST") -> ended = true
                line.startsWith("#EXTINF:") -> {
                    val raw = line.removePrefix("#EXTINF:").substringBefore(',').trim()
                    val seconds = raw.toDoubleOrNull() ?: 0.0
                    pendingDurationMs = (seconds * 1000.0).toLong()
                }
                !line.startsWith("#") -> {
                    if (pendingDurationMs >= 0) {
                        val resolved = runCatching { URL(URL(baseUrl), line).toString() }.getOrDefault("")
                        if (resolved.isNotEmpty()) {
                            segments.add(HlsSegment(mediaSequence + segments.size, resolved, pendingDurationMs))
                        }
                        pendingDurationMs = -1L
                    }
                }
            }
        }
        return HlsPlaylist(segments, maxOf(1, targetDuration), ended, null)
    }

    private fun fetchSegment(url: String, headers: Map<String, String>, cancel: CancelFlag?): ByteArray {
        var lastError = ""
        for (attempt in 0 until 2) {
            cancel?.throwIfCancelled()
            val response = Http.request(
                url = url,
                headers = headers + mapOf("Accept" to "*/*"),
                connectTimeoutMs = 15000,
                readTimeoutMs = 30000,
                maxBytes = 128 * 1024 * 1024,
                cancel = cancel,
            )
            if (response.ok && response.body.isNotEmpty()) return response.body
            lastError = if (response.error != null) response.error!! else "HTTP ${response.code}"
            if (response.code in 400..499) break
        }
        throw RecordException("下载直播分片失败：$lastError")
    }

    fun recordStream(
        streamUrl: String,
        headers: Map<String, String>,
        outFile: File,
        cancel: CancelFlag?,
        onTick: (Int) -> Unit,
    ): RecordResult {
        outFile.parentFile?.mkdirs()
        if (outFile.exists()) outFile.delete()
        var bytes = 0L
        val startedAt = System.currentTimeMillis()
        var lastTickSec = -1
        try {
            val handle = Http.openStream(
                url = streamUrl,
                headers = headers + mapOf("Accept" to "*/*"),
                connectTimeoutMs = 15000,
                readTimeoutMs = 30000,
                cancel = cancel,
            )
            try {
                FileOutputStream(outFile).use { output ->
                    val buffer = ByteArray(64 * 1024)
                    while (true) {
                        cancel?.throwIfCancelled()
                        val read = try {
                            handle.input.read(buffer)
                        } catch (e: IOException) {
                            if (cancel?.isCancelled == true) throw CancelledException()
                            throw e
                        }
                        if (read < 0) break
                        output.write(buffer, 0, read)
                        bytes += read
                        val elapsedSec = ((System.currentTimeMillis() - startedAt) / 1000L).toInt()
                        if (elapsedSec != lastTickSec) {
                            lastTickSec = elapsedSec
                            onTick(elapsedSec.coerceAtLeast(1))
                        }
                    }
                    output.flush()
                }
            } finally {
                handle.close()
                cancel?.unbind()
            }
        } catch (e: CancelledException) {
            throw e
        } catch (e: IOException) {
            if (cancel?.isCancelled == true) throw CancelledException()
            throw RecordException("直播录制失败：${e.message ?: "连接中断"}")
        }
        if (bytes <= 0 || outFile.length() <= 0) {
            throw RecordException("直播录制失败：未录制到有效内容")
        }
        val elapsedSec = ((System.currentTimeMillis() - startedAt) / 1000L).toInt()
        return RecordResult(maxOf(1, elapsedSec))
    }
}
