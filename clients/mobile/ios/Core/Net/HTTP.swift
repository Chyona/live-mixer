import Foundation

class LMError: LocalizedError {
    let message: String

    init(_ message: String) {
        self.message = message
    }

    var errorDescription: String? { message }
}

struct HTTPResponse {
    let status: Int
    let data: Data
    let headers: [String: String]
    let finalURL: URL?
    let error: String?

    var ok: Bool { error == nil && status >= 200 && status < 300 }

    var text: String { String(data: data, encoding: .utf8) ?? "" }

    func jsonObject() -> [String: Any]? {
        (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
    }

    func header(_ name: String) -> String? {
        headers[name.lowercased()]
    }
}

struct HTTPProbeResult {
    let status: Int
    let headers: [String: String]
    let bytes: Data
    let finalURL: URL?
    let error: String?

    var networkOk: Bool { error == nil && status > 0 }
    var contentType: String { headers["content-type"]?.lowercased() ?? "" }
}

/// 按块读取的 URLSession 流，用于探测、直播录制和大文件下载。
final class ChunkStream: NSObject, URLSessionDataDelegate {
    private let lock = NSLock()
    private var buffer: [Data] = []
    private var waiter: CheckedContinuation<Data?, Error>?
    private var responseWaiter: CheckedContinuation<HTTPURLResponse, Error>?
    private var response: HTTPURLResponse?
    private var failure: Error?
    private var done = false
    private var cancelled = false
    private var task: URLSessionDataTask?
    private var session: URLSession?

    func start(_ request: URLRequest) {
        let config = URLSessionConfiguration.ephemeral
        config.timeoutIntervalForRequest = request.timeoutInterval
        config.timeoutIntervalForResource = 24 * 3600
        config.httpShouldSetCookies = false
        let session = URLSession(configuration: config, delegate: self, delegateQueue: nil)
        self.session = session
        let task = session.dataTask(with: request)
        self.task = task
        task.resume()
    }

    func waitResponse() async throws -> HTTPURLResponse {
        try await withTaskCancellationHandler {
            try await withCheckedThrowingContinuation { (cont: CheckedContinuation<HTTPURLResponse, Error>) in
                lock.lock()
                if cancelled {
                    lock.unlock()
                    cont.resume(throwing: CancellationError())
                    return
                }
                if let response {
                    lock.unlock()
                    cont.resume(returning: response)
                    return
                }
                if let failure {
                    lock.unlock()
                    cont.resume(throwing: failure)
                    return
                }
                if done {
                    lock.unlock()
                    cont.resume(throwing: URLError(.badServerResponse))
                    return
                }
                responseWaiter = cont
                lock.unlock()
            }
        } onCancel: {
            self.cancel()
        }
    }

    func next() async throws -> Data? {
        try await withTaskCancellationHandler {
            try await withCheckedThrowingContinuation { (cont: CheckedContinuation<Data?, Error>) in
                lock.lock()
                if cancelled {
                    lock.unlock()
                    cont.resume(throwing: CancellationError())
                    return
                }
                if !buffer.isEmpty {
                    let data = buffer.removeFirst()
                    lock.unlock()
                    cont.resume(returning: data)
                    return
                }
                if let failure {
                    lock.unlock()
                    cont.resume(throwing: failure)
                    return
                }
                if done {
                    lock.unlock()
                    cont.resume(returning: nil)
                    return
                }
                waiter = cont
                lock.unlock()
            }
        } onCancel: {
            self.cancel()
        }
    }

    func cancel() {
        lock.lock()
        if cancelled {
            lock.unlock()
            return
        }
        cancelled = true
        let taskRef = task
        let pendingResponse = responseWaiter
        responseWaiter = nil
        let pendingData = waiter
        waiter = nil
        lock.unlock()
        taskRef?.cancel()
        pendingResponse?.resume(throwing: CancellationError())
        pendingData?.resume(throwing: CancellationError())
    }

    func urlSession(
        _ session: URLSession,
        dataTask: URLSessionDataTask,
        didReceive response: URLResponse,
        completionHandler: @escaping (URLSession.ResponseDisposition) -> Void
    ) {
        guard let http = response as? HTTPURLResponse else {
            lock.lock()
            failure = URLError(.badServerResponse)
            let pending = responseWaiter
            responseWaiter = nil
            lock.unlock()
            pending?.resume(throwing: URLError(.badServerResponse))
            completionHandler(.cancel)
            return
        }
        lock.lock()
        self.response = http
        let pending = responseWaiter
        responseWaiter = nil
        lock.unlock()
        pending?.resume(returning: http)
        completionHandler(.allow)
    }

    func urlSession(_ session: URLSession, dataTask: URLSessionDataTask, didReceive data: Data) {
        lock.lock()
        if let pending = waiter {
            waiter = nil
            lock.unlock()
            pending.resume(returning: data)
        } else {
            buffer.append(data)
            lock.unlock()
        }
    }

    func urlSession(_ session: URLSession, task: URLSessionTask, didCompleteWithError error: Error?) {
        lock.lock()
        done = true
        if let error { failure = error }
        let pendingResponse = responseWaiter
        responseWaiter = nil
        let pendingData = waiter
        waiter = nil
        let hasResponse = response != nil
        let cancelledNow = cancelled
        lock.unlock()
        if let pendingResponse {
            pendingResponse.resume(throwing: error ?? URLError(.badServerResponse))
        }
        if let pendingData {
            if let error {
                pendingData.resume(throwing: error)
            } else {
                pendingData.resume(returning: nil)
            }
        }
        _ = hasResponse
        _ = cancelledNow
        session.finishTasksAndInvalidate()
    }
}

enum HTTP {
    static let browserUA = "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/141.0.0.0 Safari/537.36"

    static func headersDict(_ response: HTTPURLResponse) -> [String: String] {
        var result: [String: String] = [:]
        for (key, value) in response.allHeaderFields {
            if let k = key as? String, let v = value as? String {
                result[k.lowercased()] = v
            }
        }
        return result
    }

    static func normalized(_ headers: [String: String]) -> [String: String] {
        var result: [String: String] = [:]
        for (key, value) in headers {
            result[key.lowercased()] = value
        }
        return result
    }

    static func request(
        url: String,
        method: String = "GET",
        headers: [String: String] = [:],
        body: Data? = nil,
        contentType: String? = nil,
        timeout: TimeInterval = 60,
        maxBytes: Int = 4 * 1024 * 1024
    ) async -> HTTPResponse {
        guard let parsed = URL(string: url) else {
            return HTTPResponse(status: 0, data: Data(), headers: [:], finalURL: nil, error: "无效地址")
        }
        var request = URLRequest(url: parsed, timeoutInterval: timeout)
        request.httpMethod = method
        request.httpBody = body
        for (key, value) in normalized(headers) {
            request.setValue(value, forHTTPHeaderField: key)
        }
        if let contentType {
            request.setValue(contentType, forHTTPHeaderField: "Content-Type")
        }
        let stream = ChunkStream()
        stream.start(request)
        do {
            let response = try await stream.waitResponse()
            var data = Data()
            let limit = (response.statusCode >= 200 && response.statusCode < 300) ? maxBytes : 64 * 1024
            while data.count < limit {
                if Task.isCancelled {
                    stream.cancel()
                    return HTTPResponse(status: 0, data: Data(), headers: [:], finalURL: nil, error: "已取消")
                }
                guard let chunk = try await stream.next() else { break }
                let room = limit - data.count
                if chunk.count > room {
                    data.append(chunk.prefix(room))
                    break
                }
                data.append(chunk)
            }
            stream.cancel()
            return HTTPResponse(
                status: response.statusCode,
                data: data,
                headers: headersDict(response),
                finalURL: response.url,
                error: nil
            )
        } catch is CancellationError {
            return HTTPResponse(status: 0, data: Data(), headers: [:], finalURL: nil, error: "已取消")
        } catch {
            stream.cancel()
            let ns = error as NSError
            if ns.domain == NSURLErrorDomain && ns.code == NSURLErrorTimedOut {
                return HTTPResponse(status: 0, data: Data(), headers: [:], finalURL: nil, error: "请求超时")
            }
            return HTTPResponse(status: 0, data: Data(), headers: [:], finalURL: nil, error: error.localizedDescription)
        }
    }

    static func getJson(
        url: String,
        bearer: String? = nil,
        headers: [String: String] = [:],
        timeout: TimeInterval = 30,
        maxBytes: Int = 4 * 1024 * 1024
    ) async -> HTTPResponse {
        var all = headers
        all["Accept"] = "application/json"
        if let bearer { all["Authorization"] = "Bearer \(bearer)" }
        return await request(url: url, headers: all, timeout: timeout, maxBytes: maxBytes)
    }

    static func postJson(
        url: String,
        payload: [String: Any],
        bearer: String? = nil,
        timeout: TimeInterval = 60,
        maxBytes: Int = 4 * 1024 * 1024
    ) async -> HTTPResponse {
        var headers: [String: String] = ["Accept": "application/json"]
        if let bearer { headers["Authorization"] = "Bearer \(bearer)" }
        guard let body = try? JSONSerialization.data(withJSONObject: payload) else {
            return HTTPResponse(status: 0, data: Data(), headers: [:], finalURL: nil, error: "请求体编码失败")
        }
        return await request(
            url: url,
            method: "POST",
            headers: headers,
            body: body,
            contentType: "application/json",
            timeout: timeout,
            maxBytes: maxBytes
        )
    }

    struct UploadFile {
        let path: String
        let fieldName: String
        let fileName: String
        let mimeType: String
    }

    static func postMultipart(
        url: String,
        fields: [(String, String)],
        file: UploadFile? = nil,
        bearer: String? = nil,
        timeout: TimeInterval = 120,
        maxBytes: Int = 4 * 1024 * 1024
    ) async -> HTTPResponse {
        let boundary = "----LivemixBoundary" + String(Int(Date().timeIntervalSince1970 * 1000), radix: 16) + String(Int.random(in: 0..<9999))
        let fileManager = FileManager.default
        var tempURL: URL?
        let bodyData: Data?
        var bodyFile: URL?

        if let file {
            guard fileManager.fileExists(atPath: file.path),
                  let input = FileHandle(forReadingAtPath: file.path) else {
                return HTTPResponse(status: 0, data: Data(), headers: [:], finalURL: nil, error: "待上传文件不存在：\(file.path)")
            }
            defer { try? input.close() }
            let temp = fileManager.temporaryDirectory.appendingPathComponent("upload-\(UUID().uuidString).multipart")
            fileManager.createFile(atPath: temp.path, contents: nil)
            guard let output = FileHandle(forWritingAtPath: temp.path) else {
                return HTTPResponse(status: 0, data: Data(), headers: [:], finalURL: nil, error: "无法创建上传临时文件")
            }
            tempURL = temp
            bodyFile = temp
            for (name, value) in fields {
                let head = "--\(boundary)\r\nContent-Disposition: form-data; name=\"\(name)\"\r\n\r\n\(value)\r\n"
                output.write(Data(head.utf8))
            }
            let fileHead = "--\(boundary)\r\nContent-Disposition: form-data; name=\"\(file.fieldName)\"; filename=\"\(file.fileName)\"\r\nContent-Type: \(file.mimeType)\r\n\r\n"
            output.write(Data(fileHead.utf8))
            while true {
                if Task.isCancelled {
                    try? output.close()
                    try? fileManager.removeItem(at: temp)
                    return HTTPResponse(status: 0, data: Data(), headers: [:], finalURL: nil, error: "已取消")
                }
                let chunk = input.readData(ofLength: 64 * 1024)
                if chunk.isEmpty { break }
                output.write(chunk)
            }
            output.write(Data("\r\n--\(boundary)--\r\n".utf8))
            try? output.close()
            bodyData = nil
            _ = tempURL
        } else {
            var data = Data()
            for (name, value) in fields {
                let head = "--\(boundary)\r\nContent-Disposition: form-data; name=\"\(name)\"\r\n\r\n\(value)\r\n"
                data.append(Data(head.utf8))
            }
            data.append(Data("--\(boundary)--\r\n".utf8))
            bodyData = data
        }

        guard let parsed = URL(string: url) else {
            if let tempURL { try? fileManager.removeItem(at: tempURL) }
            return HTTPResponse(status: 0, data: Data(), headers: [:], finalURL: nil, error: "无效地址")
        }
        var request = URLRequest(url: parsed, timeoutInterval: timeout)
        request.httpMethod = "POST"
        request.setValue("multipart/form-data; boundary=\(boundary)", forHTTPHeaderField: "Content-Type")
        request.setValue("application/json", forHTTPHeaderField: "Accept")
        if let bearer { request.setValue("Bearer \(bearer)", forHTTPHeaderField: "Authorization") }

        do {
            let (data, response): (Data, URLResponse)
            if let bodyFile {
                (data, response) = try await URLSession.shared.upload(for: request, fromFile: bodyFile)
            } else {
                request.httpBody = bodyData
                (data, response) = try await URLSession.shared.data(for: request)
            }
            if let tempURL { try? fileManager.removeItem(at: tempURL) }
            guard let http = response as? HTTPURLResponse else {
                return HTTPResponse(status: 0, data: Data(), headers: [:], finalURL: nil, error: "响应异常")
            }
            return HTTPResponse(
                status: http.statusCode,
                data: data.count > maxBytes ? data.prefix(maxBytes) : data,
                headers: headersDict(http),
                finalURL: http.url,
                error: nil
            )
        } catch is CancellationError {
            if let tempURL { try? fileManager.removeItem(at: tempURL) }
            return HTTPResponse(status: 0, data: Data(), headers: [:], finalURL: nil, error: "已取消")
        } catch {
            if let tempURL { try? fileManager.removeItem(at: tempURL) }
            let ns = error as NSError
            if ns.domain == NSURLErrorDomain && ns.code == NSURLErrorTimedOut {
                return HTTPResponse(status: 0, data: Data(), headers: [:], finalURL: nil, error: "上传超时")
            }
            return HTTPResponse(status: 0, data: Data(), headers: [:], finalURL: nil, error: error.localizedDescription)
        }
    }

    static func probe(
        url: String,
        headers: [String: String] = [:],
        timeout: TimeInterval = 8,
        readMax: Int = 8192
    ) async -> HTTPProbeResult {
        guard let parsed = URL(string: url) else {
            return HTTPProbeResult(status: 0, headers: [:], bytes: Data(), finalURL: nil, error: "无效地址")
        }
        var request = URLRequest(url: parsed, timeoutInterval: timeout)
        request.httpMethod = "GET"
        for (key, value) in normalized(headers) {
            request.setValue(value, forHTTPHeaderField: key)
        }
        let stream = ChunkStream()
        stream.start(request)
        do {
            let response = try await stream.waitResponse()
            var data = Data()
            do {
                while data.count < readMax {
                    guard let chunk = try await stream.next() else { break }
                    let room = readMax - data.count
                    data.append(chunk.count > room ? chunk.prefix(room) : chunk)
                }
            } catch {
                // 直播流不会主动结束，读到所需字节或被超时打断即可
            }
            stream.cancel()
            return HTTPProbeResult(
                status: response.statusCode,
                headers: headersDict(response),
                bytes: data,
                finalURL: response.url,
                error: nil
            )
        } catch is CancellationError {
            return HTTPProbeResult(status: 0, headers: [:], bytes: Data(), finalURL: nil, error: "已取消")
        } catch {
            stream.cancel()
            let ns = error as NSError
            let message: String
            if ns.domain == NSURLErrorDomain && ns.code == NSURLErrorTimedOut {
                message = "连接超时"
            } else {
                message = error.localizedDescription
            }
            return HTTPProbeResult(status: 0, headers: [:], bytes: Data(), finalURL: nil, error: message)
        }
    }

    static func openStream(
        url: String,
        headers: [String: String] = [:],
        timeout: TimeInterval = 60
    ) async throws -> (ChunkStream, HTTPURLResponse) {
        guard let parsed = URL(string: url) else {
            throw LMError("无效地址")
        }
        var request = URLRequest(url: parsed, timeoutInterval: timeout)
        request.httpMethod = "GET"
        for (key, value) in normalized(headers) {
            request.setValue(value, forHTTPHeaderField: key)
        }
        let stream = ChunkStream()
        stream.start(request)
        do {
            let response = try await stream.waitResponse()
            return (stream, response)
        } catch is CancellationError {
            stream.cancel()
            throw CancellationError()
        } catch {
            stream.cancel()
            throw LMError(error.localizedDescription)
        }
    }

    static func download(
        url: String,
        to dest: URL,
        headers: [String: String] = [:],
        timeout: TimeInterval = 60,
        onProgress: ((Int64, Int64) -> Void)? = nil
    ) async throws {
        try FileManager.default.createDirectory(at: dest.deletingLastPathComponent(), withIntermediateDirectories: true)
        let part = dest.deletingLastPathComponent().appendingPathComponent(dest.lastPathComponent + ".part")
        try? FileManager.default.removeItem(at: part)
        let (stream, response) = try await openStream(url: url, headers: headers, timeout: timeout)
        guard response.statusCode >= 200 && response.statusCode < 300 else {
            stream.cancel()
            throw LMError("HTTP \(response.statusCode)")
        }
        FileManager.default.createFile(atPath: part.path, contents: nil)
        guard let handle = FileHandle(forWritingAtPath: part.path) else {
            stream.cancel()
            throw LMError("无法写入目标文件")
        }
        let total = response.expectedContentLength
        var received: Int64 = 0
        var lastNotify = Date.distantPast
        do {
            while true {
                if Task.isCancelled {
                    try? handle.close()
                    try? FileManager.default.removeItem(at: part)
                    stream.cancel()
                    throw CancellationError()
                }
                guard let chunk = try await stream.next() else { break }
                handle.write(chunk)
                received += Int64(chunk.count)
                let now = Date()
                if let onProgress, now.timeIntervalSince(lastNotify) > 0.15 || (total > 0 && received >= total) {
                    lastNotify = now
                    onProgress(received, total)
                }
            }
            try? handle.close()
            if FileManager.default.fileExists(atPath: dest.path) {
                try? FileManager.default.removeItem(at: dest)
            }
            try FileManager.default.moveItem(at: part, to: dest)
        } catch is CancellationError {
            try? handle.close()
            try? FileManager.default.removeItem(at: part)
            stream.cancel()
            throw CancellationError()
        } catch {
            try? handle.close()
            try? FileManager.default.removeItem(at: part)
            stream.cancel()
            if Task.isCancelled { throw CancellationError() }
            throw LMError(error.localizedDescription)
        }
    }

    static func errorMessage(_ response: HTTPResponse) -> String {
        if let json = response.jsonObject() {
            if let error = json["error"] as? [String: Any],
               let message = (error["message"] as? String)?.trimmingCharacters(in: .whitespacesAndNewlines),
               !message.isEmpty {
                return message
            }
            if let message = (json["message"] as? String)?.trimmingCharacters(in: .whitespacesAndNewlines),
               !message.isEmpty {
                return message
            }
        }
        if let error = response.error, !error.isEmpty { return error }
        return "HTTP \(response.status)"
    }
}
