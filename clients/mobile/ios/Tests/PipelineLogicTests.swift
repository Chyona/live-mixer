import XCTest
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
    }

    func testLinkHelpers() {
        XCTAssertEqual(LinkResolver.normalizeInput("123456"), "https://live.douyin.com/123456")
        XCTAssertEqual(LinkResolver.linkTitle("https://live.douyin.com/123456"), "live.douyin.com/123456")
    }
}
