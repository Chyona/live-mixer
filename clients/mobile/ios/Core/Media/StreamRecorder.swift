import Foundation

final class RecordError: LMError {}

struct RecordResult {
    let durationSec: Int
}

enum StreamRecorder {
    private struct HlsSegment {
        let seq: Int
        let url: String
        let durationMs: Int
    }

    private struct HlsPlaylist {
        let segments: [HlsSegment]
        let targetDurationSec: Int
        let ended: Bool
        let masterUrl: String?
    }

    static func downloadDirect(
        url: String,
        headers: [String: String],
        outFile: URL,
        onProgress: @escaping (Double) -> Void
    ) async throws -> Int64 {
        do {
            try await HTTP.download(url: url, to: outFile, headers: headers, timeout: 60) { received, total in
                if total > 0 {
                    onProgress(min(100, max(0, Double(received) * 100.0 / Double(total))))
                } else {
                    onProgress(0)
                }
            }
            let attrs = try? FileManager.default.attributesOfItem(atPath: outFile.path)
            return (attrs?[.size] as? NSNumber)?.int64Value ?? 0
        } catch is CancellationError {
            throw CancellationError()
        } catch {
            throw RecordError("下载失败：\(error.localizedDescription)")
        }
    }

    static func recordHls(
        streamUrl: String,
        headers: [String: String],
        outFile: URL,
        onTick: @escaping (Int) -> Void
    ) async throws -> RecordResult {
        var mediaUrl = streamUrl
        var playlist = try await fetchPlaylist(mediaUrl, headers: headers)
        var guardCount = 0
        while let master = playlist.masterUrl, guardCount < 3 {
            mediaUrl = master
            playlist = try await fetchPlaylist(mediaUrl, headers: headers)
            guardCount += 1
        }
        try FileManager.default.createDirectory(at: outFile.deletingLastPathComponent(), withIntermediateDirectories: true)
        try? FileManager.default.removeItem(at: outFile)
        FileManager.default.createFile(atPath: outFile.path, contents: nil)
        guard let handle = FileHandle(forWritingAtPath: outFile.path) else {
            throw RecordError("无法创建录制文件")
        }
        var closed = false
        func closeHandle() {
            if !closed {
                closed = true
                try? handle.close()
            }
        }
        defer { closeHandle() }

        var downloaded = Set<Int>()
        var durationMs = 0
        var lastTickSec = -1
        var emptyPolls = 0
        do {
            while true {
                if Task.isCancelled { throw CancellationError() }
                var newCount = 0
                for segment in playlist.segments {
                    if Task.isCancelled { throw CancellationError() }
                    if downloaded.contains(segment.seq) { continue }
                    let bytes = try await fetchSegment(segment.url, headers: headers)
                    handle.write(bytes)
                    try handle.synchronize()
                    downloaded.insert(segment.seq)
                    durationMs += segment.durationMs
                    newCount += 1
                    let sec = durationMs / 1000
                    if sec != lastTickSec {
                        lastTickSec = sec
                        onTick(max(0, sec))
                    }
                }
                if playlist.ended { break }
                emptyPolls = newCount > 0 ? 0 : emptyPolls + 1
                if Task.isCancelled { throw CancellationError() }
                let pollMs = max(1000, min(playlist.targetDurationSec * 1000, 5000))
                try await Task.sleep(nanoseconds: UInt64(pollMs) * 1_000_000)
                var retries = 0
                while true {
                    if Task.isCancelled { throw CancellationError() }
                    do {
                        playlist = try await fetchPlaylist(mediaUrl, headers: headers)
                        break
                    } catch is CancellationError {
                        throw CancellationError()
                    } catch {
                        retries += 1
                        if retries >= 3 || emptyPolls >= 30 { throw error }
                        try await Task.sleep(nanoseconds: 1_500_000_000)
                    }
                }
                if let master = playlist.masterUrl {
                    mediaUrl = master
                    playlist = try await fetchPlaylist(mediaUrl, headers: headers)
                }
            }
        } catch is CancellationError {
            closeHandle()
            throw CancellationError()
        } catch {
            closeHandle()
            let attrs = try? FileManager.default.attributesOfItem(atPath: outFile.path)
            let size = (attrs?[.size] as? NSNumber)?.int64Value ?? 0
            if size <= 0 {
                try? FileManager.default.removeItem(at: outFile)
            }
            throw RecordError("直播录制失败：\(error.localizedDescription)")
        }
        closeHandle()
        let attrs = try? FileManager.default.attributesOfItem(atPath: outFile.path)
        let size = (attrs?[.size] as? NSNumber)?.int64Value ?? 0
        if size <= 0 {
            throw RecordError("直播录制失败：未录制到有效内容")
        }
        return RecordResult(durationSec: max(1, durationMs / 1000))
    }

    private static func fetchPlaylist(_ url: String, headers: [String: String]) async throws -> HlsPlaylist {
        var allHeaders = headers
        allHeaders["Accept"] = "*/*"
        let response = await HTTP.request(url: url, headers: allHeaders, timeout: 20, maxBytes: 4 * 1024 * 1024)
        if Task.isCancelled { throw CancellationError() }
        if !response.ok {
            let reason = response.error ?? "HTTP \(response.status)"
            throw RecordError("获取直播播放列表失败：\(reason)")
        }
        return try parsePlaylist(response.text, baseUrl: response.finalURL?.absoluteString ?? url)
    }

    private static func parsePlaylist(_ text: String, baseUrl: String) throws -> HlsPlaylist {
        let cleaned = text.replacingOccurrences(of: "\u{FEFF}", with: "")
        let lines = cleaned.split(separator: "\n", omittingEmptySubsequences: true)
            .map { $0.trimmingCharacters(in: .whitespacesAndNewlines) }
            .filter { !$0.isEmpty }
        guard let first = lines.first, first.hasPrefix("#EXTM3U") else {
            throw RecordError("直播流不是有效的 m3u8 播放列表")
        }
        if lines.contains(where: { $0.hasPrefix("#EXT-X-STREAM-INF") }) {
            var bestBandwidth: Int64 = -1
            var bestUrl = ""
            var pendingBandwidth: Int64 = 0
            var hasPending = false
            for line in lines {
                if line.hasPrefix("#EXT-X-STREAM-INF") {
                    pendingBandwidth = Int64(regexGroup(line, pattern: "BANDWIDTH=(\\d+)") ?? "") ?? 0
                    hasPending = true
                } else if !line.hasPrefix("#") && hasPending {
                    if let resolved = URL(string: line, relativeTo: URL(string: baseUrl))?.absoluteString,
                       pendingBandwidth > bestBandwidth {
                        bestBandwidth = pendingBandwidth
                        bestUrl = resolved
                    }
                    hasPending = false
                }
            }
            if bestUrl.isEmpty { throw RecordError("无法从主播放列表中选择清晰度") }
            return HlsPlaylist(segments: [], targetDurationSec: 4, ended: false, masterUrl: bestUrl)
        }
        var mediaSequence = 0
        var targetDuration = 4
        var ended = false
        var pendingDurationMs = -1
        var segments: [HlsSegment] = []
        for line in lines {
            if line.hasPrefix("#EXT-X-MEDIA-SEQUENCE:") {
                mediaSequence = Int(line.replacingOccurrences(of: "#EXT-X-MEDIA-SEQUENCE:", with: "").trimmingCharacters(in: .whitespaces)) ?? 0
            } else if line.hasPrefix("#EXT-X-TARGETDURATION:") {
                targetDuration = Int(Double(line.replacingOccurrences(of: "#EXT-X-TARGETDURATION:", with: "").trimmingCharacters(in: .whitespaces)) ?? 4) ?? 4
            } else if line.hasPrefix("#EXT-X-ENDLIST") {
                ended = true
            } else if line.hasPrefix("#EXTINF:") {
                let raw = line.replacingOccurrences(of: "#EXTINF:", with: "")
                    .split(separator: ",", maxSplits: 1, omittingEmptySubsequences: false)
                    .first.map(String.init) ?? ""
                let seconds = Double(raw.trimmingCharacters(in: .whitespaces)) ?? 0
                pendingDurationMs = Int((seconds * 1000).rounded())
            } else if !line.hasPrefix("#"), pendingDurationMs >= 0 {
                if let resolved = URL(string: line, relativeTo: URL(string: baseUrl))?.absoluteString {
                    segments.append(HlsSegment(seq: mediaSequence + segments.count, url: resolved, durationMs: pendingDurationMs))
                }
                pendingDurationMs = -1
            }
        }
        return HlsPlaylist(
            segments: segments,
            targetDurationSec: max(1, targetDuration),
            ended: ended,
            masterUrl: nil
        )
    }

    private static func regexGroup(_ text: String, pattern: String) -> String? {
        guard let regex = try? NSRegularExpression(pattern: pattern) else { return nil }
        let range = NSRange(text.startIndex..<text.endIndex, in: text)
        guard let match = regex.firstMatch(in: text, options: [], range: range), match.numberOfRanges > 1,
              let r = Range(match.range(at: 1), in: text) else { return nil }
        return String(text[r])
    }

    private static func fetchSegment(_ url: String, headers: [String: String]) async throws -> Data {
        var allHeaders = headers
        allHeaders["Accept"] = "*/*"
        var lastError = ""
        for attempt in 0..<2 {
            if Task.isCancelled { throw CancellationError() }
            let response = await HTTP.request(url: url, headers: allHeaders, timeout: 30, maxBytes: 128 * 1024 * 1024)
            if response.ok && !response.data.isEmpty {
                return response.data
            }
            lastError = response.error ?? "HTTP \(response.status)"
            if response.status >= 400 && response.status < 500 { break }
            if attempt == 0 { try? await Task.sleep(nanoseconds: 500_000_000) }
        }
        throw RecordError("下载直播分片失败：\(lastError)")
    }

    static func recordStream(
        streamUrl: String,
        headers: [String: String],
        outFile: URL,
        onTick: @escaping (Int) -> Void
    ) async throws -> RecordResult {
        try FileManager.default.createDirectory(at: outFile.deletingLastPathComponent(), withIntermediateDirectories: true)
        try? FileManager.default.removeItem(at: outFile)
        var allHeaders = headers
        allHeaders["Accept"] = "*/*"
        let stream: ChunkStream
        let response: HTTPURLResponse
        do {
            (stream, response) = try await HTTP.openStream(url: streamUrl, headers: allHeaders, timeout: 30)
        } catch is CancellationError {
            throw CancellationError()
        } catch {
            throw RecordError("直播录制失败：\(error.localizedDescription)")
        }
        guard (200...299).contains(response.statusCode) else {
            stream.cancel()
            throw RecordError("直播录制失败：HTTP \(response.statusCode)")
        }
        FileManager.default.createFile(atPath: outFile.path, contents: nil)
        guard let handle = FileHandle(forWritingAtPath: outFile.path) else {
            stream.cancel()
            throw RecordError("无法创建录制文件")
        }
        var closed = false
        func closeHandle() {
            if !closed {
                closed = true
                try? handle.close()
            }
        }
        let startedAt = Date()
        var bytes: Int64 = 0
        var lastTickSec = -1
        do {
            while true {
                if Task.isCancelled {
                    stream.cancel()
                    throw CancellationError()
                }
                let chunk: Data?
                do {
                    chunk = try await stream.next()
                } catch is CancellationError {
                    throw CancellationError()
                } catch {
                    if Task.isCancelled { throw CancellationError() }
                    throw RecordError("直播录制失败：\(error.localizedDescription)")
                }
                guard let chunk else { break }
                handle.write(chunk)
                bytes += Int64(chunk.count)
                let elapsedSec = Int(Date().timeIntervalSince(startedAt))
                if elapsedSec != lastTickSec {
                    lastTickSec = elapsedSec
                    onTick(max(1, elapsedSec))
                }
            }
            closeHandle()
        } catch is CancellationError {
            stream.cancel()
            closeHandle()
            throw CancellationError()
        } catch {
            stream.cancel()
            closeHandle()
            if bytes <= 0 { try? FileManager.default.removeItem(at: outFile) }
            throw error
        }
        if bytes <= 0 {
            try? FileManager.default.removeItem(at: outFile)
            throw RecordError("直播录制失败：未录制到有效内容")
        }
        let elapsedSec = Int(Date().timeIntervalSince(startedAt))
        return RecordResult(durationSec: max(1, elapsedSec))
    }
}
