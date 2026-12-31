import XCTest
import Network
@testable import LiveMix

final class PipelineLogicTests: XCTestCase {
    func testCaptionerMatchesReferenceTiming() {
        let words: [AsrWord] = [
            AsrWord(text: "大家", startMs: 0, endMs: 200),
            AsrWord(text: "好，", startMs: 200, endMs: 400),
            AsrWord(text: "今天", startMs: 400, endMs: 600),
            AsrWord(text: "聊聊", startMs: 600, endMs: 800),
            AsrWord(text: "直播", startMs: 800, endMs: 1000),
            AsrWord(text: "切片", startMs: 1000, endMs: 1200),
            AsrWord(text: "的", startMs: 1200, endMs: 1300),
            AsrWord(text: "核心", startMs: 1300, endMs: 1600),
            AsrWord(text: "逻辑。", startMs: 1600, endMs: 2000)
        ]
        let utterance = Utterance(
            text: "大家好，今天聊聊直播切片的核心逻辑。",
            startMs: 0,
            endMs: 2000,
            words: words
        )
        let captions = Captioner.splitUtterance(utterance, maxCharsPerCaption: 15)
        XCTAssertEqual(captions.count, 2)
        XCTAssertEqual(captions[0].text, "大家好")
        XCTAssertEqual(captions[0].startMs, 0)
        XCTAssertEqual(captions[0].endMs, 300)
        XCTAssertEqual(captions[1].text, "今天聊聊直播切片的核心逻辑")
        XCTAssertEqual(captions[1].startMs, 400)
        XCTAssertEqual(captions[1].endMs, 1866)
    }

    func testCaptionerBalancedWrapping() {
        let utterance = Utterance(
            text: "这是一个非常非常长的句子用来测试均衡拆分字幕的功能并且不会被截断成乱七八糟的碎片而且英文hello world和数字100%也不能被拆开",
            startMs: 0,
            endMs: 8000,
            words: []
        )
        let texts = Captioner.splitUtterance(utterance, maxCharsPerCaption: 15).map { $0.text }
        XCTAssertEqual(texts, [
            "这是一个非常非常长的句子用来",
            "测试均衡拆分字幕的功能并且",
            "不会被截断成乱七八糟的碎片",
            "而且英文hello",
            "world和数字",
            "100也不能被拆开"
        ])
    }

    func testBuildChunksPrefersSentenceBoundary() {
        let utterances = [
            Utterance(text: "一。", startMs: 0, endMs: 1000, words: []),
            Utterance(text: "二。", startMs: 1000, endMs: 2000, words: []),
            Utterance(text: "三。", startMs: 2000, endMs: 3000, words: []),
            Utterance(text: "四。", startMs: 3000, endMs: 4000, words: [])
        ]
        let chunks = ClipPipeline.buildChunks(utterances, chunkCount: 2)
        XCTAssertEqual(chunks.count, 2)
        XCTAssertEqual(chunks[0].count, 2)
        XCTAssertEqual(chunks[1].count, 2)
        XCTAssertEqual(ClipPipeline.buildChunks(utterances, chunkCount: 1).count, 1)
    }

    func testSanitizers() {
        XCTAssertEqual(ClipPipeline.sanitizeTitle("  一二三四五六七八九十甲乙丙  "), "一二三四五六七八九十甲乙")
        XCTAssertEqual(ClipPipeline.sanitizeTitle("短"), "")
        XCTAssertEqual(ClipPipeline.sanitizeDescription(String(repeating: "字", count: 200)).count, 128)
        XCTAssertEqual(ClipPipeline.sanitizeTopics(["#直播切片", "直播切片", "a", "好物", "好物", "#好物"]), ["直播切片", "好物"])
        XCTAssertEqual(ClipPipeline.clipMinCount(60 * 60 * 1000), 1)
        XCTAssertEqual(ClipPipeline.clipMinCount(61 * 60 * 1000), 2)
        XCTAssertEqual(ClipPipeline.clipMaxCount(60 * 60 * 1000), 12)
    }

    func testParseSelectionHandlesFenceAndFallbacks() throws {
        let fenced = "```json\n{\"indices\":[2,5,9],\"title\":\"标题\",\"description\":\"介绍\",\"topics\":[\"宏观经济\",\"利率\"]}\n```"
        let first = try GatewayClient.parseSelection(fenced)
        XCTAssertEqual(first.indices, [2, 5, 9])
        XCTAssertEqual(first.title, "标题")
        XCTAssertEqual(first.topics, ["宏观经济", "利率"])

        let wrapped = "这是结果：{\"indexes\":[\"1\", 3]} 结束"
        let second = try GatewayClient.parseSelection(wrapped)
        XCTAssertEqual(second.indices, [1, 3])

        let arrayOnly = try GatewayClient.parseSelection("[4, 5]")
        XCTAssertEqual(arrayOnly.indices, [4, 5])

        let zeroBased = try GatewayClient.parseSelection("[0, 1, 2]")
        XCTAssertEqual(zeroBased.indices, [0, 1, 2])
    }

    func testLinkHelpers() {
        XCTAssertEqual(LinkResolver.normalizeInput("123456"), "https://live.douyin.com/123456")
        XCTAssertEqual(LinkResolver.linkTitle("https://live.douyin.com/123456"), "live.douyin.com/123456")
    }

    // MARK: - Selection request / truncation handling

    private func makeSelectionSegments() -> [Utterance] {
        [
            Utterance(text: "第一句话。", startMs: 0, endMs: 1000, words: []),
            Utterance(text: "第二句话。", startMs: 1000, endMs: 2000, words: []),
            Utterance(text: "第三句话。", startMs: 2000, endMs: 3000, words: [])
        ]
    }

    private func selectionContent(indices: [Int] = [0, 2]) -> String {
        let payload: [String: Any] = [
            "indices": indices,
            "title": "直播切片标题",
            "description": "成片内容介绍",
            "topics": ["直播", "短视频"]
        ]
        let data = try! JSONSerialization.data(withJSONObject: payload)
        return String(data: data, encoding: .utf8)!
    }

    private func makeChatBody(content: String, reasoning: String = "", finishReason: String) -> String {
        let payload: [String: Any] = [
            "id": "chatcmpl-test",
            "object": "chat.completion",
            "choices": [
                [
                    "index": 0,
                    "message": [
                        "role": "assistant",
                        "content": content,
                        "reasoning_content": reasoning
                    ],
                    "finish_reason": finishReason
                ]
            ],
            "usage": [
                "prompt_tokens": 120,
                "completion_tokens": 4000,
                "total_tokens": 4120
            ]
        ]
        let data = try! JSONSerialization.data(withJSONObject: payload)
        return String(data: data, encoding: .utf8)!
    }

    private func requestMaxTokens(_ body: Data) -> Any? {
        let json = (try? JSONSerialization.jsonObject(with: body)) as? [String: Any]
        return json?["max_tokens"]
    }

    func testParseChatCompletionReadsReasoningAndFinishReason() {
        let snapshot = GatewayClient.parseChatCompletion(
            makeChatBody(content: "", reasoning: "模型思考内容", finishReason: "length")
        )
        XCTAssertEqual(snapshot.content, "")
        XCTAssertEqual(snapshot.reasoning, "模型思考内容")
        XCTAssertEqual(snapshot.finishReason, "length")
        XCTAssertEqual(snapshot.promptTokens, 120)
        XCTAssertEqual(snapshot.completionTokens, 4000)
        XCTAssertEqual(snapshot.totalTokens, 4120)
    }

    func testParseChatCompletionParsesSseWithReasoning() {
        func chunk(_ choice: [String: Any]) -> String {
            let data = try! JSONSerialization.data(withJSONObject: ["choices": [choice]])
            return "data: " + String(data: data, encoding: .utf8)! + "\n\n"
        }
        let body = ": keep-alive\n\n"
            + chunk(["delta": ["reasoning_content": "先分析"], "finish_reason": NSNull()])
            + chunk(["delta": ["content": selectionContent(indices: [1])], "finish_reason": NSNull()])
            + chunk(["delta": [String: Any](), "finish_reason": "length"])
            + "data: [DONE]\n\n"
        let snapshot = GatewayClient.parseChatCompletion(body)
        XCTAssertEqual(snapshot.content, selectionContent(indices: [1]))
        XCTAssertEqual(snapshot.reasoning, "先分析")
        XCTAssertEqual(snapshot.finishReason, "length")
    }

    func testSelectProjectOmitsMaxTokensByDefault() async throws {
        let server = try MockGatewayServer(
            responses: [makeChatBody(content: selectionContent(), finishReason: "stop")]
        )
        let port = try await server.start()
        defer { server.stop() }
        let selection = try await GatewayClient.selectProject(
            key: "test-key",
            modelId: "deepseek-flash",
            systemPrompt: "system",
            segments: makeSelectionSegments(),
            base: "http://127.0.0.1:\(port)/v1"
        )
        XCTAssertEqual(selection.indices, [0, 2])
        XCTAssertEqual(selection.title, "直播切片标题")
        XCTAssertEqual(server.requests.count, 1)
        XCTAssertNil(requestMaxTokens(server.requests[0]))
    }

    func testSelectProjectRetriesTruncatedReasoningResponse() async throws {
        let truncated = makeChatBody(
            content: "",
            reasoning: String(repeating: "思考", count: 500),
            finishReason: "length"
        )
        let server = try MockGatewayServer(
            responses: [truncated, makeChatBody(content: selectionContent(), finishReason: "stop")]
        )
        let port = try await server.start()
        defer { server.stop() }
        var statuses: [String] = []
        let selection = try await GatewayClient.selectProject(
            key: "test-key",
            modelId: "deepseek-flash",
            systemPrompt: "system",
            segments: makeSelectionSegments(),
            base: "http://127.0.0.1:\(port)/v1",
            onStatus: { statuses.append($0) }
        )
        XCTAssertEqual(selection.indices, [0, 2])
        XCTAssertTrue(statuses.contains { $0.contains("扩大输出上限") })
        XCTAssertEqual(server.requests.count, 2)
        XCTAssertNil(requestMaxTokens(server.requests[0]))
        XCTAssertEqual(requestMaxTokens(server.requests[1]) as? Int, 16000)
    }

    func testSelectProjectRetriesTruncatedPartialJson() async throws {
        let truncated = makeChatBody(content: "{\"indices\":[0,", finishReason: "length")
        let server = try MockGatewayServer(
            responses: [truncated, makeChatBody(content: selectionContent(), finishReason: "stop")]
        )
        let port = try await server.start()
        defer { server.stop() }
        let selection = try await GatewayClient.selectProject(
            key: "test-key",
            modelId: "deepseek-flash",
            systemPrompt: "system",
            segments: makeSelectionSegments(),
            base: "http://127.0.0.1:\(port)/v1"
        )
        XCTAssertEqual(selection.indices, [0, 2])
        XCTAssertEqual(server.requests.count, 2)
        XCTAssertNil(requestMaxTokens(server.requests[0]))
        XCTAssertEqual(requestMaxTokens(server.requests[1]) as? Int, 16000)
    }

    func testSelectProjectReportsTruncationWhenFallbackExhausted() async throws {
        let truncated = makeChatBody(content: "", reasoning: "思考内容", finishReason: "length")
        let server = try MockGatewayServer(responses: [truncated, truncated])
        let port = try await server.start()
        defer { server.stop() }
        do {
            _ = try await GatewayClient.selectProject(
                key: "test-key",
                modelId: "deepseek-flash",
                systemPrompt: "system",
                segments: makeSelectionSegments(),
                base: "http://127.0.0.1:\(port)/v1"
            )
            XCTFail("应当抛出截断错误")
        } catch let error as LlmError {
            XCTAssertTrue(error.message.contains("长度上限"))
            XCTAssertTrue(error.message.contains("finishReason=length"))
            XCTAssertFalse(error.message.contains("无法解析"))
            XCTAssertFalse(error.message.contains("未返回最终选片结果"))
        }
        XCTAssertEqual(server.requests.count, 2)
        XCTAssertNil(requestMaxTokens(server.requests[0]))
        XCTAssertEqual(requestMaxTokens(server.requests[1]) as? Int, 16000)
    }

    func testSelectProjectDoesNotRetryEmptyNonTruncatedResponse() async throws {
        let server = try MockGatewayServer(
            responses: [makeChatBody(content: "", finishReason: "stop")]
        )
        let port = try await server.start()
        defer { server.stop() }
        do {
            _ = try await GatewayClient.selectProject(
                key: "test-key",
                modelId: "deepseek-flash",
                systemPrompt: "system",
                segments: makeSelectionSegments(),
                base: "http://127.0.0.1:\(port)/v1"
            )
            XCTFail("应当抛出空响应错误")
        } catch let error as LlmError {
            XCTAssertEqual(error.message, "LLM 未返回最终选片结果。")
        }
        XCTAssertEqual(server.requests.count, 1)
    }
}

final class MockGatewayServer {
    private let listener: NWListener
    private let queue = DispatchQueue(label: "MockGatewayServer")
    private let lock = NSLock()
    private let responses: [Data]
    private var responseIndex = 0
    private var captured: [Data] = []
    private var startContinuation: CheckedContinuation<UInt16, Error>?

    var requests: [Data] {
        lock.lock()
        defer { lock.unlock() }
        return captured
    }

    init(responses: [String]) throws {
        self.responses = responses.map { Data($0.utf8) }
        self.listener = try NWListener(using: .tcp, on: .any)
    }

    func start() async throws -> UInt16 {
        try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<UInt16, Error>) in
            lock.lock()
            startContinuation = continuation
            lock.unlock()
            listener.stateUpdateHandler = { [weak self] state in
                guard let self = self else { return }
                switch state {
                case .ready:
                    self.finishStart(with: .success(self.listener.port?.rawValue ?? 0))
                case .failed(let error):
                    self.finishStart(with: .failure(error))
                default:
                    break
                }
            }
            listener.newConnectionHandler = { [weak self] connection in
                self?.accept(connection)
            }
            listener.start(queue: queue)
        }
    }

    func stop() {
        listener.cancel()
    }

    private func finishStart(with result: Result<UInt16, Error>) {
        lock.lock()
        let continuation = startContinuation
        startContinuation = nil
        lock.unlock()
        continuation?.resume(with: result)
    }

    private func accept(_ connection: NWConnection) {
        connection.start(queue: queue)
        receive(connection, buffer: Data())
    }

    private func receive(_ connection: NWConnection, buffer: Data) {
        connection.receive(minimumIncompleteLength: 1, maximumLength: 65536) { [weak self] data, _, isComplete, error in
            guard let self = self else { return }
            var next = buffer
            if let data = data { next.append(data) }
            if let body = self.completeBody(in: next) {
                let response = self.nextResponse(for: body)
                connection.send(
                    content: response,
                    contentContext: .finalMessage,
                    isComplete: true,
                    completion: .contentProcessed { _ in
                        connection.cancel()
                    }
                )
                return
            }
            if isComplete || error != nil {
                connection.cancel()
                return
            }
            self.receive(connection, buffer: next)
        }
    }

    private func completeBody(in buffer: Data) -> Data? {
        let marker = Data([13, 10, 13, 10])
        guard let range = buffer.range(of: marker) else { return nil }
        let headerText = String(data: buffer.subdata(in: 0..<range.lowerBound), encoding: .utf8) ?? ""
        var contentLength = 0
        for line in headerText.split(separator: "\r\n") {
            if line.lowercased().hasPrefix("content-length:") {
                let value = line.dropFirst("content-length:".count).trimmingCharacters(in: .whitespaces)
                contentLength = Int(value) ?? 0
            }
        }
        let bodyStart = range.upperBound
        guard buffer.count >= bodyStart + contentLength else { return nil }
        return buffer.subdata(in: bodyStart..<(bodyStart + contentLength))
    }

    private func nextResponse(for body: Data) -> Data {
        lock.lock()
        captured.append(body)
        let responseBody = responses[min(responseIndex, responses.count - 1)]
        responseIndex += 1
        lock.unlock()
        let head = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: \(responseBody.count)\r\nConnection: close\r\n\r\n"
        return Data(head.utf8) + responseBody
    }
}
