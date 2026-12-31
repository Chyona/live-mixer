package com.yihuijian.mobile.core.data.net

import android.util.Log
import com.yihuijian.mobile.core.data.Api
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject
import java.util.Locale
import kotlin.random.Random

data class AsrWord(val text: String, val startMs: Int, val endMs: Int)

data class Utterance(
    val text: String,
    val startMs: Int,
    val endMs: Int,
    val words: List<AsrWord> = emptyList(),
    val speaker: String = "",
    val confidence: Double = -1.0,
)

data class Transcript(
    val text: String,
    val utterances: List<Utterance>,
) {
    val durationMs: Int get() = utterances.lastOrNull()?.endMs ?: 0

    companion object {
        fun fromVerboseJson(payload: JSONObject): Transcript {
            val text = payload.optString("text").trim()
            val utterances = ArrayList<Utterance>()
            val segments = payload.optJSONArray("segments") ?: JSONArray()
            for (index in 0 until segments.length()) {
                val segment = segments.optJSONObject(index) ?: continue
                val segText = segment.optString("text").trim()
                val startMs = Math.round(segment.optDouble("start", 0.0) * 1000.0).toInt()
                val endMs = Math.round(segment.optDouble("end", 0.0) * 1000.0).toInt()
                if (segText.isEmpty() || endMs <= startMs) continue
                val words = ArrayList<AsrWord>()
                val rawWords = segment.optJSONArray("words") ?: JSONArray()
                for (w in 0 until rawWords.length()) {
                    val word = rawWords.optJSONObject(w) ?: continue
                    val wordText = word.optString("word").ifEmpty { word.optString("text") }
                    if (wordText.isEmpty()) continue
                    val wordStart = Math.round(word.optDouble("start", 0.0) * 1000.0).toInt()
                    val wordEnd = Math.round(word.optDouble("end", 0.0) * 1000.0).toInt()
                    if (wordStart < 0 || wordEnd <= wordStart) continue
                    words.add(AsrWord(wordText, wordStart, wordEnd))
                }
                utterances.add(
                    Utterance(
                        text = segText,
                        startMs = startMs,
                        endMs = endMs,
                        words = words,
                    ),
                )
            }
            if (utterances.isEmpty() && text.isNotEmpty()) {
                val durationMs = Math.round(payload.optDouble("duration", 0.0) * 1000.0).toInt()
                utterances.add(Utterance(text = text, startMs = 0, endMs = maxOf(durationMs, 0)))
            }
            return Transcript(text, utterances)
        }
    }
}

data class LlmSelection(
    val indices: List<Int>,
    val title: String,
    val description: String,
    val topics: List<String>,
)

open class LlmException(message: String) : Exception(message)

class LlmParseException(message: String) : LlmException(message)

object GatewayClient {
    private const val ASR_MODEL = "volc.seedasr.auc"
    private const val ASR_SUBMIT_TIMEOUT_MS = 6 * 60 * 1000
    private const val ASR_POLL_TIMEOUT_MS = 60 * 1000
    private const val ASR_MAX_WAIT_MS = 60 * 60 * 1000

    // 选片请求默认不传 max_tokens，让模型/网关使用自身的默认输出上限；
    // 若上游仍以 finish_reason=length 截断（例如思考模型思考过长），
    // 再用这个显式上限兜底重试一次，避免完全无界地重试与生成。
    private const val SELECTION_FALLBACK_MAX_TOKENS = 16000
    private const val MAX_SELECTION_ATTEMPTS = 3
    private const val SELECTION_TRUNCATION_ERROR =
        "模型输出达到长度上限（finishReason=length），未生成完整选片结果，请换用其他模型或减少选片段数后重试。"
    private const val SELECTION_TRUNCATION_RETRY_STATUS = "模型思考内容过长，正在扩大输出上限重试…"

    private data class ChatCompletionSnapshot(
        val content: String,
        val reasoning: String,
        val finishReason: String,
        val promptTokens: Int,
        val completionTokens: Int,
        val totalTokens: Int,
    )

    private const val OUTPUT_FORMAT =
        "## 输出格式\n" +
            "- 仅输出一个 JSON 对象，不要输出任何额外文字、注释或角色标记。\n" +
            "- 字段：\n" +
            "  - indices：选中的句段索引（整数数组），按原顺序递增。索引必须来自 视频ASR 列表的行号（从 0 开始）。\n" +
            "  - title：短视频标题，2～12 个汉字。\n" +
            "  - description：短视频内容介绍，128 个字以内，概括成片核心观点。\n" +
            "  - topics：短视频话题字符串数组，共 2～6 个；每个话题 2～12 个汉字，不要带 # 号。\n" +
            "- 标题、介绍与话题须依据选中句段撰写，不得编造 ASR 未出现的事实。\n" +
            "- 示例：{\"indices\":[2,5,9,13],\"title\":\"利率上行的真相\",\"description\":\"用公开数据拆解本轮加息如何影响资产价格与配置思路。\",\"topics\":[\"宏观经济\",\"利率周期\",\"资产配置\"]}"

    private fun baseUrl(base: String): String = base.trim().trimEnd('/')

    private fun errorMessage(response: HttpResponse): String = Http.httpErrorMessage(response)

    /** 返回 null 表示密钥有效，否则返回可读错误。 */
    suspend fun verifyKey(key: String, baseUrl: String = Api.ADDRESS): String? {
        val response = withContext(Dispatchers.IO) {
            Http.getJson(
                url = baseUrl(baseUrl) + "/models",
                bearer = key,
                connectTimeoutMs = 8000,
                readTimeoutMs = 8000,
                maxBytes = 1024 * 1024,
            )
        }
        return when {
            response.code == 200 -> null
            response.code == 401 || response.code == 403 -> "API 密钥无效，请检查后重试"
            response.code == 0 -> "连接失败：${response.error ?: "网络错误"}"
            else -> "连接失败（HTTP ${response.code}），请检查网络或 API 地址"
        }
    }

    suspend fun asrSubmit(audioUrl: String, key: String, baseUrl: String = Api.ADDRESS, cancel: CancelFlag? = null): String {
        val url = baseUrl(baseUrl) + "/audio/transcriptions/tasks"
        val response = withContext(Dispatchers.IO) { Http.postMultipart(
            url = url,
            fields = listOf(
                "file_url" to audioUrl,
                "model" to ASR_MODEL,
                "language" to "zh",
                "response_format" to "verbose_json",
                "timestamp_granularities[]" to "word",
            ),
            file = null,
            bearer = key,
            connectTimeoutMs = 15000,
            readTimeoutMs = ASR_SUBMIT_TIMEOUT_MS,
            cancel = cancel,
        ) }
        if (!response.ok) {
            throw LlmException("ASR 识别失败：${errorMessage(response)}")
        }
        val json = response.json() ?: throw LlmException("ASR 识别失败：返回格式异常")
        if (json.has("error")) {
            throw LlmException("ASR 识别失败：${errorMessage(response)}")
        }
        val taskId = json.optString("task_id").trim().ifEmpty { json.optString("id").trim() }
        if (taskId.isEmpty()) {
            throw LlmException("ASR 识别失败：异步识别接口未返回任务 ID")
        }
        return taskId
    }

    suspend fun asrPoll(
        taskId: String,
        key: String,
        baseUrl: String = Api.ADDRESS,
        cancel: CancelFlag? = null,
        onWait: (String) -> Unit = {},
    ): Transcript {
        val pollUrl = baseUrl(baseUrl) + "/audio/transcriptions/tasks/$taskId"
        val startedAt = System.currentTimeMillis()
        var failures = 0
        var delayMs = 3000 + Random.nextInt(0, 1001)
        while (true) {
            cancel?.throwIfCancelled()
            val elapsed = System.currentTimeMillis() - startedAt
            if (elapsed >= ASR_MAX_WAIT_MS) {
                throw LlmException("ASR 识别失败：异步识别任务等待超时（60 分钟，任务 $taskId）")
            }
            delay(delayMs.toLong())
            cancel?.throwIfCancelled()
            val waited = ((System.currentTimeMillis() - startedAt) / 1000).toInt()
            onWait("ASR 识别中 · 已等待 ${waited} 秒")
            val response = withContext(Dispatchers.IO) {
                Http.getJson(
                    url = pollUrl,
                    bearer = key,
                    connectTimeoutMs = 15000,
                    readTimeoutMs = ASR_POLL_TIMEOUT_MS,
                    cancel = cancel,
                )
            }
            cancel?.throwIfCancelled()
            if (response.code == 0 || response.code == 429 || response.code >= 500) {
                failures += 1
                val shift = minOf(maxOf(0, failures - 1), 4)
                delayMs = minOf(20000, 3000 shl shift)
                continue
            }
            if (!response.ok) {
                throw LlmException("ASR 识别失败：${errorMessage(response)}")
            }
            val json = response.json() ?: run {
                failures += 1
                delayMs = minOf(20000, 3000 shl minOf(maxOf(0, failures - 1), 4))
                null
            } ?: continue
            failures = 0
            delayMs = 3000 + Random.nextInt(0, 1001)
            val status = json.optString("status").trim().lowercase()
            if (status == "failed" || status == "expired" || status == "cancelled" || status == "canceled") {
                val message = errorMessage(response)
                throw LlmException(
                    "ASR 识别失败（taskId=$taskId, status=$status）：${message.ifEmpty { "识别任务失败。" }}",
                )
            }
            if (json.has("segments") || json.has("text")) {
                return Transcript.fromVerboseJson(json)
            }
            if (status == "succeeded") {
                throw LlmException("ASR 返回格式异常")
            }
        }
    }

    /**
     * 调用 chat/completions 选片。
     * 429/5xx 最多 3 次（等待 2s、5s），网络错误最多 2 次（等待 2s）。
     */
    suspend fun selectProject(
        key: String,
        modelId: String,
        systemPrompt: String,
        segments: List<Utterance>,
        strictJson: Boolean = false,
        baseUrl: String = Api.ADDRESS,
        cancel: CancelFlag? = null,
        onStatus: (String) -> Unit = {},
    ): LlmSelection {
        val url = baseUrl(baseUrl) + "/chat/completions"
        val messages = JSONArray()
        if (systemPrompt.isNotBlank()) {
            messages.put(JSONObject().put("role", "system").put("content", systemPrompt))
        }
        messages.put(
            JSONObject().put("role", "user").put("content", buildUserPrompt(segments, strictJson)),
        )

        var lastError = ""
        // 0 表示不传 max_tokens（使用上游默认上限）；>0 为截断兜底时的显式上限。
        var explicitMaxTokens = 0
        var truncationFallbackUsed = false
        for (attempt in 0 until MAX_SELECTION_ATTEMPTS) {
            cancel?.throwIfCancelled()
            val payload = JSONObject()
                .put("model", modelId)
                .put("messages", messages)
                .put("temperature", 0.2)
                .put("stream", false)
            if (explicitMaxTokens > 0) {
                payload.put("max_tokens", explicitMaxTokens)
            }
            val response = withContext(Dispatchers.IO) {
                Http.postJson(
                    url = url,
                    json = payload,
                    bearer = key,
                    connectTimeoutMs = 15000,
                    readTimeoutMs = 5 * 60 * 1000,
                    cancel = cancel,
                    maxBytes = 4 * 1024 * 1024,
                )
            }
            if (response.ok) {
                val snapshot = parseChatCompletion(response.text())
                val bodyBytes = response.body.size
                val truncated = snapshot.finishReason.equals("length", ignoreCase = true)
                val content = snapshot.content.trim()
                val maxTokensLabel = if (explicitMaxTokens > 0) explicitMaxTokens.toString() else "default"
                if (content.isEmpty()) {
                    logSelectionDiagnostics(
                        "empty content", modelId, attempt, response.code, snapshot,
                        "maxTokens=$maxTokensLabel bodyBytes=$bodyBytes",
                    )
                    if (truncated && !truncationFallbackUsed && attempt + 1 < MAX_SELECTION_ATTEMPTS) {
                        truncationFallbackUsed = true
                        explicitMaxTokens = SELECTION_FALLBACK_MAX_TOKENS
                        onStatus(SELECTION_TRUNCATION_RETRY_STATUS)
                        logSelectionDiagnostics(
                            "selection truncated", modelId, attempt, response.code, snapshot,
                            "maxTokens=$maxTokensLabel bodyBytes=$bodyBytes; retrying with maxTokens=$SELECTION_FALLBACK_MAX_TOKENS",
                        )
                        continue
                    }
                    throw LlmException(
                        if (truncated) SELECTION_TRUNCATION_ERROR else "LLM 未返回最终选片结果。",
                    )
                }
                try {
                    return parseSelection(content)
                } catch (parseError: LlmParseException) {
                    logSelectionDiagnostics(
                        "unparsable response", modelId, attempt, response.code, snapshot,
                        "maxTokens=$maxTokensLabel bodyBytes=$bodyBytes parseError=${parseError.message.orEmpty().take(160)}",
                    )
                    if (truncated && !truncationFallbackUsed && attempt + 1 < MAX_SELECTION_ATTEMPTS) {
                        truncationFallbackUsed = true
                        explicitMaxTokens = SELECTION_FALLBACK_MAX_TOKENS
                        onStatus(SELECTION_TRUNCATION_RETRY_STATUS)
                        logSelectionDiagnostics(
                            "selection truncated", modelId, attempt, response.code, snapshot,
                            "maxTokens=$maxTokensLabel bodyBytes=$bodyBytes; retrying with maxTokens=$SELECTION_FALLBACK_MAX_TOKENS",
                        )
                        continue
                    }
                    if (truncated) {
                        throw LlmException(SELECTION_TRUNCATION_ERROR)
                    }
                    throw parseError
                }
            }
            lastError = "LLM 请求失败：${errorMessage(response)}"
            val overloaded = response.code == 429 || response.code in 500..599
            val network = response.code == 0
            if (overloaded || network) {
                val allowed = if (network && !overloaded) 2 else 3
                if (attempt + 1 < allowed) {
                    val waitSeconds = if (overloaded) (if (attempt == 0) 2 else 5) else 2
                    onStatus(
                        when {
                            response.code == 429 -> "模型服务繁忙，$waitSeconds 秒后重试…"
                            overloaded -> "模型服务暂时不可用，$waitSeconds 秒后重试…"
                            else -> "请求未完成，$waitSeconds 秒后重试…"
                        },
                    )
                    delay(waitSeconds * 1000L)
                    continue
                }
            }
            throw LlmException(lastError)
        }
        throw LlmException(lastError.ifEmpty { "LLM 请求失败。" })
    }

    private fun logSelectionDiagnostics(
        kind: String,
        modelId: String,
        attempt: Int,
        code: Int,
        snapshot: ChatCompletionSnapshot,
        extra: String = "",
    ) {
        val finishReason = snapshot.finishReason.ifEmpty { "-" }
        var message = "[LiveMix][LLM] selection $kind: model=$modelId attempt=${attempt + 1}/$MAX_SELECTION_ATTEMPTS"
        message += " http=$code finishReason=$finishReason"
        message += " contentChars=${snapshot.content.length} reasoningChars=${snapshot.reasoning.length}"
        message += " promptTokens=${snapshot.promptTokens} completionTokens=${snapshot.completionTokens} totalTokens=${snapshot.totalTokens}"
        if (extra.isNotEmpty()) message += " $extra"
        Log.w("LiveMixLlm", message)
    }

    private fun reasoningText(obj: JSONObject): String {
        val primary = contentText(obj.opt("reasoning_content"))
        return primary.ifEmpty { contentText(obj.opt("reasoning")) }
    }

    private fun parseChatCompletion(body: String): ChatCompletionSnapshot {
        var content = ""
        var reasoning = ""
        var finishReason = ""
        var promptTokens = 0
        var completionTokens = 0
        var totalTokens = 0
        val json = runCatching { JSONObject(body) }.getOrNull()
        if (json != null) {
            val choice = json.optJSONArray("choices")?.optJSONObject(0)
            if (choice != null) {
                val rawFinish = choice.opt("finish_reason")
                finishReason = if (rawFinish is String) rawFinish.trim() else ""
                val message = choice.optJSONObject("message")
                if (message != null) {
                    content = contentText(message.opt("content"))
                    reasoning = reasoningText(message)
                }
                if (content.isEmpty()) {
                    val delta = choice.optJSONObject("delta")
                    if (delta != null) {
                        content = contentText(delta.opt("content"))
                        if (reasoning.isEmpty()) reasoning = reasoningText(delta)
                    }
                }
            }
            val usage = json.optJSONObject("usage")
            if (usage != null) {
                promptTokens = usage.optInt("prompt_tokens")
                completionTokens = usage.optInt("completion_tokens")
                totalTokens = usage.optInt("total_tokens")
            }
        }
        if (content.trim().isEmpty()) {
            val sse = parseChatSse(body)
            if (sse.content.isNotEmpty() || sse.finishReason.isNotEmpty()) {
                content = sse.content
                if (reasoning.isEmpty()) reasoning = sse.reasoning
                if (sse.finishReason.isNotEmpty()) finishReason = sse.finishReason
                if (totalTokens == 0) {
                    promptTokens = sse.promptTokens
                    completionTokens = sse.completionTokens
                    totalTokens = sse.totalTokens
                }
            }
        }
        return ChatCompletionSnapshot(
            content = content.trim(),
            reasoning = reasoning,
            finishReason = finishReason,
            promptTokens = promptTokens,
            completionTokens = completionTokens,
            totalTokens = totalTokens,
        )
    }

    private fun parseChatSse(body: String): ChatCompletionSnapshot {
        val content = StringBuilder()
        val reasoning = StringBuilder()
        var finishReason = ""
        var promptTokens = 0
        var completionTokens = 0
        var totalTokens = 0
        body.lineSequence().forEach { rawLine ->
            val line = rawLine.trim()
            if (!line.startsWith("data:")) return@forEach
            val data = line.removePrefix("data:").trim()
            if (data.isEmpty() || data == "[DONE]") return@forEach
            val obj = runCatching { JSONObject(data) }.getOrNull() ?: return@forEach
            val choice = obj.optJSONArray("choices")?.optJSONObject(0)
            if (choice != null) {
                val rawFinish = choice.opt("finish_reason")
                if (rawFinish is String && rawFinish.isNotBlank()) finishReason = rawFinish.trim()
                val delta = choice.optJSONObject("delta")
                if (delta != null) {
                    content.append(contentText(delta.opt("content")))
                    reasoning.append(reasoningText(delta))
                }
                val message = choice.optJSONObject("message")
                if (message != null) {
                    content.append(contentText(message.opt("content")))
                    reasoning.append(reasoningText(message))
                }
            }
            val usage = obj.optJSONObject("usage")
            if (usage != null) {
                promptTokens = usage.optInt("prompt_tokens")
                completionTokens = usage.optInt("completion_tokens")
                totalTokens = usage.optInt("total_tokens")
            }
        }
        return ChatCompletionSnapshot(
            content = content.toString(),
            reasoning = reasoning.toString(),
            finishReason = finishReason,
            promptTokens = promptTokens,
            completionTokens = completionTokens,
            totalTokens = totalTokens,
        )
    }

    private fun contentText(value: Any?): String {
        if (value is String) return value
        if (value is JSONArray) {
            val builder = StringBuilder()
            for (i in 0 until value.length()) {
                val part = value.optJSONObject(i)
                if (part != null) {
                    val text = part.optString("text")
                    if (text.isNotEmpty()) builder.append(text)
                }
            }
            return builder.toString()
        }
        if (value is JSONObject) {
            return value.optString("text")
        }
        return ""
    }

    private fun buildUserPrompt(segments: List<Utterance>, strictJson: Boolean): String {
        val builder = StringBuilder()
        if (strictJson) {
            builder.append("上一次输出不是合法 JSON。本次必须只输出一个 JSON 对象，不要使用 Markdown 代码块，不要输出任何解释。\n\n")
        }
        builder.append("## 视频ASR\n")
        segments.forEachIndexed { index, utterance ->
            val start = String.format(Locale.US, "%.2f", utterance.startMs / 1000.0)
            val end = String.format(Locale.US, "%.2f", utterance.endMs / 1000.0)
            builder.append("[$index] ($start - $end) ${utterance.text.trim()}\n")
        }
        builder.append("\n")
        builder.append(OUTPUT_FORMAT)
        return builder.toString()
    }

    private fun stripMarkdownFence(content: String): String {
        var text = content.trim()
        if (!text.startsWith("```")) return text
        text = text.substring(3)
        if (text.lowercase(Locale.ROOT).startsWith("json")) text = text.substring(4)
        val end = text.lastIndexOf("```")
        if (end >= 0) text = text.substring(0, end)
        return text.trim()
    }

    private fun extractBalanced(text: String, open: Char, close: Char): String {
        val start = text.indexOf(open)
        if (start < 0) return ""
        var depth = 0
        var inString = false
        var escape = false
        for (index in start until text.length) {
            val ch = text[index]
            if (inString) {
                if (escape) {
                    escape = false
                } else if (ch == '\\') {
                    escape = true
                } else if (ch == '"') {
                    inString = false
                }
                continue
            }
            when (ch) {
                '"' -> inString = true
                open -> depth += 1
                close -> {
                    depth -= 1
                    if (depth == 0) return text.substring(start, index + 1)
                }
            }
        }
        return ""
    }

    private fun parseIntArray(array: JSONArray?): List<Int> {
        if (array == null) return emptyList()
        val result = ArrayList<Int>()
        for (i in 0 until array.length()) {
            val value = array.opt(i)
            when (value) {
                is Number -> result.add(value.toInt())
                is String -> value.trim().toIntOrNull()?.let { result.add(it) }
            }
        }
        return result
    }

    private fun parseStringArray(array: JSONArray?): List<String> {
        if (array == null) return emptyList()
        val result = ArrayList<String>()
        for (i in 0 until array.length()) {
            val value = array.opt(i)
            if (value is String && value.trim().isNotEmpty()) result.add(value.trim())
        }
        return result
    }

    private fun tryParseObject(content: String): LlmSelection? {
        val obj = runCatching { JSONObject(content) }.getOrNull() ?: return null
        val hasIndices = obj.has("indices")
        val hasIndexes = obj.has("indexes")
        if (!hasIndices && !hasIndexes) return null
        return LlmSelection(
            indices = parseIntArray(obj.optJSONArray(if (hasIndices) "indices" else "indexes")),
            title = obj.optString("title").trim(),
            description = obj.optString("description").trim(),
            topics = parseStringArray(obj.optJSONArray("topics")),
        )
    }

    fun parseSelection(rawContent: String): LlmSelection {
        val content = stripMarkdownFence(rawContent)
        if (content.isEmpty()) throw LlmParseException("LLM 返回内容为空。")
        tryParseObject(content)?.let { return it }
        val objectText = extractBalanced(content, '{', '}')
        if (objectText.isNotEmpty() && objectText != content) {
            tryParseObject(objectText)?.let { return it }
        }
        val arrayText = extractBalanced(content, '[', ']')
        if (arrayText.isNotEmpty()) {
            val array = runCatching { JSONArray(arrayText) }.getOrNull()
            if (array != null) {
                return LlmSelection(parseIntArray(array), "", "", emptyList())
            }
        }
        throw LlmParseException("无法解析 LLM 返回的选片 JSON：${content.take(256)}")
    }
}
