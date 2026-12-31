import Foundation

final class PipelineError: LMError {}

struct GeneratedClip {
    let title: String
    let description: String
    let topics: [String]
    let filePath: String
    let videoUrl: String
    let durationSec: Int
    let batchIndex: Int
    let batchTotal: Int
}

struct ClipJobRequest {
    let taskId: String
    let sourceTitle: String
    let sourcePath: String
    let sourceDurationSec: Int
    let promptName: String
    let promptText: String
    let modelId: String
    let targetCount: Int
    let apiKey: String
    let workDir: URL
    let worksDir: URL
}

@MainActor
final class ClipPipeline {
    private struct ClipRange {
        let startMs: Int
        let endMs: Int
    }

    private struct Project {
        let ranges: [ClipRange]
        let captions: [Utterance]
        let title: String
        let description: String
        let topics: [String]
    }

    private struct Piece {
        let file: URL
        let startMs: Int
        let endMs: Int
        let durationMs: Int
    }

    private let request: ClipJobRequest
    private let emit: (Double, String) -> Void

    init(request: ClipJobRequest, emit: @escaping (Double, String) -> Void) {
        self.request = request
        self.emit = emit
    }

    func run() async throws -> [GeneratedClip] {
        let fileManager = FileManager.default
        let sourceFile = URL(fileURLWithPath: request.sourcePath)
        if !fileManager.fileExists(atPath: request.sourcePath) {
            throw PipelineError("源视频文件不存在：\(request.sourcePath)")
        }
        emit(1, "准备源视频…")
        let mp4: URL
        do {
            mp4 = try await MediaTools.ensureMp4(input: sourceFile, outDir: request.workDir)
        } catch is CancellationError {
            throw CancellationError()
        } catch {
            throw PipelineError("准备完整 MP4 失败：\(error.localizedDescription)")
        }
        emit(2, "源视频：\(request.sourceTitle)（\(ClipPipeline.formatMs(request.sourceDurationSec * 1000))）")

        let sourceInfo = await MediaTools.probe(mp4.path)
        let durationMs = (sourceInfo?.durationMs ?? 0) > 0 ? (sourceInfo?.durationMs ?? 0) : request.sourceDurationSec * 1000
        if durationMs > 0 && request.targetCount > 0 {
            let minAllowed = ClipPipeline.clipMinCount(durationMs)
            let maxAllowed = ClipPipeline.clipMaxCount(durationMs)
            if request.targetCount < minAllowed || request.targetCount > maxAllowed {
                throw PipelineError("素材时长 \(ClipPipeline.formatMs(durationMs))，成片数量需在 \(minAllowed)–\(maxAllowed) 条之间：每 5 分钟素材最多生成 1 条，每条最多使用 60 分钟素材。")
            }
        }

        try Task.checkCancellation()
        emit(4, "提取音频…")
        let audioOut = request.workDir.appendingPathComponent("audio.m4a")
        let audioFile = await MediaTools.extractAudioM4a(input: mp4, out: audioOut)
        let uploadPath = audioFile ?? mp4
        if let audioFile {
            let size = (try? fileManager.attributesOfItem(atPath: audioFile.path)[.size] as? NSNumber)?.int64Value ?? 0
            emit(5, "已提取 AAC 音频（\(ClipPipeline.formatBytes(size))）")
        } else {
            emit(5, "未能单独提取音频，将上传源视频用于识别")
        }
        try Task.checkCancellation()
        emit(8, "上传音频到剪映小助手…")
        let audioUrl: String
        do {
            audioUrl = try await CapCutClient.uploadFile(path: uploadPath.path, apiKey: request.apiKey)
        } catch is CancellationError {
            throw CancellationError()
        } catch {
            throw PipelineError("上传音频失败：\(error.localizedDescription)")
        }
        try Task.checkCancellation()
        emit(10, "音频已上传，提交 ASR 识别任务…")
        let asrTaskId: String
        do {
            asrTaskId = try await GatewayClient.asrSubmit(audioUrl: audioUrl, key: request.apiKey)
        } catch is CancellationError {
            throw CancellationError()
        } catch {
            throw PipelineError(error.localizedDescription)
        }
        emit(11, "ASR 任务已提交：\(asrTaskId)")
        let transcript: Transcript
        do {
            transcript = try await GatewayClient.asrPoll(taskId: asrTaskId, key: request.apiKey) { waiting in
                self.emit(14, waiting)
            }
        } catch is CancellationError {
            throw CancellationError()
        } catch {
            throw PipelineError(error.localizedDescription)
        }

        let utterances = transcript.utterances.filter { $0.endMs > $0.startMs }
        if utterances.isEmpty {
            throw PipelineError("转写结果中没有可用于选片的语句。")
        }
        let asrDurationMs = utterances.last?.endMs ?? 0
        let targetTotal = max(1, min(max(1, request.targetCount), utterances.count))
        let chunks = ClipPipeline.buildChunks(utterances, chunkCount: targetTotal)
        if chunks.isEmpty { throw PipelineError("转写结果中没有可用于选片的语句。") }
        emit(35, "ASR 转写完成，共 \(utterances.count) 句 · \(ClipPipeline.formatMs(asrDurationMs))")
        emit(36, "切分为 \(chunks.count) 个时间窗，计划生成 \(chunks.count) 条成片")

        var projects: [Project] = []
        let chunkCount = chunks.count
        for (chunkIndex, chunk) in chunks.enumerated() {
            try Task.checkCancellation()
            guard let first = chunk.first, let last = chunk.last else { continue }
            let baseProgress = 38.0 + 30.0 * Double(chunkIndex) / Double(chunkCount)
            emit(baseProgress, "正在分析第 \(chunkIndex + 1)/\(chunkCount) 条成片（\(ClipPipeline.formatMs(first.startMs)) - \(ClipPipeline.formatMs(last.endMs))）")
            var result: LlmSelection
            do {
                result = try await GatewayClient.selectProject(
                    key: request.apiKey,
                    modelId: request.modelId,
                    systemPrompt: request.promptText,
                    segments: chunk,
                    strictJson: false,
                    onStatus: { status in self.emit(baseProgress, status) }
                )
            } catch is CancellationError {
                throw CancellationError()
            } catch is LlmParseError {
                emit(baseProgress, "首次输出无法解析，正在用严格模式重试…")
                do {
                    result = try await GatewayClient.selectProject(
                        key: request.apiKey,
                        modelId: request.modelId,
                        systemPrompt: request.promptText,
                        segments: chunk,
                        strictJson: true,
                        onStatus: { status in self.emit(baseProgress, status) }
                    )
                } catch is CancellationError {
                    throw CancellationError()
                } catch {
                    throw PipelineError("第 \(chunkIndex + 1)/\(chunkCount) 条成片选片失败：\(ClipPipeline.errorText(error))")
                }
            } catch {
                throw PipelineError("第 \(chunkIndex + 1)/\(chunkCount) 条成片选片失败：\(ClipPipeline.errorText(error))")
            }

            if result.indices.isEmpty {
                emit(baseProgress + 1, "该段没有符合提示词的片段，跳过")
                continue
            }
            var picked = Set<Int>()
            for index in result.indices {
                if index >= 0 && index < chunk.count && chunk[index].endMs > chunk[index].startMs {
                    picked.insert(index)
                }
            }
            if picked.isEmpty {
                emit(baseProgress + 1, "该段没有有效的裁剪区间，跳过")
                continue
            }
            let ordered = picked.sorted()
            let selected = ordered.map { chunk[$0] }
            let ranges = ClipPipeline.mergeRanges(ordered.map { ClipRange(startMs: chunk[$0].startMs, endMs: chunk[$0].endMs) })
            if ranges.isEmpty {
                emit(baseProgress + 1, "该段没有有效的裁剪区间，跳过")
                continue
            }
            let project = Project(
                ranges: ranges,
                captions: selected,
                title: ClipPipeline.sanitizeTitle(result.title),
                description: ClipPipeline.sanitizeDescription(result.description),
                topics: ClipPipeline.sanitizeTopics(result.topics)
            )
            projects.append(project)
            let totalRangeMs = ranges.reduce(0) { $0 + ($1.endMs - $1.startMs) }
            let displayTitle = project.title.isEmpty ? "直播切片" : project.title
            emit(38.0 + 30.0 * Double(chunkIndex + 1) / Double(chunkCount), "第 \(chunkIndex + 1)/\(chunkCount) 条成片已选出：\(displayTitle)（\(ranges.count) 段，共 \(ClipPipeline.formatMs(totalRangeMs))）")
        }
        if projects.isEmpty {
            throw PipelineError("AI 没有选出可用的切片，请更换提示词后重试。")
        }

        var results: [GeneratedClip] = []
        let projectCount = projects.count
        for (projectIndex, project) in projects.enumerated() {
            try Task.checkCancellation()
            let base = 70.0 + 30.0 * Double(projectIndex) / Double(projectCount)
            let span = 30.0 / Double(projectCount)
            let sub: (Double, String) -> Void = { fraction, log in
                self.emit(min(99.5, max(0, base + span * fraction)), log)
            }
            let displayTitle = project.title.isEmpty ? "直播切片" : project.title
            sub(0.02, "生成第 \(projectIndex + 1)/\(projectCount) 条成片：\(displayTitle)")

            let timedCaptions = project.captions.flatMap { Captioner.splitUtterance($0, maxCharsPerCaption: Captioner.maxChars) }
            var pieces: [Piece] = []
            for (rangeIndex, range) in project.ranges.enumerated() {
                try Task.checkCancellation()
                let clipURL = request.workDir.appendingPathComponent("clip_\(projectIndex + 1)_\(rangeIndex + 1).mp4")
                sub(0.03 + 0.09 * Double(rangeIndex) / Double(project.ranges.count), "裁剪第 \(rangeIndex + 1)/\(project.ranges.count) 段 · \(ClipPipeline.formatMs(range.startMs)) - \(ClipPipeline.formatMs(range.endMs))")
                let trim: MediaTools.TrimResult
                do {
                    trim = try await MediaTools.trimClip(input: mp4, startMs: range.startMs, endMs: range.endMs, out: clipURL)
                } catch is CancellationError {
                    throw CancellationError()
                } catch {
                    throw PipelineError("第 \(projectIndex + 1) 条成片裁剪失败：\(error.localizedDescription)")
                }
                let info = await MediaTools.probe(clipURL.path)
                let durationMs = max(1, (info?.durationMs ?? 0) > 0 ? (info?.durationMs ?? 0) : (range.endMs - trim.actualStartMs))
                pieces.append(Piece(
                    file: clipURL,
                    startMs: trim.actualStartMs,
                    endMs: trim.actualStartMs + durationMs,
                    durationMs: durationMs
                ))
            }

            var videos: [CapCutVideoInfo] = []
            var offsetMs: Int64 = 0
            for (pieceIndex, piece) in pieces.enumerated() {
                try Task.checkCancellation()
                sub(0.12 + 0.16 * Double(pieceIndex) / Double(pieces.count), "上传第 \(pieceIndex + 1)/\(pieces.count) 个切片")
                let clipUrl: String
                do {
                    clipUrl = try await CapCutClient.uploadFile(path: piece.file.path, apiKey: request.apiKey)
                } catch is CancellationError {
                    throw CancellationError()
                } catch {
                    throw PipelineError("第 \(projectIndex + 1) 条成片上传切片失败：\(error.localizedDescription)")
                }
                videos.append(CapCutVideoInfo(
                    url: clipUrl,
                    startUs: offsetMs * 1000,
                    endUs: (offsetMs + Int64(piece.durationMs)) * 1000
                ))
                offsetMs += Int64(piece.durationMs)
            }

            let captions = ClipPipeline.buildCaptions(pieces: pieces, timedCaptions: timedCaptions)
            let style = Captioner.styles.randomElement() ?? Captioner.styles[0]

            try Task.checkCancellation()
            sub(0.30, "新建 \(LMAppInfo.outputResolution.replacingOccurrences(of: " ", with: "")) 工程")
            let draftUrl: String
            do {
                let draft = try await CapCutClient.createDraft(width: 1080, height: 1920)
                draftUrl = draft.draftUrl
            } catch is CancellationError {
                throw CancellationError()
            } catch {
                throw PipelineError("创建草稿失败：\(error.localizedDescription)")
            }
            sub(0.38, "写入主视频轨（\(videos.count) 个片段）")
            do {
                try await CapCutClient.addVideos(draftUrl: draftUrl, videos: videos)
            } catch is CancellationError {
                throw CancellationError()
            } catch {
                throw PipelineError("写入主视频轨失败：\(error.localizedDescription)")
            }
            if !captions.isEmpty {
                sub(0.44, "写入字幕（\(captions.count) 条 · \(style.font)）")
                do {
                    try await CapCutClient.addCaptions(
                        draftUrl: draftUrl,
                        captions: captions,
                        style: CapCutCaptionStyle(
                            font: style.font,
                            fontSize: style.fontSize,
                            textColor: style.textColor,
                            borderColor: style.borderColor,
                            inAnimation: style.inAnimation,
                            transformX: 0,
                            transformY: -800
                        )
                    )
                } catch is CancellationError {
                    throw CancellationError()
                } catch {
                    throw PipelineError("写入字幕失败：\(error.localizedDescription)")
                }
            }

            try Task.checkCancellation()
            sub(0.50, "提交云端合成…")
            do {
                try await CapCutClient.genVideo(draftUrl: draftUrl, apiKey: request.apiKey)
            } catch is CancellationError {
                throw CancellationError()
            } catch {
                throw PipelineError("提交云端合成失败：\(error.localizedDescription)")
            }
            let videoUrl: String
            do {
                videoUrl = try await CapCutClient.awaitVideo(draftUrl: draftUrl) { percent in
                    sub(0.55 + 0.35 * Double(percent) / 100.0, "云端合成中：\(percent)%")
                }
            } catch is CancellationError {
                throw CancellationError()
            } catch {
                throw PipelineError("云端合成失败：\(ClipPipeline.errorText(error))")
            }

            try Task.checkCancellation()
            sub(0.92, "下载成片…")
            try FileManager.default.createDirectory(at: request.worksDir, withIntermediateDirectories: true)
            let dest = request.worksDir.appendingPathComponent("work_\(request.taskId)_\(projectIndex + 1)_\(Int(Date().timeIntervalSince1970 * 1000)).mp4")
            do {
                try await CapCutClient.downloadVideo(url: videoUrl, dest: dest)
            } catch is CancellationError {
                throw CancellationError()
            } catch {
                throw PipelineError("下载成片失败：\(ClipPipeline.errorText(error))")
            }
            let workInfo = await MediaTools.probe(dest.path)
            let probedSec = (workInfo?.durationMs ?? 0) > 0 ? Int((Double(workInfo?.durationMs ?? 0) / 1000.0).rounded()) : nil
            let durationSec = max(1, probedSec ?? Int(offsetMs / 1000))
            let clip = GeneratedClip(
                title: displayTitle,
                description: project.description,
                topics: project.topics,
                filePath: dest.path,
                videoUrl: videoUrl,
                durationSec: durationSec,
                batchIndex: projectIndex + 1,
                batchTotal: projectCount
            )
            results.append(clip)
            sub(0.99, "第 \(projectIndex + 1)/\(projectCount) 条成片已生成：\(displayTitle) · \(ClipPipeline.formatSec(durationSec))")
        }
        emit(100, "全部成片已生成（\(results.count) 条）")
        return results
    }

    // MARK: - Captions

    nonisolated private static func buildCaptions(pieces: [Piece], timedCaptions: [TimedCaption]) -> [CapCutCaptionInfo] {
        var captions: [CapCutCaptionInfo] = []
        var captionOffsetMs: Int64 = 0
        var previousEndUs: Int64 = -1
        for piece in pieces {
            let rangeStart = piece.startMs
            let rangeEnd = piece.endMs
            let rangeEndUs = (captionOffsetMs + Int64(piece.durationMs)) * 1000
            for timed in timedCaptions {
                let captionStart = max(timed.startMs, rangeStart)
                let captionEnd = min(timed.endMs, rangeEnd)
                if captionEnd - captionStart < 50 { continue }
                var startUs = (captionOffsetMs + Int64(captionStart - rangeStart)) * 1000
                let endUs = min((captionOffsetMs + Int64(captionEnd - rangeStart)) * 1000, rangeEndUs)
                if previousEndUs >= 0 && startUs < previousEndUs {
                    startUs = previousEndUs
                }
                if endUs - startUs < 50 * 1000 { continue }
                captions.append(CapCutCaptionInfo(startUs: startUs, endUs: endUs, text: timed.text))
                previousEndUs = endUs
            }
            captionOffsetMs += Int64(piece.durationMs)
        }
        return captions
    }

    // MARK: - Pure helpers

    nonisolated private static func errorText(_ error: Error) -> String {
        if let lm = error as? LMError { return lm.message }
        return error.localizedDescription
    }

    nonisolated static func clipMinCount(_ durationMs: Int) -> Int {
        if durationMs <= 0 { return 1 }
        let maxMaterial = 60 * 60 * 1000
        return max(1, (durationMs + maxMaterial - 1) / maxMaterial)
    }

    nonisolated static func clipMaxCount(_ durationMs: Int) -> Int {
        if durationMs <= 0 { return 100 }
        let minMaterial = 5 * 60 * 1000
        return max(1, durationMs / minMaterial)
    }

    nonisolated private static func endsWithSentenceEnd(_ text: String) -> Bool {
        var trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
        let trailing = Set("”’」』）)》】\"'")
        while let last = trimmed.last, trailing.contains(last) {
            trimmed.removeLast()
        }
        guard let last = trimmed.last else { return false }
        return "。！？.!?".contains(last)
    }

    nonisolated private static func splitIndexNear(
        _ utterances: [Utterance],
        targetMs: Int,
        searchFrom: Int,
        searchRadiusMs: Int
    ) -> Int {
        var periodSplit = 0
        var periodDistance = searchRadiusMs + 1
        var nearestSplit = max(1, searchFrom)
        var nearestDistance = -1
        let start = max(1, searchFrom)
        if start < utterances.count {
            for index in start..<utterances.count {
                let boundaryDistance = abs(utterances[index].startMs - targetMs)
                if nearestDistance < 0 || boundaryDistance < nearestDistance {
                    nearestDistance = boundaryDistance
                    nearestSplit = index
                }
                if !endsWithSentenceEnd(utterances[index - 1].text) { continue }
                let distance = abs(utterances[index - 1].endMs - targetMs)
                if distance <= searchRadiusMs && (periodSplit == 0 || distance < periodDistance) {
                    periodDistance = distance
                    periodSplit = index
                }
            }
        }
        return periodSplit > 0 ? periodSplit : nearestSplit
    }

    nonisolated static func buildChunks(_ utterances: [Utterance], chunkCount: Int) -> [[Utterance]] {
        var chunks: [[Utterance]] = []
        if utterances.isEmpty { return chunks }
        let asrDurationMs = utterances.last?.endMs ?? 0
        let count = max(1, min(chunkCount, utterances.count))
        if count <= 1 {
            chunks.append(utterances)
            return chunks
        }
        let windowMs = asrDurationMs / max(1, count)
        let searchRadiusMs = min(5 * 60 * 1000, max(1000, windowMs / 10))
        var previousSplit = 0
        for index in 1..<count {
            let targetMs = asrDurationMs * index / count
            let maxSplit = utterances.count - (count - index)
            var split = splitIndexNear(utterances, targetMs: targetMs, searchFrom: previousSplit + 1, searchRadiusMs: searchRadiusMs)
            split = max(previousSplit + 1, min(split, maxSplit))
            if split > previousSplit {
                chunks.append(Array(utterances[previousSplit..<split]))
            }
            previousSplit = split
        }
        if previousSplit < utterances.count {
            chunks.append(Array(utterances[previousSplit...]))
        }
        return chunks
    }

    nonisolated private static func mergeRanges(_ ranges: [ClipRange]) -> [ClipRange] {
        var merged: [ClipRange] = []
        guard var current = ranges.first else { return merged }
        for range in ranges.dropFirst() {
            let gap = range.startMs - current.endMs
            if range.startMs >= current.startMs && gap <= 500 {
                current = ClipRange(startMs: current.startMs, endMs: max(current.endMs, range.endMs))
                continue
            }
            merged.append(current)
            current = range
        }
        merged.append(current)
        return merged
    }

    nonisolated private static func truncateUtf16(_ text: String, _ maxUnits: Int) -> String {
        if text.utf16.count <= maxUnits { return text }
        var result = ""
        var units = 0
        for scalar in text.unicodeScalars {
            let count = scalar.utf16.count
            if units + count > maxUnits { break }
            result.unicodeScalars.append(scalar)
            units += count
        }
        return result
    }

    nonisolated static func sanitizeTitle(_ raw: String) -> String {
        let title = truncateUtf16(raw.trimmingCharacters(in: .whitespacesAndNewlines), 12)
        return title.count >= 2 ? title : ""
    }

    nonisolated static func sanitizeDescription(_ raw: String) -> String {
        truncateUtf16(raw.trimmingCharacters(in: .whitespacesAndNewlines), 128)
    }

    nonisolated static func sanitizeTopics(_ raw: [String]) -> [String] {
        var topics: [String] = []
        var seen = Set<String>()
        for item in raw {
            var topic = item.trimmingCharacters(in: .whitespacesAndNewlines)
            while topic.hasPrefix("#") || topic.hasPrefix("＃") {
                topic.removeFirst()
                topic = topic.trimmingCharacters(in: .whitespacesAndNewlines)
            }
            if topic.isEmpty { continue }
            topic = truncateUtf16(topic, 12)
            if topic.count < 2 || seen.contains(topic) { continue }
            seen.insert(topic)
            topics.append(topic)
            if topics.count >= 6 { break }
        }
        return topics
    }

    nonisolated static func formatMs(_ ms: Int) -> String {
        let totalSec = max(0, ms) / 1000
        let h = totalSec / 3600
        let m = (totalSec % 3600) / 60
        let s = totalSec % 60
        if h > 0 {
            return String(format: "%02d:%02d:%02d", h, m, s)
        }
        return String(format: "%02d:%02d", m, s)
    }

    nonisolated static func formatSec(_ sec: Int) -> String {
        formatMs(sec * 1000)
    }

    nonisolated static func formatBytes(_ bytes: Int64) -> String {
        if bytes >= 1024 * 1024 {
            return String(format: "%.1f MB", Double(bytes) / (1024.0 * 1024.0))
        }
        if bytes >= 1024 {
            return String(format: "%.0f KB", Double(bytes) / 1024.0)
        }
        return "\(bytes) B"
    }
}
