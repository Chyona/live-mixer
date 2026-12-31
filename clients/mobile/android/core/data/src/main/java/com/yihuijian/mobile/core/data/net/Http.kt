package com.yihuijian.mobile.core.data.net

import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.io.InputStream
import java.net.HttpURLConnection
import java.net.URL
import java.util.concurrent.atomic.AtomicBoolean

class CancelledException : Exception("已取消")

class CancelFlag {
    private val cancelled = AtomicBoolean(false)
    private val lock = Any()
    private var onCancel: (() -> Unit)? = null

    fun bind(block: () -> Unit) {
        var callNow = false
        synchronized(lock) {
            if (cancelled.get()) callNow = true else onCancel = block
        }
        if (callNow) {
            runCatching { block() }
        }
    }

    fun unbind() {
        synchronized(lock) { onCancel = null }
    }

    fun cancel() {
        if (cancelled.compareAndSet(false, true)) {
            val callback = synchronized(lock) { onCancel }
            runCatching { callback?.invoke() }
        }
    }

    val isCancelled: Boolean get() = cancelled.get()

    fun throwIfCancelled() {
        if (cancelled.get()) throw CancelledException()
    }
}

data class HttpResponse(
    val code: Int,
    val body: ByteArray,
    val headers: Map<String, String>,
    val finalUrl: String,
    val error: String? = null,
) {
    val ok: Boolean get() = error == null && code in 200..299

    fun text(): String = String(body, Charsets.UTF_8)

    fun json(): JSONObject? = runCatching { JSONObject(text()) }.getOrNull()

    fun header(name: String): String? = headers[name.lowercase()]
}

class UploadFile(
    val path: String,
    val fieldName: String = "file",
    val fileName: String,
    val mimeType: String,
)

object Http {
    const val BROWSER_UA =
        "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 " +
            "(KHTML, like Gecko) Chrome/141.0.0.0 Safari/537.36"

    private fun normalizeHeaders(headers: Map<String, String>): Map<String, String> {
        val result = LinkedHashMap<String, String>()
        headers.forEach { (key, value) -> result[key.lowercase()] = value }
        return result
    }

    private fun openConnection(
        url: String,
        method: String,
        headers: Map<String, String>,
        body: ByteArray?,
        contentType: String?,
        connectTimeoutMs: Int,
        readTimeoutMs: Int,
        cancel: CancelFlag?,
    ): HttpURLConnection {
        val connection = URL(url).openConnection() as HttpURLConnection
        connection.requestMethod = method
        connection.instanceFollowRedirects = false
        connection.connectTimeout = connectTimeoutMs
        connection.readTimeout = readTimeoutMs
        connection.useCaches = false
        val normalized = normalizeHeaders(headers)
        normalized.forEach { (key, value) ->
            if (key != "content-type" || contentType == null) connection.setRequestProperty(key, value)
        }
        if (contentType != null) connection.setRequestProperty("Content-Type", contentType)
        if (body != null) {
            connection.doOutput = true
            connection.setFixedLengthStreamingMode(body.size)
            cancel?.bind { runCatching { connection.disconnect() } }
            connection.outputStream.use { it.write(body) }
        }
        return connection
    }

    private fun readAllLimited(input: InputStream, maxBytes: Int): ByteArray {
        val out = java.io.ByteArrayOutputStream()
        val buffer = ByteArray(8192)
        var total = 0
        while (true) {
            val read = input.read(buffer)
            if (read < 0) break
            val keep = minOf(read, maxBytes - total)
            if (keep > 0) {
                out.write(buffer, 0, keep)
                total += keep
            }
            if (total >= maxBytes) break
        }
        return out.toByteArray()
    }

    fun request(
        url: String,
        method: String = "GET",
        headers: Map<String, String> = emptyMap(),
        body: ByteArray? = null,
        contentType: String? = null,
        connectTimeoutMs: Int = 15000,
        readTimeoutMs: Int = 60000,
        maxBytes: Int = 4 * 1024 * 1024,
        cancel: CancelFlag? = null,
    ): HttpResponse {
        var currentUrl = url
        var currentMethod = method
        var currentBody = body
        var redirects = 0
        while (true) {
            cancel?.throwIfCancelled()
            var connection: HttpURLConnection? = null
            try {
                connection = openConnection(
                    currentUrl, currentMethod, headers, currentBody, contentType,
                    connectTimeoutMs, readTimeoutMs, cancel,
                )
                val code = connection.responseCode
                val responseHeaders = LinkedHashMap<String, String>()
                connection.headerFields?.forEach { (key, values) ->
                    if (key != null && values != null && values.isNotEmpty()) {
                        responseHeaders[key.lowercase()] = values.joinToString(", ")
                    }
                }
                if (code in 301..308 && redirects < 6) {
                    val location = responseHeaders["location"]
                    if (!location.isNullOrBlank()) {
                        val next = URL(URL(currentUrl), location).toString()
                        if (code == 307 || code == 308) {
                            // 保持方法
                        } else if (currentMethod != "GET" && currentMethod != "HEAD") {
                            currentMethod = "GET"
                            currentBody = null
                        }
                        currentUrl = next
                        redirects += 1
                        connection.disconnect()
                        continue
                    }
                }
                val stream = if (code in 200..299) connection.inputStream else connection.errorStream
                val bytes = if (stream != null) {
                    stream.use { readAllLimited(it, if (code in 200..299) maxBytes else 64 * 1024) }
                } else {
                    ByteArray(0)
                }
                return HttpResponse(code, bytes, responseHeaders, currentUrl)
            } catch (e: CancelledException) {
                throw e
            } catch (e: java.net.SocketTimeoutException) {
                return HttpResponse(0, ByteArray(0), emptyMap(), currentUrl, "请求超时")
            } catch (e: IOException) {
                if (cancel?.isCancelled == true) throw CancelledException()
                return HttpResponse(0, ByteArray(0), emptyMap(), currentUrl, e.message?.takeIf { it.isNotBlank() } ?: "网络错误")
            } catch (e: Exception) {
                if (cancel?.isCancelled == true) throw CancelledException()
                return HttpResponse(0, ByteArray(0), emptyMap(), currentUrl, e.message?.takeIf { it.isNotBlank() } ?: "请求失败")
            } finally {
                runCatching { connection?.disconnect() }
            }
        }
    }

    fun postJson(
        url: String,
        json: JSONObject,
        bearer: String? = null,
        connectTimeoutMs: Int = 15000,
        readTimeoutMs: Int = 60000,
        cancel: CancelFlag? = null,
        maxBytes: Int = 4 * 1024 * 1024,
    ): HttpResponse {
        val headers = LinkedHashMap<String, String>()
        headers["Accept"] = "application/json"
        if (bearer != null) headers["Authorization"] = "Bearer $bearer"
        return request(
            url = url,
            method = "POST",
            headers = headers,
            body = json.toString().toByteArray(Charsets.UTF_8),
            contentType = "application/json",
            connectTimeoutMs = connectTimeoutMs,
            readTimeoutMs = readTimeoutMs,
            maxBytes = maxBytes,
            cancel = cancel,
        )
    }

    fun getJson(
        url: String,
        bearer: String? = null,
        headers: Map<String, String> = emptyMap(),
        connectTimeoutMs: Int = 15000,
        readTimeoutMs: Int = 30000,
        cancel: CancelFlag? = null,
        maxBytes: Int = 4 * 1024 * 1024,
    ): HttpResponse {
        val all = LinkedHashMap<String, String>()
        all["Accept"] = "application/json"
        all.putAll(headers)
        if (bearer != null) all["Authorization"] = "Bearer $bearer"
        return request(url, "GET", all, null, null, connectTimeoutMs, readTimeoutMs, maxBytes, cancel)
    }

    fun postMultipart(
        url: String,
        fields: List<Pair<String, String>>,
        file: UploadFile? = null,
        bearer: String? = null,
        connectTimeoutMs: Int = 15000,
        readTimeoutMs: Int = 60000,
        cancel: CancelFlag? = null,
        maxBytes: Int = 4 * 1024 * 1024,
    ): HttpResponse {
        val boundary = "----LivemixBoundary" + System.nanoTime().toString(16)
        val filePart: (java.io.OutputStream) -> Unit = { output ->
            if (file != null) {
                val source = File(file.path)
                if (!source.exists()) throw IOException("待上传文件不存在：${file.path}")
                val head = buildString {
                    append("--").append(boundary).append("\r\n")
                    append("Content-Disposition: form-data; name=\"").append(file.fieldName)
                    append("\"; filename=\"").append(file.fileName).append("\"\r\n")
                    append("Content-Type: ").append(file.mimeType).append("\r\n\r\n")
                }
                output.write(head.toByteArray(Charsets.UTF_8))
                source.inputStream().use { input ->
                    val buffer = ByteArray(64 * 1024)
                    while (true) {
                        cancel?.throwIfCancelled()
                        val read = input.read(buffer)
                        if (read < 0) break
                        output.write(buffer, 0, read)
                    }
                }
                output.write("\r\n".toByteArray(Charsets.UTF_8))
            }
            output.write("--$boundary--\r\n".toByteArray(Charsets.UTF_8))
            output.flush()
        }

        // 预先计算长度，避免 chunked 编码被部分网关拒绝
        var length = 0L
        fields.forEach { (name, value) ->
            val head = "--$boundary\r\nContent-Disposition: form-data; name=\"$name\"\r\n\r\n"
            length += head.toByteArray(Charsets.UTF_8).size + value.toByteArray(Charsets.UTF_8).size + 2
        }
        if (file != null) {
            val source = File(file.path)
            if (!source.exists()) {
                return HttpResponse(0, ByteArray(0), emptyMap(), url, "待上传文件不存在：${file.path}")
            }
            val head = "--$boundary\r\nContent-Disposition: form-data; name=\"${file.fieldName}\"; filename=\"${file.fileName}\"\r\nContent-Type: ${file.mimeType}\r\n\r\n"
            length += head.toByteArray(Charsets.UTF_8).size + source.length() + 2
        }
        val tail = "--$boundary--\r\n".toByteArray(Charsets.UTF_8).size
        length += tail

        var connection: HttpURLConnection? = null
        try {
            connection = URL(url).openConnection() as HttpURLConnection
            connection.requestMethod = "POST"
            connection.connectTimeout = connectTimeoutMs
            connection.readTimeout = readTimeoutMs
            connection.doOutput = true
            connection.setRequestProperty("Content-Type", "multipart/form-data; boundary=$boundary")
            connection.setRequestProperty("Accept", "application/json")
            if (bearer != null) connection.setRequestProperty("Authorization", "Bearer $bearer")
            connection.setFixedLengthStreamingMode(length.toInt())
            val target = connection
            cancel?.bind { runCatching { target.disconnect() } }
            connection.outputStream.use { output ->
                fields.forEach { (name, value) ->
                    val head = "--$boundary\r\nContent-Disposition: form-data; name=\"$name\"\r\n\r\n"
                    output.write(head.toByteArray(Charsets.UTF_8))
                    output.write(value.toByteArray(Charsets.UTF_8))
                    output.write("\r\n".toByteArray(Charsets.UTF_8))
                }
                filePart(output)
            }
            val code = connection.responseCode
            val responseHeaders = LinkedHashMap<String, String>()
            connection.headerFields?.forEach { (key, values) ->
                if (key != null && values != null && values.isNotEmpty()) {
                    responseHeaders[key.lowercase()] = values.joinToString(", ")
                }
            }
            val stream = if (code in 200..299) connection.inputStream else connection.errorStream
            val bytes = if (stream != null) {
                stream.use { readAllLimited(it, if (code in 200..299) maxBytes else 64 * 1024) }
            } else ByteArray(0)
            return HttpResponse(code, bytes, responseHeaders, url)
        } catch (e: CancelledException) {
            throw e
        } catch (e: java.net.SocketTimeoutException) {
            if (cancel?.isCancelled == true) throw CancelledException()
            return HttpResponse(0, ByteArray(0), emptyMap(), url, "上传超时")
        } catch (e: IOException) {
            if (cancel?.isCancelled == true) throw CancelledException()
            return HttpResponse(0, ByteArray(0), emptyMap(), url, e.message?.takeIf { it.isNotBlank() } ?: "网络错误")
        } finally {
            runCatching { connection?.disconnect() }
        }
    }

    data class ProbeResult(
        val status: Int,
        val headers: Map<String, String>,
        val bytes: ByteArray,
        val finalUrl: String,
        val error: String? = null,
    ) {
        val networkOk: Boolean get() = error == null && status > 0
        val contentType: String get() = headers["content-type"]?.lowercase() ?: ""
    }

    fun probe(
        url: String,
        headers: Map<String, String> = emptyMap(),
        connectTimeoutMs: Int = 8000,
        readTimeoutMs: Int = 8000,
        cancel: CancelFlag? = null,
        readMax: Int = 8192,
    ): ProbeResult {
        var current = url
        var redirects = 0
        while (true) {
            cancel?.throwIfCancelled()
            var connection: HttpURLConnection? = null
            try {
                connection = openConnection(current, "GET", headers, null, null, connectTimeoutMs, readTimeoutMs, cancel)
                val code = connection.responseCode
                val responseHeaders = LinkedHashMap<String, String>()
                connection.headerFields?.forEach { (key, values) ->
                    if (key != null && values != null && values.isNotEmpty()) {
                        responseHeaders[key.lowercase()] = values.joinToString(", ")
                    }
                }
                if (code in 301..303 || code in 307..308) {
                    val location = responseHeaders["location"]
                    if (!location.isNullOrBlank() && redirects < 6) {
                        current = URL(URL(current), location).toString()
                        redirects += 1
                        connection.disconnect()
                        continue
                    }
                }
                val bytes = if (code in 200..299) {
                    val input = connection.inputStream
                    val buffer = ByteArray(readMax)
                    var total = 0
                    try {
                        while (total < readMax) {
                            val read = input.read(buffer, total, readMax - total)
                            if (read < 0) break
                            total += read
                        }
                    } catch (_: java.net.SocketTimeoutException) {
                        // 直播流不会主动结束，读到一部分即可
                    } finally {
                        runCatching { input.close() }
                    }
                    buffer.copyOf(total)
                } else {
                    ByteArray(0)
                }
                return ProbeResult(code, responseHeaders, bytes, current)
            } catch (e: CancelledException) {
                throw e
            } catch (e: java.net.SocketTimeoutException) {
                return ProbeResult(0, emptyMap(), ByteArray(0), current, "连接超时")
            } catch (e: IOException) {
                if (cancel?.isCancelled == true) throw CancelledException()
                return ProbeResult(0, emptyMap(), ByteArray(0), current, e.message?.takeIf { it.isNotBlank() } ?: "网络错误")
            } finally {
                runCatching { connection?.disconnect() }
            }
        }
    }

    class StreamHandle(
        val connection: HttpURLConnection,
        val input: InputStream,
        val status: Int,
        val finalUrl: String,
        val contentLength: Long,
        val contentType: String,
    ) {
        fun close() {
            runCatching { input.close() }
            runCatching { connection.disconnect() }
        }
    }

    fun openStream(
        url: String,
        headers: Map<String, String> = emptyMap(),
        connectTimeoutMs: Int = 15000,
        readTimeoutMs: Int = 60000,
        cancel: CancelFlag? = null,
    ): StreamHandle {
        var current = url
        var redirects = 0
        while (true) {
            cancel?.throwIfCancelled()
            val connection = URL(current).openConnection() as HttpURLConnection
            connection.requestMethod = "GET"
            connection.instanceFollowRedirects = false
            connection.connectTimeout = connectTimeoutMs
            connection.readTimeout = readTimeoutMs
            connection.useCaches = false
            normalizeHeaders(headers).forEach { (key, value) -> connection.setRequestProperty(key, value) }
            cancel?.bind { runCatching { connection.disconnect() } }
            val code: Int
            try {
                code = connection.responseCode
            } catch (e: IOException) {
                runCatching { connection.disconnect() }
                if (cancel?.isCancelled == true) throw CancelledException()
                throw IOException(e.message ?: "网络错误")
            }
            if (code in 301..303 || code in 307..308) {
                val location = connection.getHeaderField("Location")
                if (!location.isNullOrBlank() && redirects < 6) {
                    current = URL(URL(current), location).toString()
                    redirects += 1
                    runCatching { connection.disconnect() }
                    continue
                }
            }
            if (code !in 200..299) {
                runCatching { connection.disconnect() }
                throw IOException("HTTP $code")
            }
            val input = connection.inputStream
            val length = connection.getHeaderField("Content-Length")?.toLongOrNull() ?: -1L
            val contentType = connection.getHeaderField("Content-Type")?.lowercase() ?: ""
            return StreamHandle(connection, input, code, current, length, contentType)
        }
    }

    fun downloadToFile(
        url: String,
        dest: File,
        headers: Map<String, String> = emptyMap(),
        connectTimeoutMs: Int = 15000,
        readTimeoutMs: Int = 60000,
        cancel: CancelFlag? = null,
        onProgress: ((received: Long, total: Long) -> Unit)? = null,
        renameAtomically: Boolean = true,
    ): Long {
        dest.parentFile?.mkdirs()
        val part = if (renameAtomically) File(dest.parentFile, dest.name + ".part") else dest
        val handle = openStream(url, headers, connectTimeoutMs, readTimeoutMs, cancel)
        try {
            var received = 0L
            val total = handle.contentLength
            FileOutputStream(part).use { output ->
                val buffer = ByteArray(64 * 1024)
                var lastNotify = 0L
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
                    received += read
                    val now = System.currentTimeMillis()
                    if (onProgress != null && (now - lastNotify > 150 || (total > 0 && received >= total))) {
                        lastNotify = now
                        onProgress(received, total)
                    }
                }
                output.flush()
            }
            if (renameAtomically) {
                if (dest.exists()) dest.delete()
                if (!part.renameTo(dest)) {
                    part.copyTo(dest, overwrite = true)
                    part.delete()
                }
            }
            return received
        } catch (e: CancelledException) {
            part.delete()
            throw e
        } catch (e: IOException) {
            if (cancel?.isCancelled == true) {
                part.delete()
                throw CancelledException()
            }
            part.delete()
            throw e
        } finally {
            handle.close()
            cancel?.unbind()
        }
    }

    fun httpErrorMessage(response: HttpResponse): String {
        val json = response.json()
        if (json != null) {
            val error = json.optJSONObject("error")
            val message = error?.optString("message")?.trim().orEmpty()
            if (message.isNotEmpty()) return message
            val plain = json.optString("message").trim()
            if (plain.isNotEmpty()) return plain
        }
        if (!response.error.isNullOrBlank()) return response.error
        return "HTTP ${response.code}"
    }
}
