import Foundation
import CoreFoundation

struct AsrWord {
    let text: String
    let startMs: Int
    let endMs: Int
}

struct Utterance {
    let text: String
    let startMs: Int
    let endMs: Int
    let words: [AsrWord]
}

struct Transcript {
    let text: String
    let utterances: [Utterance]

    var durationMs: Int { utterances.last?.endMs ?? 0 }

    static func fromVerboseJson(_ json: [String: Any]) -> Transcript {
        let text = (json["text"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
        var utterances: [Utterance] = []
        let segments = json["segments"] as? [[String: Any]] ?? []
        for segment in segments {
            let segText = (segment["text"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
            let startMs = Int((numberValue(segment["start"]) * 1000.0).rounded())
            let endMs = Int((numberValue(segment["end"]) * 1000.0).rounded())
            if segText.isEmpty || endMs <= startMs { continue }
            var words: [AsrWord] = []
            if let rawWords = segment["words"] as? [[String: Any]] {
                for word in rawWords {
                    var wordText = word["word"] as? String ?? ""
                    if wordText.isEmpty { wordText = word["text"] as? String ?? "" }
                    if wordText.isEmpty { continue }
                    let wordStart = Int((numberValue(word["start"]) * 1000.0).rounded())
                    let wordEnd = Int((numberValue(word["end"]) * 1000.0).rounded())
                    if wordStart < 0 || wordEnd <= wordStart { continue }
                    words.append(AsrWord(text: wordText, startMs: wordStart, endMs: wordEnd))
                }
            }
            utterances.append(Utterance(text: segText, startMs: startMs, endMs: endMs, words: words))
        }
        if utterances.isEmpty && !text.isEmpty {
            let durationMs = Int((numberValue(json["duration"]) * 1000.0).rounded())
            utterances.append(Utterance(text: text, startMs: 0, endMs: max(durationMs, 0), words: []))
        }
        return Transcript(text: text, utterances: utterances)
    }

    static func numberValue(_ value: Any?) -> Double {
        if let doubleValue = value as? Double { return doubleValue }
        if let intValue = value as? Int { return Double(intValue) }
        if let number = value as? NSNumber { return number.doubleValue }
        if let string = value as? String { return Double(string) ?? 0 }
        return 0
    }
}

struct LlmSelection {
    let indices: [Int]
    let title: String
    let description: String
    let topics: [String]
}

class LlmError: LMError {}

final class LlmParseError: LlmError {}

enum GatewayClient {
    private static let asrModel = "volc.seedasr.auc"
    private static let asrSubmitTimeout: TimeInterval = 6 * 60
    private static let asrPollTimeout: TimeInterval = 60
    private static let asrMaxWait: TimeInterval = 60 * 60

    private static let outputFormat = """
    ## 输出格式
    - 仅输出一个 JSON 对象，不要输出任何额外文字、注释或角色标记。
    - 字段：
      - indices：选中的句段索引（整数数组），按原顺序递增。索引必须来自 视频ASR 列表的行号（从 0 开始）。
      - title：短视频标题，2～12 个汉字。
      - description：短视频内容介绍，128 个字以内，概括成片核心观点。
      - topics：短视频话题字符串数组，共 2～6 个；每个话题 2～12 个汉字，不要带 # 号。
    - 标题、介绍与话题须依据选中句段撰写，不得编造 ASR 未出现的事实。
    - 示例：{"indices":[2,5,9,13],"title":"利率上行的真相","description":"用公开数据拆解本轮加息如何影响资产价格与配置思路。","topics":["宏观经济","利率周期","资产配置"]}
    """

    private static func baseURL(_ base: String) -> String {
        var value = base.trimmingCharacters(in: .whitespacesAndNewlines)
        while value.hasSuffix("/") { value.removeLast() }
        return value
    }

    static func verifyKey(_ key: String, base: String = LMAppInfo.apiAddress) async -> String? {
        let response = await HTTP.getJson(url: baseURL(base) + "/models", bearer: key, timeout: 8)
        switch response.status {
        case 200:
            return response.error == nil ? nil : "连接失败：\(response.error ?? "网络错误")"
        case 401, 403:
            return "API 密钥无效，请检查后重试"
        case 0:
            return "连接失败：\(response.error ?? "网络错误")"
        default:
            return "连接失败（HTTP \(response.status)），请检查网络或 API 地址"
        }
    }

    static func asrSubmit(audioUrl: String, key: String, base: String = LMAppInfo.apiAddress) async throws -> String {
        let url = baseURL(base) + "/audio/transcriptions/tasks"
        let response = await HTTP.postMultipart(
            url: url,
            fields: [
                ("file_url", audioUrl),
                ("model", asrModel),
                ("language", "zh"),
                ("response_format", "verbose_json"),
                ("timestamp_granularities[]", "word")
            ],
            file: nil,
            bearer: key,
            timeout: asrSubmitTimeout
        )
        if !response.ok {
            throw LlmError("ASR 识别失败：\(HTTP.errorMessage(response))")
        }
        guard let json = response.jsonObject() else {
            throw LlmError("ASR 识别失败：返回格式异常")
        }
        if json["error"] != nil {
            throw LlmError("ASR 识别失败：\(HTTP.errorMessage(response))")
        }
        var taskId = (json["task_id"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
        if taskId.isEmpty {
            taskId = (json["id"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
        }
        if taskId.isEmpty {
            throw LlmError("ASR 识别失败：异步识别接口未返回任务 ID")
        }
        return taskId
    }

    static func asrPoll(
        taskId: String,
        key: String,
        base: String = LMAppInfo.apiAddress,
        onWait: @escaping (String) -> Void
    ) async throws -> Transcript {
        let pollUrl = baseURL(base) + "/audio/transcriptions/tasks/\(taskId)"
        let startedAt = Date()
        var failures = 0
        var delayMs = 3000 + Int.random(in: 0...1000)
        while true {
            if Task.isCancelled { throw CancellationError() }
            let elapsed = Date().timeIntervalSince(startedAt)
            if elapsed >= asrMaxWait {
                throw LlmError("ASR 识别失败：异步识别任务等待超时（60 分钟，任务 \(taskId)）")
            }
            try await Task.sleep(nanoseconds: UInt64(delayMs) * 1_000_000)
            if Task.isCancelled { throw CancellationError() }
            let waited = Int(Date().timeIntervalSince(startedAt))
            onWait("ASR 识别中 · 已等待 \(waited) 秒")
            let response = await HTTP.getJson(url: pollUrl, bearer: key, timeout: asrPollTimeout)
            if Task.isCancelled { throw CancellationError() }
            if response.status == 0 || response.status == 429 || response.status >= 500 {
                failures += 1
                let shift = min(max(0, failures - 1), 4)
                delayMs = min(20000, 3000 << shift)
                continue
            }
            if !response.ok {
                throw LlmError("ASR 识别失败：\(HTTP.errorMessage(response))")
            }
            guard let json = response.jsonObject() else {
                failures += 1
                let shift = min(max(0, failures - 1), 4)
                delayMs = min(20000, 3000 << shift)
                continue
            }
            failures = 0
            delayMs = 3000 + Int.random(in: 0...1000)
            let status = ((json["status"] as? String) ?? "").trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
            if status == "failed" || status == "expired" || status == "cancelled" || status == "canceled" {
                let message = HTTP.errorMessage(response)
                throw LlmError("ASR 识别失败（taskId=\(taskId), status=\(status)）：\(message.isEmpty ? "识别任务失败。" : message)")
            }
            if json["segments"] != nil || json["text"] != nil {
                return Transcript.fromVerboseJson(json)
            }
            if status == "succeeded" {
                throw LlmError("ASR 返回格式异常")
            }
        }
    }

    // 选片请求默认不传 max_tokens，让模型/网关使用自身的默认输出上限；
    // 若上游仍以 finish_reason=length 截断（例如思考模型思考过长），
    // 再用这个显式上限兜底重试一次，避免完全无界地重试与生成。
    private static let selectionFallbackMaxTokens = 16000
    private static let maxSelectionAttempts = 3

    static let selectionTruncationError = "模型输出达到长度上限（finishReason=length），未生成完整选片结果，请换用其他模型或减少选片段数后重试。"
    static let selectionTruncationRetryStatus = "模型思考内容过长，正在扩大输出上限重试…"

    struct ChatCompletionSnapshot {
        let content: String
        let reasoning: String
        let finishReason: String
        let promptTokens: Int
        let completionTokens: Int
        let totalTokens: Int
    }

    static func selectProject(
        key: String,
        modelId: String,
        systemPrompt: String,
        segments: [Utterance],
        strictJson: Bool = false,
        base: String = LMAppInfo.apiAddress,
        onStatus: @escaping (String) -> Void = { _ in }
    ) async throws -> LlmSelection {
        let url = baseURL(base) + "/chat/completions"
        var messages: [[String: Any]] = []
        if !systemPrompt.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
            messages.append(["role": "system", "content": systemPrompt])
        }
        messages.append(["role": "user", "content": buildUserPrompt(segments: segments, strictJson: strictJson)])
        var lastError = ""
        // 0 表示不传 max_tokens（使用上游默认上限）；>0 为截断兜底时的显式上限。
        var explicitMaxTokens = 0
        var truncationFallbackUsed = false
        for attempt in 0..<maxSelectionAttempts {
            if Task.isCancelled { throw CancellationError() }
            var payload: [String: Any] = [
                "model": modelId,
                "messages": messages,
                "temperature": 0.2,
                "stream": false
            ]
            if explicitMaxTokens > 0 {
                payload["max_tokens"] = explicitMaxTokens
            }
            let response = await HTTP.postJson(url: url, payload: payload, bearer: key, timeout: 5 * 60)
            if response.ok {
                let snapshot = parseChatCompletion(response.text)
                let bodyBytes = response.data.count
                let truncated = snapshot.finishReason.caseInsensitiveCompare("length") == .orderedSame
                let content = snapshot.content.trimmingCharacters(in: .whitespacesAndNewlines)
                let maxTokensLabel = explicitMaxTokens > 0 ? String(explicitMaxTokens) : "default"
                if content.isEmpty {
                    logSelectionDiagnostics(
                        "empty content",
                        modelId: modelId,
                        attempt: attempt,
                        status: response.status,
                        snapshot: snapshot,
                        extra: "maxTokens=\(maxTokensLabel) bodyBytes=\(bodyBytes)"
                    )
                    if truncated && !truncationFallbackUsed && attempt + 1 < maxSelectionAttempts {
                        truncationFallbackUsed = true
                        explicitMaxTokens = selectionFallbackMaxTokens
                        onStatus(selectionTruncationRetryStatus)
                        logSelectionDiagnostics(
                            "selection truncated",
                            modelId: modelId,
                            attempt: attempt,
                            status: response.status,
                            snapshot: snapshot,
                            extra: "maxTokens=\(maxTokensLabel) bodyBytes=\(bodyBytes); retrying with maxTokens=\(selectionFallbackMaxTokens)"
                        )
                        continue
                    }
                    throw LlmError(truncated ? selectionTruncationError : "LLM 未返回最终选片结果。")
                }
                do {
                    return try parseSelection(content)
                } catch let parseError as LlmParseError {
                    logSelectionDiagnostics(
                        "unparsable response",
                        modelId: modelId,
                        attempt: attempt,
                        status: response.status,
                        snapshot: snapshot,
                        extra: "maxTokens=\(maxTokensLabel) bodyBytes=\(bodyBytes) parseError=\(parseError.localizedDescription.prefix(160))"
                    )
                    if truncated && !truncationFallbackUsed && attempt + 1 < maxSelectionAttempts {
                        truncationFallbackUsed = true
                        explicitMaxTokens = selectionFallbackMaxTokens
                        onStatus(selectionTruncationRetryStatus)
                        logSelectionDiagnostics(
                            "selection truncated",
                            modelId: modelId,
                            attempt: attempt,
                            status: response.status,
                            snapshot: snapshot,
                            extra: "maxTokens=\(maxTokensLabel) bodyBytes=\(bodyBytes); retrying with maxTokens=\(selectionFallbackMaxTokens)"
                        )
                        continue
                    }
                    if truncated {
                        throw LlmError(selectionTruncationError)
                    }
                    throw parseError
                }
            }
            lastError = "LLM 请求失败：\(HTTP.errorMessage(response))"
            let overloaded = response.status == 429 || (response.status >= 500 && response.status < 600)
            let network = response.status == 0
            if overloaded || network {
                let allowed = (network && !overloaded) ? 2 : 3
                if attempt + 1 < allowed {
                    let waitSeconds = overloaded ? (attempt == 0 ? 2 : 5) : 2
                    let reason: String
                    if response.status == 429 {
                        reason = "模型服务繁忙"
                    } else if overloaded {
                        reason = "模型服务暂时不可用"
                    } else {
                        reason = "请求未完成"
                    }
                    onStatus("\(reason)，\(waitSeconds) 秒后重试…")
                    try await Task.sleep(nanoseconds: UInt64(waitSeconds) * 1_000_000_000)
                    continue
                }
            }
            throw LlmError(lastError)
        }
        throw LlmError(lastError.isEmpty ? "LLM 请求失败。" : lastError)
    }

    private static func logSelectionDiagnostics(
        _ kind: String,
        modelId: String,
        attempt: Int,
        status: Int,
        snapshot: ChatCompletionSnapshot,
        extra: String = ""
    ) {
        var message = "[LiveMix][LLM] selection \(kind): model=\(modelId) attempt=\(attempt + 1)/\(maxSelectionAttempts)"
        message += " http=\(status) finishReason=\(snapshot.finishReason.isEmpty ? "-" : snapshot.finishReason)"
        message += " contentChars=\(snapshot.content.count) reasoningChars=\(snapshot.reasoning.count)"
        message += " promptTokens=\(snapshot.promptTokens) completionTokens=\(snapshot.completionTokens) totalTokens=\(snapshot.totalTokens)"
        if !extra.isEmpty { message += " \(extra)" }
        NSLog("%@", message)
    }

    private static func intValue(_ value: Any?) -> Int {
        if let intValue = value as? Int { return intValue }
        if let number = value as? NSNumber { return number.intValue }
        if let text = value as? String { return Int(text.trimmingCharacters(in: .whitespacesAndNewlines)) ?? 0 }
        return 0
    }

    private static func reasoningText(_ object: [String: Any]) -> String {
        let primary = contentText(object["reasoning_content"])
        return primary.isEmpty ? contentText(object["reasoning"]) : primary
    }

    static func parseChatCompletion(_ body: String) -> ChatCompletionSnapshot {
        var content = ""
        var reasoning = ""
        var finishReason = ""
        var promptTokens = 0
        var completionTokens = 0
        var totalTokens = 0
        if let data = body.data(using: .utf8),
           let json = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] {
            if let choices = json["choices"] as? [[String: Any]], let first = choices.first {
                finishReason = (first["finish_reason"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
                if let message = first["message"] as? [String: Any] {
                    content = contentText(message["content"])
                    reasoning = reasoningText(message)
                }
                if content.isEmpty, let delta = first["delta"] as? [String: Any] {
                    content = contentText(delta["content"])
                    if reasoning.isEmpty { reasoning = reasoningText(delta) }
                }
            }
            if let usage = json["usage"] as? [String: Any] {
                promptTokens = intValue(usage["prompt_tokens"])
                completionTokens = intValue(usage["completion_tokens"])
                totalTokens = intValue(usage["total_tokens"])
            }
        }
        if content.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
            let sse = parseChatSse(body)
            if !sse.content.isEmpty || !sse.finishReason.isEmpty {
                content = sse.content
                if reasoning.isEmpty { reasoning = sse.reasoning }
                if !sse.finishReason.isEmpty { finishReason = sse.finishReason }
                if totalTokens == 0 {
                    promptTokens = sse.promptTokens
                    completionTokens = sse.completionTokens
                    totalTokens = sse.totalTokens
                }
            }
        }
        return ChatCompletionSnapshot(
            content: content.trimmingCharacters(in: .whitespacesAndNewlines),
            reasoning: reasoning,
            finishReason: finishReason,
            promptTokens: promptTokens,
            completionTokens: completionTokens,
            totalTokens: totalTokens
        )
    }

    private static func parseChatSse(_ body: String) -> ChatCompletionSnapshot {
        var content = ""
        var reasoning = ""
        var finishReason = ""
        var promptTokens = 0
        var completionTokens = 0
        var totalTokens = 0
        for rawLine in body.split(separator: "\n", omittingEmptySubsequences: false) {
            let line = rawLine.trimmingCharacters(in: .whitespacesAndNewlines)
            guard line.hasPrefix("data:") else { continue }
            let data = line.dropFirst(5).trimmingCharacters(in: .whitespacesAndNewlines)
            if data.isEmpty || data == "[DONE]" { continue }
            guard let obj = try? JSONSerialization.jsonObject(with: Data(data.utf8)) as? [String: Any] else { continue }
            if let choices = obj["choices"] as? [[String: Any]], let first = choices.first {
                let reason = (first["finish_reason"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
                if !reason.isEmpty { finishReason = reason }
                if let delta = first["delta"] as? [String: Any] {
                    content += contentText(delta["content"])
                    let piece = reasoningText(delta)
                    if !piece.isEmpty { reasoning += piece }
                }
                if let message = first["message"] as? [String: Any] {
                    content += contentText(message["content"])
                    let piece = reasoningText(message)
                    if !piece.isEmpty { reasoning += piece }
                }
            }
            if let usage = obj["usage"] as? [String: Any] {
                promptTokens = intValue(usage["prompt_tokens"])
                completionTokens = intValue(usage["completion_tokens"])
                totalTokens = intValue(usage["total_tokens"])
            }
        }
        return ChatCompletionSnapshot(
            content: content,
            reasoning: reasoning,
            finishReason: finishReason,
            promptTokens: promptTokens,
            completionTokens: completionTokens,
            totalTokens: totalTokens
        )
    }

    private static func contentText(_ value: Any?) -> String {
        if let text = value as? String { return text }
        if let parts = value as? [[String: Any]] {
            return parts.compactMap { $0["text"] as? String }.joined()
        }
        if let part = value as? [String: Any] {
            return part["text"] as? String ?? ""
        }
        return ""
    }

    private static func buildUserPrompt(segments: [Utterance], strictJson: Bool) -> String {
        var builder = ""
        if strictJson {
            builder += "上一次输出不是合法 JSON。本次必须只输出一个 JSON 对象，不要使用 Markdown 代码块，不要输出任何解释。\n\n"
        }
        builder += "## 视频ASR\n"
        for (index, utterance) in segments.enumerated() {
            let start = String(format: "%.2f", Double(utterance.startMs) / 1000.0)
            let end = String(format: "%.2f", Double(utterance.endMs) / 1000.0)
            let text = utterance.text.trimmingCharacters(in: .whitespacesAndNewlines)
            builder += "[\(index)] (\(start) - \(end)) \(text)\n"
        }
        builder += "\n"
        builder += outputFormat
        return builder
    }

    private static func stripMarkdownFence(_ content: String) -> String {
        var text = content.trimmingCharacters(in: .whitespacesAndNewlines)
        guard text.hasPrefix("```") else { return text }
        text = String(text.dropFirst(3))
        if text.lowercased().hasPrefix("json") {
            text = String(text.dropFirst(4))
        }
        if let range = text.range(of: "```", options: .backwards) {
            text = String(text[..<range.lowerBound])
        }
        return text.trimmingCharacters(in: .whitespacesAndNewlines)
    }

    private static func extractBalanced(_ text: String, open: Character, close: Character) -> String {
        let chars = Array(text)
        guard let start = chars.firstIndex(of: open) else { return "" }
        var depth = 0
        var inString = false
        var escape = false
        var index = start
        while index < chars.count {
            let ch = chars[index]
            if inString {
                if escape {
                    escape = false
                } else if ch == "\\" {
                    escape = true
                } else if ch == "\"" {
                    inString = false
                }
                index += 1
                continue
            }
            if ch == "\"" {
                inString = true
            } else if ch == open {
                depth += 1
            } else if ch == close {
                depth -= 1
                if depth == 0 {
                    return String(chars[start...index])
                }
            }
            index += 1
        }
        return ""
    }

    private static func parseIntArray(_ value: Any?) -> [Int] {
        guard let array = value as? [Any] else { return [] }
        var result: [Int] = []
        for item in array {
            if let number = item as? NSNumber {
                // JSONSerialization 的布尔值与 NSNumber 0/1 桥接后 "is Bool" 都会成立，
                // 必须用 CFTypeID 区分，否则索引 0 / 1 会被误判为布尔值丢弃。
                if CFGetTypeID(number) == CFBooleanGetTypeID() { continue }
                result.append(number.intValue)
            } else if let text = item as? String, let parsed = Int(text.trimmingCharacters(in: .whitespacesAndNewlines)) {
                result.append(parsed)
            }
        }
        return result
    }

    private static func parseStringArray(_ value: Any?) -> [String] {
        guard let array = value as? [Any] else { return [] }
        return array.compactMap { item in
            guard let text = item as? String else { return nil }
            let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
            return trimmed.isEmpty ? nil : trimmed
        }
    }

    private static func tryParseObject(_ content: String) -> LlmSelection? {
        guard let data = content.data(using: .utf8),
              let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            return nil
        }
        let hasIndices = obj["indices"] != nil
        let hasIndexes = obj["indexes"] != nil
        if !hasIndices && !hasIndexes { return nil }
        return LlmSelection(
            indices: parseIntArray(hasIndices ? obj["indices"] : obj["indexes"]),
            title: (obj["title"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines),
            description: (obj["description"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines),
            topics: parseStringArray(obj["topics"])
        )
    }

    static func parseSelection(_ rawContent: String) throws -> LlmSelection {
        let content = stripMarkdownFence(rawContent)
        if content.isEmpty {
            throw LlmParseError("LLM 返回内容为空。")
        }
        if let result = tryParseObject(content) { return result }
        let objectText = extractBalanced(content, open: "{", close: "}")
        if !objectText.isEmpty && objectText != content, let result = tryParseObject(objectText) {
            return result
        }
        let arrayText = extractBalanced(content, open: "[", close: "]")
        if !arrayText.isEmpty,
           let data = arrayText.data(using: .utf8),
           let array = try? JSONSerialization.jsonObject(with: data) as? [Any] {
            return LlmSelection(indices: parseIntArray(array), title: "", description: "", topics: [])
        }
        throw LlmParseError("无法解析 LLM 返回的选片 JSON：\(String(content.prefix(256)))")
    }
}
