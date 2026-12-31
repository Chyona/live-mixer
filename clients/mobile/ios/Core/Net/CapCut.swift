import Foundation

final class CapCutError: LMError {}

struct CapCutVideoInfo {
    let url: String
    let startUs: Int64
    let endUs: Int64
}

struct CapCutCaptionInfo {
    let startUs: Int64
    let endUs: Int64
    let text: String
}

struct CapCutCaptionStyle {
    var font: String = "金陵体"
    var fontSize: Int = 8
    var textColor: String = "#ffffff"
    var borderColor: String = "#000000"
    var inAnimation: String = ""
    var transformX: Double = 0
    var transformY: Double = -800
}

struct CapCutVideoStatus {
    let status: String
    let progress: Int
    let videoUrl: String
    let errorMessage: String
}

enum CapCutClient {
    private static func endpoint(_ name: String) -> String {
        LMAppInfo.capcutBase + "/" + name
    }

    private static func checkEnvelope(_ response: HTTPResponse) throws -> [String: Any] {
        if let error = response.error, response.status == 0 {
            throw CapCutError(error.isEmpty ? "网络请求失败。" : error)
        }
        if response.status != 200 {
            throw CapCutError("服务返回 HTTP \(response.status)。")
        }
        guard let payload = response.jsonObject(), !payload.isEmpty else {
            throw CapCutError("服务返回了无法解析的响应。")
        }
        let code = (payload["code"] as? NSNumber)?.intValue ?? -1
        if code != 0 {
            let message = (payload["message"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
            throw CapCutError(message.isEmpty ? "服务返回错误码 \(code)。" : message)
        }
        return payload
    }

    private static func isTransient(_ response: HTTPResponse) -> Bool {
        response.status == 0 || response.status >= 500
    }

    private static func sleepShort() async {
        try? await Task.sleep(nanoseconds: 800_000_000)
    }

    private static func fileMime(_ path: String) -> String {
        switch URL(fileURLWithPath: path).pathExtension.lowercased() {
        case "mp3": return "audio/mpeg"
        case "wav": return "audio/wav"
        case "m4a": return "audio/mp4"
        case "aac": return "audio/aac"
        case "mp4", "m4v": return "video/mp4"
        case "mov": return "video/quicktime"
        case "ts": return "video/mp2t"
        case "flv": return "video/x-flv"
        default: return "application/octet-stream"
        }
    }

    private static func uploadName(_ path: String) -> String {
        let ext = URL(fileURLWithPath: path).pathExtension.lowercased()
        if ext.isEmpty || ext.count > 5 { return "upload.bin" }
        return "upload.\(ext)"
    }

    static func uploadFile(path: String, apiKey: String) async throws -> String {
        guard FileManager.default.fileExists(atPath: path) else {
            throw CapCutError("待上传文件不存在：\(path)")
        }
        let file = HTTP.UploadFile(
            path: path,
            fieldName: "file",
            fileName: uploadName(path),
            mimeType: fileMime(path)
        )
        var response: HTTPResponse?
        var result: HTTPResponse?
        for attempt in 0..<2 {
            let current = await HTTP.postMultipart(
                url: endpoint("upload_file"),
                fields: [("apiKey", apiKey)],
                file: file,
                timeout: 15 * 60
            )
            response = current
            result = current
            if !isTransient(current) { break }
            if attempt == 0 { await sleepShort() }
        }
        guard let final = result else {
            throw CapCutError(response?.error ?? "上传失败")
        }
        let payload = try checkEnvelope(final)
        let remoteUrl = (payload["url"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
        if remoteUrl.isEmpty { throw CapCutError("上传成功但未返回文件 URL。") }
        return remoteUrl
    }

    private static func draftId(from draftUrl: String) -> String {
        guard let components = URLComponents(string: draftUrl),
              let value = components.queryItems?.first(where: { $0.name == "draft_id" })?.value else {
            return ""
        }
        return value
    }

    static func createDraft(width: Int, height: Int) async throws -> (draftUrl: String, draftId: String) {
        let payload: [String: Any] = ["width": max(1, width), "height": max(1, height)]
        var result: HTTPResponse?
        for attempt in 0..<2 {
            let response = await HTTP.postJson(url: endpoint("create_draft"), payload: payload, timeout: 60)
            result = response
            if !isTransient(response) { break }
            if attempt == 0 { await sleepShort() }
        }
        guard let response = result else { throw CapCutError("创建草稿失败。") }
        let json = try checkEnvelope(response)
        let draftUrl = json["draft_url"] as? String ?? ""
        let draftId = draftId(from: draftUrl)
        if draftUrl.isEmpty || draftId.isEmpty {
            throw CapCutError("创建草稿成功但未返回有效 draft_url。")
        }
        return (draftUrl, draftId)
    }

    private static func compactJson(_ value: Any) -> String {
        guard let data = try? JSONSerialization.data(withJSONObject: value),
              let text = String(data: data, encoding: .utf8) else { return "[]" }
        return text
    }

    static func addVideos(draftUrl: String, videos: [CapCutVideoInfo], scaleX: Double = 1.0, scaleY: Double = 1.0) async throws {
        if videos.isEmpty { throw CapCutError("没有可添加到草稿的视频片段。") }
        let infos: [[String: Any]] = videos.map { video in
            [
                "video_url": video.url,
                "start": video.startUs,
                "end": video.endUs
            ]
        }
        let payload: [String: Any] = [
            "draft_url": draftUrl,
            "video_infos": compactJson(infos),
            "scale_x": scaleX,
            "scale_y": scaleY
        ]
        var result: HTTPResponse?
        for attempt in 0..<2 {
            let response = await HTTP.postJson(url: endpoint("add_videos"), payload: payload, timeout: 120)
            result = response
            if !isTransient(response) { break }
            if attempt == 0 { await sleepShort() }
        }
        guard let response = result else { throw CapCutError("写入视频失败。") }
        _ = try checkEnvelope(response)
    }

    static func addCaptions(draftUrl: String, captions: [CapCutCaptionInfo], style: CapCutCaptionStyle) async throws {
        var infos: [[String: Any]] = []
        for caption in captions {
            let text = caption.text.trimmingCharacters(in: .whitespacesAndNewlines)
            if text.isEmpty || caption.endUs <= caption.startUs { continue }
            var info: [String: Any] = [
                "start": caption.startUs,
                "end": caption.endUs,
                "text": text
            ]
            if !style.inAnimation.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
                info["in_animation"] = style.inAnimation
            }
            infos.append(info)
        }
        if infos.isEmpty { return }
        var payload: [String: Any] = [
            "draft_url": draftUrl,
            "captions": compactJson(infos),
            "text_color": style.textColor,
            "font_size": style.fontSize,
            "transform_x": style.transformX,
            "transform_y": style.transformY
        ]
        if !style.borderColor.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
            payload["border_color"] = style.borderColor
        }
        if !style.font.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
            payload["font"] = style.font
        }
        var result: HTTPResponse?
        for attempt in 0..<2 {
            let response = await HTTP.postJson(url: endpoint("add_captions"), payload: payload, timeout: 120)
            result = response
            if !isTransient(response) { break }
            if attempt == 0 { await sleepShort() }
        }
        guard let response = result else { throw CapCutError("写入字幕失败。") }
        _ = try checkEnvelope(response)
    }

    static func genVideo(draftUrl: String, apiKey: String) async throws {
        if draftUrl.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
            throw CapCutError("草稿地址为空，无法导出成片。")
        }
        if apiKey.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
            throw CapCutError("尚未配置 API 密钥，无法导出成片。")
        }
        let payload: [String: Any] = ["apiKey": apiKey.trimmingCharacters(in: .whitespacesAndNewlines), "draft_url": draftUrl]
        let response = await HTTP.postJson(url: endpoint("gen_video"), payload: payload, timeout: 60)
        _ = try checkEnvelope(response)
    }

    static func genVideoStatus(draftUrl: String) async throws -> CapCutVideoStatus {
        if draftUrl.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
            throw CapCutError("草稿地址为空，无法查询成片状态。")
        }
        let response = await HTTP.postJson(url: endpoint("gen_video_status"), payload: ["draft_url": draftUrl], timeout: 60)
        let json = try checkEnvelope(response)
        let status = (json["status"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        let rawProgress = (json["progress"] as? NSNumber)?.intValue ?? 0
        let progress = min(100, max(0, rawProgress))
        let videoUrl = (json["video_url"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
        var errorMessage = (json["error_message"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
        if errorMessage.isEmpty {
            errorMessage = (json["message"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
        }
        return CapCutVideoStatus(status: status, progress: progress, videoUrl: videoUrl, errorMessage: errorMessage)
    }

    static func awaitVideo(draftUrl: String, onStatus: @escaping (Int) -> Void) async throws -> String {
        for poll in 0..<600 {
            if Task.isCancelled { throw CancellationError() }
            let waitNanos: UInt64 = poll == 0 ? 1_500_000_000 : 3_000_000_000
            try await Task.sleep(nanoseconds: waitNanos)
            if Task.isCancelled { throw CancellationError() }
            let status = try await genVideoStatus(draftUrl: draftUrl)
            switch status.status {
            case "completed":
                if status.videoUrl.isEmpty {
                    throw CapCutError("云端合成完成，但未返回成片地址。")
                }
                return status.videoUrl
            case "failed":
                throw CapCutError(status.errorMessage.isEmpty ? "云端合成失败" : status.errorMessage)
            case "pending", "processing", "":
                onStatus(status.progress)
            default:
                throw CapCutError("云端合成返回未知状态：\(status.status)")
            }
        }
        throw CapCutError("云端合成超时，请稍后重试。")
    }

    static func downloadVideo(url: String, dest: URL, onProgress: ((Int64, Int64) -> Void)? = nil) async throws {
        do {
            try await HTTP.download(url: url, to: dest, timeout: 60, onProgress: onProgress)
        } catch is CancellationError {
            throw CancellationError()
        } catch {
            throw CapCutError("成片下载失败：\(error.localizedDescription)")
        }
    }
}
