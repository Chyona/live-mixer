import AVFoundation
import Foundation
import Photos

final class MediaTools {
    struct MediaInfo {
        let durationMs: Int
        let width: Int
        let height: Int
        let fps: Double
        let hasVideo: Bool
        let hasAudio: Bool
    }

    struct TrimResult {
        let actualStartMs: Int
        let durationMs: Int
    }

    static func probe(_ path: String) async -> MediaInfo? {
        let url = URL(fileURLWithPath: path)
        guard FileManager.default.fileExists(atPath: path) else { return nil }
        let asset = AVURLAsset(url: url)
        do {
            let duration = try await asset.load(.duration)
            let seconds = CMTimeGetSeconds(duration)
            let videoTracks = try await asset.loadTracks(withMediaType: .video)
            let audioTracks = try await asset.loadTracks(withMediaType: .audio)
            var width = 0
            var height = 0
            var fps = 0.0
            if let track = videoTracks.first {
                let size = try await track.load(.naturalSize)
                let transform = try await track.load(.preferredTransform)
                let oriented = size.applying(transform)
                width = Int(abs(oriented.width).rounded())
                height = Int(abs(oriented.height).rounded())
                if width == 0 || height == 0 {
                    width = Int(abs(size.width).rounded())
                    height = Int(abs(size.height).rounded())
                }
                let rate = try await track.load(.nominalFrameRate)
                fps = Double(rate)
            }
            let durationMs = (seconds.isFinite && seconds > 0) ? Int((seconds * 1000).rounded()) : 0
            return MediaInfo(
                durationMs: durationMs,
                width: width,
                height: height,
                fps: fps,
                hasVideo: !videoTracks.isEmpty,
                hasAudio: !audioTracks.isEmpty
            )
        } catch {
            return nil
        }
    }

    static func resolutionText(_ info: MediaInfo?) -> String? {
        guard let info, info.width > 0, info.height > 0 else { return nil }
        let minSide = min(info.width, info.height)
        let label: String
        if minSide >= 2160 {
            label = "4K"
        } else if minSide >= 1440 {
            label = "1440p"
        } else if minSide >= 1080 {
            label = "1080p"
        } else if minSide >= 720 {
            label = "720p"
        } else {
            label = "\(minSide)p"
        }
        if info.fps >= 1.0 {
            return "\(label) · \(Int(info.fps.rounded()))fps"
        }
        return label
    }

    private static func exportSession(
        asset: AVAsset,
        preset: String,
        to outputURL: URL,
        outputFileType: AVFileType,
        timeRange: CMTimeRange?
    ) async throws {
        try? FileManager.default.removeItem(at: outputURL)
        guard let session = AVAssetExportSession(asset: asset, presetName: preset) else {
            throw LMError("无法创建视频导出会话")
        }
        session.outputURL = outputURL
        session.outputFileType = outputFileType
        if let timeRange {
            session.timeRange = timeRange
        }
        try await runExport(session)
        if !FileManager.default.fileExists(atPath: outputURL.path) {
            throw LMError("视频处理失败，未生成有效文件")
        }
    }

    private static func runExport(_ session: AVAssetExportSession) async throws {
        try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<Void, Error>) in
            session.exportAsynchronously {
                switch session.status {
                case .completed:
                    continuation.resume()
                case .cancelled:
                    continuation.resume(throwing: CancellationError())
                default:
                    continuation.resume(throwing: LMError(session.error?.localizedDescription ?? "视频处理失败"))
                }
            }
        }
    }

    /// 保证输入为 MP4 容器：mp4 直接复用，其余容器导出为 MP4。
    static func ensureMp4(input: URL, outDir: URL) async throws -> URL {
        if input.pathExtension.lowercased() == "mp4" {
            return input
        }
        try FileManager.default.createDirectory(at: outDir, withIntermediateDirectories: true)
        let out = outDir.appendingPathComponent("source_\(input.deletingPathExtension().lastPathComponent).mp4")
        let asset = AVURLAsset(url: input)
        let duration = try await asset.load(.duration)
        guard CMTimeGetSeconds(duration) > 0 else {
            throw LMError("无法读取源视频时长")
        }
        let fullRange = CMTimeRange(start: .zero, duration: duration)
        do {
            try await exportSession(
                asset: asset,
                preset: AVAssetExportPresetPassthrough,
                to: out,
                outputFileType: .mp4,
                timeRange: fullRange
            )
            return out
        } catch {
            try await exportSession(
                asset: asset,
                preset: AVAssetExportPresetHighestQuality,
                to: out,
                outputFileType: .mp4,
                timeRange: fullRange
            )
            return out
        }
    }

    static func extractAudioM4a(input: URL, out: URL) async -> URL? {
        let asset = AVURLAsset(url: input)
        do {
            let audioTracks = try await asset.loadTracks(withMediaType: .audio)
            if audioTracks.isEmpty { return nil }
            let duration = try await asset.load(.duration)
            guard CMTimeGetSeconds(duration) > 0 else { return nil }
            try await exportSession(
                asset: asset,
                preset: AVAssetExportPresetAppleM4A,
                to: out,
                outputFileType: .m4a,
                timeRange: nil
            )
            return out
        } catch {
            try? FileManager.default.removeItem(at: out)
            return nil
        }
    }

    static func trimClip(input: URL, startMs: Int, endMs: Int, out: URL) async throws -> TrimResult {
        let asset = AVURLAsset(url: input)
        let total = try await asset.load(.duration)
        let totalMs = Int((CMTimeGetSeconds(total) * 1000).rounded())
        let safeStart = max(0, min(startMs, max(0, totalMs - 1)))
        let safeEnd = max(safeStart + 1, min(endMs, totalMs > 0 ? totalMs : endMs))
        let range = CMTimeRange(
            start: CMTime(value: CMTimeValue(safeStart), timescale: 1000),
            duration: CMTime(value: CMTimeValue(safeEnd - safeStart), timescale: 1000)
        )
        let videoTracks = try await asset.loadTracks(withMediaType: .video)
        if videoTracks.isEmpty {
            throw LMError("源视频没有视频轨道")
        }
        try await exportSession(
            asset: asset,
            preset: AVAssetExportPresetHighestQuality,
            to: out,
            outputFileType: .mp4,
            timeRange: range
        )
        return TrimResult(actualStartMs: safeStart, durationMs: safeEnd - safeStart)
    }

    static func saveVideoToAlbum(file: URL) async -> Bool {
        guard FileManager.default.fileExists(atPath: file.path) else { return false }
        let status = await PHPhotoLibrary.requestAuthorization(for: .addOnly)
        guard status == .authorized || status == .limited else { return false }
        do {
            try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<Void, Error>) in
                PHPhotoLibrary.shared().performChanges({
                    PHAssetChangeRequest.creationRequestForAssetFromVideo(atFileURL: file)
                }) { success, error in
                    if success {
                        continuation.resume()
                    } else {
                        continuation.resume(throwing: error ?? LMError("保存到相册失败"))
                    }
                }
            }
            return true
        } catch {
            return false
        }
    }
}
