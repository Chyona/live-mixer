import Foundation

enum StreamKind {
    case directFile
    case hls
    case flv
}

struct ResolvedStream {
    let url: String
    let kind: StreamKind
    let headers: [String: String]
    let title: String?
    let fileExtension: String
}

final class ResolveError: LMError {}

enum LinkResolver {
    private static let pageLimit = 16 * 1024 * 1024
    private static let apiLimit = 2 * 1024 * 1024

    static func linkTitle(_ value: String) -> String {
        let trimmed = value.trimmingCharacters(in: .whitespacesAndNewlines)
        let stripped = trimmed.replacingOccurrences(
            of: "^https?://",
            with: "",
            options: [.regularExpression, .caseInsensitive]
        )
        return String(stripped.prefix(32))
    }

    static func normalizeInput(_ raw: String) -> String {
        let value = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        if value.range(of: "^\\d{4,20}$", options: .regularExpression) != nil {
            return "https://live.douyin.com/\(value)"
        }
        if value.range(of: "^(https?|rtmp|rtmps|rtsp)://", options: [.regularExpression, .caseInsensitive]) != nil {
            return value
        }
        if value.contains(".") && !value.contains(" ") {
            let host = (value.split(separator: "/").first.map(String.init) ?? "").lowercased()
            let scheme = host.hasSuffix("douyin.com") || host.hasSuffix("kuaishou.com") ||
                host.hasSuffix("bilibili.com") || host.hasSuffix("b23.tv") ||
                host.hasSuffix("weixin.qq.com") || host.hasSuffix("jcaigc.cn") ? "https://" : "http://"
            return scheme + value
        }
        return value
    }

    static func resolve(_ rawInput: String) async throws -> ResolvedStream {
        let input = normalizeInput(rawInput)
        guard let url = URL(string: input), let scheme = url.scheme?.lowercased() else {
            throw ResolveError("不支持的直播地址格式")
        }
        if scheme == "rtmp" || scheme == "rtmps" || scheme == "rtsp" {
            throw ResolveError("移动端暂不支持 RTMP/RTSP 直播录制，请使用 HLS 或 MP4 链接")
        }
        if scheme != "http" && scheme != "https" {
            throw ResolveError("不支持的直播地址格式")
        }
        let host = (url.host ?? "").lowercased()
        let path = url.path.lowercased()
        if host == "live.douyin.com" || host == "v.douyin.com" {
            return try await resolveDouyin(input)
        }
        if host == "channels.weixin.qq.com" && (path.hasSuffix("/pages/live") || path.contains("/pages/live/")) {
            return try await resolveWechatChannels(input)
        }
        if host == "live.kuaishou.com" || host == "v.kuaishou.com" {
            return try await resolveKuaishou(input)
        }
        if host == "live.bilibili.com" || host == "b23.tv" {
            return try await resolveBilibili(input)
        }
        return try await resolveDirect(input)
    }

    // MARK: - Helpers

    private static func jsonObjectAt(_ text: String, start: Int, chars: [Character]) -> String {
        var depth = 0
        var inString = false
        var index = start
        while index < chars.count {
            let ch = chars[index]
            if inString {
                if ch == "\\" {
                    index += 1
                } else if ch == "\"" {
                    inString = false
                }
                index += 1
                continue
            }
            if ch == "\"" {
                inString = true
            } else if ch == "{" {
                depth += 1
            } else if ch == "}" {
                depth -= 1
                if depth == 0 {
                    return String(chars[start...index])
                }
            }
            index += 1
        }
        _ = text
        return ""
    }

    private static func jsonObjectAtKey(_ text: String, key: String, from: Int = 0) -> (String, Int) {
        let chars = Array(text)
        let needle = Array("\"\(key)\":")
        guard needle.count > 0, chars.count >= needle.count else { return ("", -1) }
        var searchFrom = max(0, from)
        while searchFrom + needle.count <= chars.count {
            var found = -1
            var i = searchFrom
            while i + needle.count <= chars.count {
                var match = true
                for j in 0..<needle.count where chars[i + j] != needle[j] {
                    match = false
                    break
                }
                if match {
                    found = i
                    break
                }
                i += 1
            }
            if found < 0 { return ("", -1) }
            searchFrom = found + needle.count
            var bracePos = searchFrom
            while bracePos < chars.count && chars[bracePos].isWhitespace { bracePos += 1 }
            if bracePos >= chars.count || chars[bracePos] != "{" { continue }
            let obj = jsonObjectAt(text, start: bracePos, chars: chars)
            if !obj.isEmpty {
                return (obj, found)
            }
        }
        return ("", -1)
    }

    private static func jsonObject(_ text: String) -> [String: Any]? {
        guard let data = text.data(using: .utf8),
              let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            return nil
        }
        return obj
    }

    private static func intValue(_ value: Any?) -> Int {
        if let number = value as? NSNumber { return number.intValue }
        if let string = value as? String { return Int(string) ?? 0 }
        return 0
    }

    private static func longValue(_ value: Any?) -> Int64 {
        if let number = value as? NSNumber { return number.int64Value }
        if let string = value as? String { return Int64(string) ?? 0 }
        return 0
    }

    private static func ensureStreamReachable(
        streamUrl: String,
        headers: [String: String],
        label: String
    ) async throws {
        let probe = await HTTP.probe(url: streamUrl, headers: headers, timeout: 8)
        if probe.status == 0 {
            throw ResolveError("\(label)直播间流无法连接：\(probe.error ?? "网络错误")")
        }
        if probe.status == 403 {
            throw ResolveError("\(label)直播间流拒绝访问（HTTP 403，可能已下播或链接已失效）")
        }
        if probe.status >= 400 {
            throw ResolveError("\(label)直播间流不可用（HTTP \(probe.status)，可能已下播）")
        }
        if !(200...299).contains(probe.status) {
            throw ResolveError("\(label)直播间流无法连接（HTTP \(probe.status)）")
        }
    }

    private static func directExt(_ path: String) -> String {
        if path.hasSuffix(".m4v") { return "m4v" }
        if path.hasSuffix(".mov") { return "mov" }
        return "mp4"
    }

    // MARK: - Direct URL

    private static func resolveDirect(_ input: String) async throws -> ResolvedStream {
        var headers = ["User-Agent": "LiveMixStudio/1.0", "Accept": "*/*"]
        headers["Range"] = "bytes=0-8191"
        let probe = await HTTP.probe(url: input, headers: headers, timeout: 8, readMax: 8192)
        var baseHeaders = ["User-Agent": "LiveMixStudio/1.0", "Accept": "*/*"]
        baseHeaders.removeValue(forKey: "Range")
        if probe.status == 0 {
            let path = (URL(string: input)?.path ?? "").lowercased()
            if path.hasSuffix(".mp4") || path.hasSuffix(".m4v") || path.hasSuffix(".mov") {
                return ResolvedStream(url: input, kind: .directFile, headers: baseHeaders, title: linkTitle(input), fileExtension: directExt(path))
            }
            if path.hasSuffix(".m3u8") {
                return ResolvedStream(url: input, kind: .hls, headers: baseHeaders, title: linkTitle(input), fileExtension: "ts")
            }
            throw ResolveError("无法连接直播源：\(probe.error ?? "网络错误")")
        }
        if probe.status >= 400 {
            throw ResolveError("直播源不可用（HTTP \(probe.status)）")
        }
        let finalUrl = probe.finalURL?.absoluteString ?? input
        let path = (probe.finalURL?.path ?? "").lowercased()
        let contentType = probe.contentType
        let prefixText = (String(data: probe.bytes, encoding: .utf8) ?? "")
            .replacingOccurrences(of: "\u{FEFF}", with: "")
            .trimmingCharacters(in: .whitespacesAndNewlines)
        let isHls = contentType.contains("mpegurl") || contentType.contains("m3u8") || prefixText.hasPrefix("#EXTM3U")
        var isDirect = contentType.hasPrefix("video/mp4") || contentType.hasPrefix("video/quicktime") ||
            contentType.hasPrefix("application/mp4") || contentType.hasPrefix("video/x-m4v")
        if !isDirect && probe.bytes.count >= 12 {
            let ftyp = probe.bytes.subdata(in: 4..<8)
            if String(data: ftyp, encoding: .ascii) == "ftyp" { isDirect = true }
        }
        if isHls {
            return ResolvedStream(url: finalUrl, kind: .hls, headers: baseHeaders, title: linkTitle(input), fileExtension: "ts")
        }
        if isDirect || path.hasSuffix(".mp4") || path.hasSuffix(".m4v") || path.hasSuffix(".mov") {
            return ResolvedStream(url: finalUrl, kind: .directFile, headers: baseHeaders, title: linkTitle(input), fileExtension: directExt(path))
        }
        return ResolvedStream(url: finalUrl, kind: .flv, headers: baseHeaders, title: linkTitle(input), fileExtension: "flv")
    }

    // MARK: - Douyin

    private static func resolveDouyin(_ input: String) async throws -> ResolvedStream {
        let pageHeaders = [
            "User-Agent": HTTP.browserUA,
            "Accept": "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8",
            "Accept-Language": "zh-CN,zh;q=0.9",
            "Referer": "https://live.douyin.com/"
        ]
        let response = await HTTP.request(url: input, headers: pageHeaders, timeout: 25, maxBytes: pageLimit)
        if response.status == 0 && response.data.isEmpty {
            throw ResolveError("抖音直播间解析失败：\(response.error ?? "网络错误")")
        }
        if response.status >= 400 {
            throw ResolveError("抖音直播间解析失败：页面返回 HTTP \(response.status)（房间不存在或链接已失效）。")
        }
        let finalUrl = response.finalURL?.absoluteString ?? input
        guard let parsed = URL(string: finalUrl), (parsed.host ?? "").lowercased() == "live.douyin.com" else {
            throw ResolveError("抖音直播间解析失败：该链接不是有效的抖音直播间地址。")
        }
        guard let roomId = firstGroup(parsed.path, pattern: "^/(\\d+)") else {
            throw ResolveError("抖音直播间解析失败：无法从链接中识别直播间号。")
        }
        let html = response.text.replacingOccurrences(of: "\\\"", with: "\"")
        var streamUrl = pullUrlMap(html, key: "hls_pull_url_map").url
        var kind: StreamKind = .hls
        if streamUrl.isEmpty,
           let match = firstGroup(html, pattern: "\"hls_pull_url\"\\s*:\\s*\"([^\"]+)\"") {
            streamUrl = douyinDecodeUrl(match)
        }
        if streamUrl.isEmpty,
           let match = firstGroup(html, pattern: "https?://[^\"]*\\.m3u8[^\"]*") {
            streamUrl = douyinDecodeUrl(match)
        }
        if streamUrl.isEmpty {
            let flv = pullUrlMap(html, key: "flv_pull_url").url
            if !flv.isEmpty {
                streamUrl = flv
                kind = .flv
            }
        }
        if streamUrl.isEmpty {
            throw ResolveError("抖音直播间解析失败：未找到直播流，可能未开播、已下播，或该直播需要登录才能观看。")
        }
        let probeHeaders = [
            "User-Agent": HTTP.browserUA,
            "Accept": "*/*",
            "Range": "bytes=0-4095",
            "Referer": "https://live.douyin.com/"
        ]
        try await ensureStreamReachable(streamUrl: streamUrl, headers: probeHeaders, label: "抖音")
        let recordHeaders = ["User-Agent": HTTP.browserUA, "Accept": "*/*", "Referer": "https://live.douyin.com/"]
        return ResolvedStream(
            url: streamUrl,
            kind: kind,
            headers: recordHeaders,
            title: "抖音直播 \(roomId)",
            fileExtension: kind == .hls ? "ts" : "flv"
        )
    }

    private static func firstGroup(_ text: String, pattern: String) -> String? {
        guard let regex = try? NSRegularExpression(pattern: pattern, options: [.caseInsensitive]) else {
            return nil
        }
        let range = NSRange(text.startIndex..<text.endIndex, in: text)
        guard let match = regex.firstMatch(in: text, options: [], range: range) else { return nil }
        if match.numberOfRanges > 1, let r = Range(match.range(at: 1), in: text) {
            return String(text[r])
        }
        if let r = Range(match.range, in: text) {
            return String(text[r])
        }
        return nil
    }

    private static func douyinDecodeUrl(_ url: String) -> String {
        url.replacingOccurrences(of: "\\u0026", with: "&")
            .replacingOccurrences(of: "\\u002F", with: "/")
            .replacingOccurrences(of: "\\u003D", with: "=")
            .replacingOccurrences(of: "\\/", with: "/")
    }

    private static func pullUrlMap(_ html: String, key: String) -> (url: String, found: Bool) {
        let chars = Array(html)
        let needle = Array("\"\(key)\":")
        var from = 0
        while from + needle.count <= chars.count {
            var found = -1
            var i = from
            while i + needle.count <= chars.count {
                var match = true
                for j in 0..<needle.count where chars[i + j] != needle[j] {
                    match = false
                    break
                }
                if match {
                    found = i
                    break
                }
                i += 1
            }
            if found < 0 { return ("", false) }
            from = found + needle.count
            var bracePos = from
            while bracePos < chars.count && chars[bracePos].isWhitespace { bracePos += 1 }
            if bracePos >= chars.count || chars[bracePos] != "{" { continue }
            let objectText = jsonObjectAt(html, start: bracePos, chars: chars)
            guard let obj = jsonObject(objectText) else { continue }
            let url = qualityUrl(obj)
            if !url.isEmpty { return (url, true) }
        }
        return ("", false)
    }

    private static func qualityUrl(_ urls: [String: Any]) -> String {
        for quality in ["HD1", "FULL_HD1", "SD1", "SD2"] {
            if let url = urls[quality] as? String, url.lowercased().hasPrefix("http") {
                return url
            }
        }
        for (_, value) in urls {
            if let url = value as? String, url.lowercased().hasPrefix("http") {
                return url
            }
        }
        return ""
    }

    // MARK: - WeChat Channels

    private static func resolveWechatChannels(_ input: String) async throws -> ResolvedStream {
        guard let components = URLComponents(string: input) else {
            throw ResolveError("视频号直播间解析失败：链接格式无效。")
        }
        let exportId = components.queryItems?.first(where: { $0.name == "eid" })?.value?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        let shortUri = components.queryItems?.first(where: { $0.name == "id" })?.value?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        if exportId.isEmpty && shortUri.isEmpty {
            throw ResolveError("视频号直播间解析失败：链接缺少直播间参数。")
        }
        var payload: [String: Any] = ["baseReq": [String: Any](), "needQrcodeUrl": false]
        if !exportId.isEmpty { payload["exportId"] = exportId }
        if !shortUri.isEmpty { payload["shortUri"] = shortUri }
        let response = await HTTP.postJson(
            url: "https://channels.weixin.qq.com/finder-preview/api/live/get_live_info",
            payload: payload,
            bearer: nil,
            timeout: 20,
            maxBytes: apiLimit
        )
        if response.status == 0 {
            throw ResolveError("视频号直播间解析失败：\(response.error ?? "网络错误")")
        }
        if response.status >= 400 {
            throw ResolveError("视频号直播间解析失败：接口返回 HTTP \(response.status)（链接可能已失效）。")
        }
        guard let root = response.jsonObject() else {
            throw ResolveError("视频号直播间解析失败：直播信息格式异常。")
        }
        let errCode = intValue(root["errCode"])
        var errMsg = (root["errMsg"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
        if errMsg.isEmpty {
            errMsg = ((root["error"] as? [String: Any])?["message"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
        }
        if errCode != 0 {
            throw ResolveError("视频号直播间解析失败：\(errMsg.isEmpty ? "接口返回错误。" : errMsg)")
        }
        let liveInfo = (root["data"] as? [String: Any])?["liveInfo"] as? [String: Any]
        guard let liveInfo, !liveInfo.isEmpty else {
            throw ResolveError("视频号直播间解析失败：\(errMsg.isEmpty ? "未获取到直播信息，可能未开播、已下播，或链接已失效。" : "\(errMsg)（链接可能已失效）")")
        }
        if (liveInfo["noPermission"] as? NSNumber)?.boolValue == true {
            let wording = (liveInfo["noPermissionWording"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
            throw ResolveError("视频号直播间解析失败：\(wording.isEmpty ? "无观看权限。" : wording)")
        }
        let liveStatus = intValue(liveInfo["liveStatus"])
        if liveStatus == 2 { throw ResolveError("视频号直播间解析失败：直播已结束。") }
        if liveStatus != 1 { throw ResolveError("视频号直播间解析失败：当前未开播。") }
        var streamUrl = ((liveInfo["hlsStreamInfo"] as? [String: Any])?["liveCdnUrl"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
        var kind: StreamKind = .hls
        if streamUrl.isEmpty {
            streamUrl = ((liveInfo["flvStreamInfo"] as? [String: Any])?["liveCdnUrl"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
            if !streamUrl.isEmpty { kind = .flv }
        }
        if streamUrl.isEmpty {
            throw ResolveError("视频号直播间解析失败：暂未找到可用直播流。")
        }
        streamUrl = preferHttps(streamUrl)
        let probeHeaders = [
            "User-Agent": HTTP.browserUA,
            "Accept": "*/*",
            "Range": "bytes=0-4095",
            "Referer": "https://channels.weixin.qq.com/"
        ]
        try await ensureStreamReachable(streamUrl: streamUrl, headers: probeHeaders, label: "视频号")
        let authorName = ((liveInfo["authorInfo"] as? [String: Any])?["nickname"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
        return ResolvedStream(
            url: streamUrl,
            kind: kind,
            headers: ["User-Agent": HTTP.browserUA, "Accept": "*/*", "Referer": "https://channels.weixin.qq.com/"],
            title: authorName.isEmpty ? linkTitle(input) : "视频号直播 \(authorName)",
            fileExtension: kind == .hls ? "ts" : "flv"
        )
    }

    private static func preferHttps(_ url: String) -> String {
        if url.lowercased().hasPrefix("http://") {
            return "https://" + url.dropFirst(7)
        }
        return url
    }

    // MARK: - Kuaishou

    private static func resolveKuaishou(_ input: String) async throws -> ResolvedStream {
        let headers = [
            "User-Agent": HTTP.browserUA,
            "Accept": "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8",
            "Accept-Language": "zh-CN,zh;q=0.9",
            "Referer": "https://live.kuaishou.com/"
        ]
        let response = await HTTP.request(url: input, headers: headers, timeout: 25, maxBytes: pageLimit)
        if response.status == 0 && response.data.isEmpty {
            throw ResolveError("快手直播间解析失败：\(response.error ?? "网络错误")")
        }
        if response.status >= 400 {
            throw ResolveError("快手直播间解析失败：页面返回 HTTP \(response.status)（链接可能已失效）。")
        }
        let html = response.text
        var live = false
        var knownLiveState = false
        if let range = html.range(of: "\"isLiving\":") {
            let tail = html[range.upperBound...].drop(while: { $0.isWhitespace })
            if tail.hasPrefix("true") {
                live = true
                knownLiveState = true
            } else if tail.hasPrefix("false") {
                knownLiveState = true
            }
        }
        let (liveText, liveKeyPos) = jsonObjectAtKey(html, key: "liveStream")
        let (errorText, _) = jsonObjectAtKey(html, key: "errorType", from: max(0, liveKeyPos))
        var errorType = 0
        var errorTitle = ""
        if let errorObj = jsonObject(errorText) {
            errorType = intValue(errorObj["type"])
            errorTitle = (errorObj["title"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
        }
        if errorType == 2 || errorTitle.contains("请求过快") {
            throw ResolveError("快手直播间解析失败：请求过快，请稍后重试。")
        }
        if liveText.isEmpty {
            if knownLiveState && !live {
                throw ResolveError("快手直播间解析失败：当前未开播或直播已结束。")
            }
            throw ResolveError("快手直播间解析失败：未找到直播流，可能未开播、已下播，或链接已失效。")
        }
        guard let liveStream = jsonObject(liveText) else {
            throw ResolveError("快手直播间解析失败：直播信息格式异常。")
        }
        let (authorText, _) = jsonObjectAtKey(html, key: "author", from: max(0, liveKeyPos))
        let authorName = ((jsonObject(authorText)?["name"] as? String) ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
        let playUrls = liveStream["playUrls"] as? [String: Any] ?? [:]
        let h264 = playUrls["h264"] as? [String: Any] ?? [:]
        var streamUrl = httpsUrl(h264["hlsPlayUrl"] as? String ?? "")
        var kind: StreamKind = .hls
        if streamUrl.isEmpty {
            streamUrl = httpsUrl(liveStream["hlsPlayUrl"] as? String ?? "")
        }
        if streamUrl.isEmpty {
            let flv = kuaishouFlvUrl(h264)
            if !flv.isEmpty {
                streamUrl = preferHttps(flv)
                kind = .flv
            }
        }
        if streamUrl.isEmpty {
            let hevcFlv = kuaishouFlvUrl(playUrls["hevc"] as? [String: Any] ?? [:])
            if !hevcFlv.isEmpty {
                streamUrl = preferHttps(hevcFlv)
                kind = .flv
            }
        }
        if streamUrl.isEmpty {
            throw ResolveError("快手直播间解析失败：暂未找到可用直播流，可能主播尚未推流。")
        }
        let probeHeaders = [
            "User-Agent": HTTP.browserUA,
            "Accept": "*/*",
            "Range": "bytes=0-4095",
            "Referer": "https://live.kuaishou.com/"
        ]
        try await ensureStreamReachable(streamUrl: streamUrl, headers: probeHeaders, label: "快手")
        return ResolvedStream(
            url: streamUrl,
            kind: kind,
            headers: ["User-Agent": HTTP.browserUA, "Accept": "*/*", "Referer": "https://live.kuaishou.com/"],
            title: authorName.isEmpty ? linkTitle(input) : "快手直播 \(authorName)",
            fileExtension: kind == .hls ? "ts" : "flv"
        )
    }

    private static func httpsUrl(_ value: String) -> String {
        let trimmed = value.trimmingCharacters(in: .whitespacesAndNewlines)
        if trimmed.lowercased().hasPrefix("http") {
            return preferHttps(trimmed)
        }
        return ""
    }

    private static func kuaishouFlvUrl(_ quality: [String: Any]) -> String {
        for key in ["flvPlayUrl", "playUrl"] {
            let url = (quality[key] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
            if url.lowercased().hasPrefix("http") { return url }
        }
        let reps = ((quality["adaptationSet"] as? [String: Any])?["representation"] as? [[String: Any]]) ?? []
        var bestUrl = ""
        var bestBitrate = -1
        var bestHidden = true
        for rep in reps {
            let url = (rep["url"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
            if !url.lowercased().hasPrefix("http") { continue }
            let hidden = (rep["hidden"] as? NSNumber)?.boolValue ?? false
            let bitrate = intValue(rep["bitrate"])
            let better = bestUrl.isEmpty || (bestHidden && !hidden) || (bestHidden == hidden && bitrate > bestBitrate)
            if better {
                bestUrl = url
                bestBitrate = bitrate
                bestHidden = hidden
            }
        }
        return bestUrl
    }

    // MARK: - Bilibili

    private static func resolveBilibili(_ input: String) async throws -> ResolvedStream {
        var roomId = bilibiliRoomId(input)
        if roomId.isEmpty {
            let pageHeaders = [
                "User-Agent": HTTP.browserUA,
                "Accept": "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8",
                "Accept-Language": "zh-CN,zh;q=0.9",
                "Referer": "https://live.bilibili.com/"
            ]
            let page = await HTTP.request(url: input, headers: pageHeaders, timeout: 20, maxBytes: apiLimit)
            if page.status == 0 { throw ResolveError("B站直播间解析失败：\(page.error ?? "网络错误")") }
            if page.status >= 400 { throw ResolveError("B站直播间解析失败：页面返回 HTTP \(page.status)（链接可能已失效）。") }
            let finalUrl = page.finalURL?.absoluteString ?? input
            guard let parsed = URL(string: finalUrl), (parsed.host ?? "").lowercased() == "live.bilibili.com" else {
                throw ResolveError("B站直播间解析失败：该链接不是有效的B站直播间地址。")
            }
            roomId = bilibiliRoomId(finalUrl)
            if roomId.isEmpty { throw ResolveError("B站直播间解析失败：无法从链接中识别直播间号。") }
        }
        let apiHeaders = [
            "User-Agent": HTTP.browserUA,
            "Accept": "application/json, text/plain, */*",
            "Accept-Language": "zh-CN,zh;q=0.9",
            "Referer": "https://live.bilibili.com/"
        ]
        let infoResp = await HTTP.getJson(
            url: "https://api.live.bilibili.com/room/v1/Room/get_info?room_id=\(roomId)",
            headers: apiHeaders,
            timeout: 20,
            maxBytes: apiLimit
        )
        if infoResp.status == 0 { throw ResolveError("B站直播间解析失败：\(infoResp.error ?? "网络错误")") }
        if infoResp.status >= 400 { throw ResolveError("B站直播间解析失败：接口返回 HTTP \(infoResp.status)（链接可能已失效）。") }
        guard let infoRoot = infoResp.jsonObject() else {
            throw ResolveError("B站直播间解析失败：直播间信息格式异常。")
        }
        if intValue(infoRoot["code"]) != 0 {
            let message = ((infoRoot["msg"] as? String ?? "").isEmpty ? (infoRoot["message"] as? String ?? "") : (infoRoot["msg"] as? String ?? "")).trimmingCharacters(in: .whitespacesAndNewlines)
            throw ResolveError("B站直播间解析失败：\(message.isEmpty ? "接口返回错误。" : message)")
        }
        guard let infoData = infoRoot["data"] as? [String: Any], !infoData.isEmpty else {
            throw ResolveError("B站直播间解析失败：未获取到直播间信息，可能房间不存在或链接已失效。")
        }
        let realRoomId = longValue(infoData["room_id"])
        if realRoomId > 0 { roomId = String(realRoomId) }
        let roomTitle = (infoData["title"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
        if intValue(infoData["live_status"]) != 1 {
            throw ResolveError("B站直播间解析失败：当前未开播或直播已结束。")
        }
        let playUrl = "https://api.live.bilibili.com/xlive/web-room/v2/index/getRoomPlayInfo?room_id=\(roomId)&protocol=0,1&format=0,1,2&codec=0,1&qn=10000&platform=web&ptype=8&dolby=5&panorama=1"
        let playResp = await HTTP.getJson(url: playUrl, headers: apiHeaders, timeout: 20, maxBytes: apiLimit)
        if playResp.status == 0 { throw ResolveError("B站直播间解析失败：\(playResp.error ?? "网络错误")") }
        if playResp.status >= 400 { throw ResolveError("B站直播间解析失败：接口返回 HTTP \(playResp.status)（链接可能已失效）。") }
        guard let playRoot = playResp.jsonObject() else {
            throw ResolveError("B站直播间解析失败：播放地址格式异常。")
        }
        if intValue(playRoot["code"]) != 0 {
            let message = ((playRoot["msg"] as? String ?? "").isEmpty ? (playRoot["message"] as? String ?? "") : (playRoot["msg"] as? String ?? "")).trimmingCharacters(in: .whitespacesAndNewlines)
            throw ResolveError("B站直播间解析失败：\(message.isEmpty ? "接口返回错误。" : message)")
        }
        guard let playData = playRoot["data"] as? [String: Any], !playData.isEmpty else {
            throw ResolveError("B站直播间解析失败：未获取到播放地址，可能链接已失效。")
        }
        if intValue(playData["live_status"]) != 1 {
            throw ResolveError("B站直播间解析失败：当前未开播或直播已结束。")
        }
        guard let stream = bilibiliStreamFromPlayInfo(playData) else {
            throw ResolveError("B站直播间解析失败：暂未找到可用直播流，可能主播尚未推流。")
        }
        let probeHeaders = [
            "User-Agent": HTTP.browserUA,
            "Accept": "*/*",
            "Range": "bytes=0-4095",
            "Referer": "https://live.bilibili.com/"
        ]
        try await ensureStreamReachable(streamUrl: stream.url, headers: probeHeaders, label: "B站")
        return ResolvedStream(
            url: stream.url,
            kind: stream.kind,
            headers: ["User-Agent": HTTP.browserUA, "Accept": "*/*", "Referer": "https://live.bilibili.com/"],
            title: roomTitle.isEmpty ? "B站直播 \(roomId)" : roomTitle,
            fileExtension: stream.kind == .hls ? "ts" : "flv"
        )
    }

    private static func bilibiliRoomId(_ url: String) -> String {
        guard let parsed = URL(string: url) else { return "" }
        return firstGroup(parsed.path, pattern: "^/(?:h5/|blanc/)?(\\d+)(?:/|$)") ?? ""
    }

    private static func bilibiliCodecObject(
        _ streams: [[String: Any]],
        protocolName: String,
        formatName: String,
        codecName: String
    ) -> [String: Any]? {
        for stream in streams {
            if (stream["protocol_name"] as? String) != protocolName { continue }
            let formats = stream["format"] as? [[String: Any]] ?? []
            for format in formats {
                if (format["format_name"] as? String) != formatName { continue }
                let codecs = format["codec"] as? [[String: Any]] ?? []
                for codec in codecs {
                    if (codec["codec_name"] as? String) == codecName {
                        return codec
                    }
                }
            }
        }
        return nil
    }

    private static func bilibiliStreamUrl(_ codec: [String: Any]) -> String {
        let baseUrl = (codec["base_url"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
        let urlInfos = codec["url_info"] as? [[String: Any]] ?? []
        for info in urlInfos {
            var host = (info["host"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
            let extra = (info["extra"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
            if host.isEmpty { continue }
            if host.hasPrefix("//") { host = "https:" + host }
            var url: String
            if baseUrl.lowercased().hasPrefix("http") {
                url = baseUrl
            } else if baseUrl.hasPrefix("/") {
                url = host + baseUrl
            } else if !baseUrl.isEmpty {
                url = host + "/" + baseUrl
            } else {
                url = host
            }
            if !extra.isEmpty {
                if url.hasSuffix("?") || url.hasSuffix("&") {
                    url += extra
                } else if url.contains("?") {
                    url += "&" + extra
                } else {
                    url += "?" + extra
                }
            }
            if url.lowercased().hasPrefix("http") { return url }
        }
        return ""
    }

    private static func bilibiliStreamFromPlayInfo(_ data: [String: Any]) -> (url: String, kind: StreamKind)? {
        guard let playurl = (data["playurl_info"] as? [String: Any])?["playurl"] as? [String: Any],
              let streams = playurl["stream"] as? [[String: Any]] else {
            return nil
        }
        let candidates: [(String, String, String, StreamKind)] = [
            ("http_hls", "ts", "avc", .hls),
            ("http_hls", "fmp4", "avc", .hls),
            ("http_stream", "flv", "avc", .flv),
            ("http_hls", "ts", "hevc", .hls),
            ("http_stream", "flv", "hevc", .flv)
        ]
        for (proto, format, codec, kind) in candidates {
            guard let codecObj = bilibiliCodecObject(streams, protocolName: proto, formatName: format, codecName: codec) else {
                continue
            }
            let url = bilibiliStreamUrl(codecObj)
            if !url.isEmpty { return (url, kind) }
        }
        return nil
    }
}
