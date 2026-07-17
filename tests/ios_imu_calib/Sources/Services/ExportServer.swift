import Foundation
import Network

/// Tiny HTTP file server so a PC on the same Wi-Fi can pull the recorded
/// CSVs straight from the phone: start it, type the phone's IP in a browser
/// (or `curl -O`), click a file. Serves only `Documents/*.csv` — the same
/// files that are also visible through Finder (USB) and the Files app
/// (`UIFileSharingEnabled`).
///
/// Binds port 80 first so the PC only needs the bare IP — Darwin dropped the
/// privileged-port restriction, so this works unrooted. Falls back to 8765
/// if 80 is already taken.
@MainActor final class ExportServer: ObservableObject {
    @Published private(set) var running = false
    @Published private(set) var address: String?
    @Published private(set) var lastError: String?
    @Published private(set) var activePort: UInt16 = 0

    static let preferredPort: UInt16 = 80
    static let fallbackPort: UInt16 = 8765

    private var listener: NWListener?

    nonisolated static var documentsURL: URL {
        FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
    }

    func toggle() { running ? stop() : start() }

    func start() {
        lastError = nil
        startListener(on: Self.preferredPort)
    }

    private func startListener(on port: UInt16) {
        stop()
        do {
            let l = try NWListener(using: .tcp, on: NWEndpoint.Port(rawValue: port)!)
            l.newConnectionHandler = { conn in
                conn.start(queue: .global(qos: .utility))
                Self.receive(conn, buffer: Data())
            }
            l.stateUpdateHandler = { [weak self] state in
                Task { @MainActor [weak self] in
                    guard let self, self.listener === l else { return }
                    switch state {
                    case .ready:
                        self.running = true
                        self.activePort = port
                        let suffix = port == 80 ? "" : ":\(port)"
                        self.address = Self.localIPv4().map { "http://\($0)\(suffix)/" }
                            ?? "已启动，端口 \(port)（未获取到 Wi‑Fi IP）"
                    case .failed(let e):
                        if port == Self.preferredPort {
                            // Port 80 taken/blocked — retry on the fallback.
                            self.startListener(on: Self.fallbackPort)
                        } else {
                            self.lastError = e.localizedDescription
                            self.stop()
                        }
                    default:
                        break
                    }
                }
            }
            l.start(queue: .global(qos: .utility))
            listener = l
        } catch {
            lastError = error.localizedDescription
        }
    }

    func stop() {
        listener?.cancel()
        listener = nil
        running = false
        address = nil
        activePort = 0
    }

    // MARK: - request handling (off-main)

    private nonisolated static func receive(_ conn: NWConnection, buffer: Data) {
        conn.receive(minimumIncompleteLength: 1, maximumLength: 8192) { data, _, complete, error in
            var buf = buffer
            if let data { buf += data }
            if buf.range(of: Data("\r\n\r\n".utf8)) != nil {
                respond(conn, request: buf)
            } else if complete || error != nil || buf.count > 65536 {
                conn.cancel()
            } else {
                receive(conn, buffer: buf)
            }
        }
    }

    private nonisolated static func respond(_ conn: NWConnection, request: Data) {
        let head = String(data: request, encoding: .utf8) ?? ""
        let parts = head.components(separatedBy: " ")
        let rawPath = parts.count >= 2 ? parts[1] : "/"
        let path = rawPath.removingPercentEncoding ?? rawPath

        let response: Data
        if parts.first != "GET" {
            response = httpResponse(status: "405 Method Not Allowed",
                                    type: "text/plain; charset=utf-8",
                                    body: Data("GET only\n".utf8))
        } else if path == "/" || path.isEmpty {
            response = httpResponse(status: "200 OK",
                                    type: "text/html; charset=utf-8",
                                    body: Data(indexHTML().utf8))
        } else {
            // lastPathComponent only — no directory traversal.
            let name = (path as NSString).lastPathComponent
            let url = documentsURL.appendingPathComponent(name)
            if name.hasSuffix(".csv"), let body = try? Data(contentsOf: url) {
                response = httpResponse(status: "200 OK",
                                        type: "text/csv; charset=utf-8",
                                        body: body,
                                        extraHeaders: "Content-Disposition: attachment; filename=\"\(name)\"\r\n")
            } else {
                response = httpResponse(status: "404 Not Found",
                                        type: "text/plain; charset=utf-8",
                                        body: Data("not found\n".utf8))
            }
        }
        conn.send(content: response, completion: .contentProcessed { _ in
            conn.cancel()
        })
    }

    private nonisolated static func httpResponse(status: String, type: String,
                                                 body: Data,
                                                 extraHeaders: String = "") -> Data {
        var head = "HTTP/1.1 \(status)\r\n"
        head += "Content-Type: \(type)\r\n"
        head += "Content-Length: \(body.count)\r\n"
        head += "Connection: close\r\n"
        head += extraHeaders
        head += "\r\n"
        return Data(head.utf8) + body
    }

    private nonisolated static func indexHTML() -> String {
        let fm = FileManager.default
        let files = ((try? fm.contentsOfDirectory(at: documentsURL,
                                                  includingPropertiesForKeys: [.contentModificationDateKey]))
            ?? [])
            .filter { $0.pathExtension == "csv" }
            .sorted {
                let a = (try? $0.resourceValues(forKeys: [.contentModificationDateKey]).contentModificationDate) ?? .distantPast
                let b = (try? $1.resourceValues(forKeys: [.contentModificationDateKey]).contentModificationDate) ?? .distantPast
                return a > b
            }
        func item(_ url: URL) -> String {
            let name = url.lastPathComponent
            let escaped = name.addingPercentEncoding(withAllowedCharacters: .urlPathAllowed) ?? name
            return "<li><a href=\"/\(escaped)\">\(name)</a></li>"
        }
        // Group by data profile (the "<profile>__" filename prefix).
        let grouped = Dictionary(grouping: files) {
            SessionRecorder.profile(ofFileNamed: $0.lastPathComponent) ?? "未分组"
        }
        var body = grouped.keys.sorted().map { profile -> String in
            let rows = grouped[profile]!.map(item).joined(separator: "\n")
            return "<h3>\(profile)</h3>\n<ul>\(rows)</ul>"
        }.joined(separator: "\n")
        if body.isEmpty { body = "<p>暂无 CSV 文件 — 请先在手机上记录并停止</p>" }
        return """
        <!doctype html><html><head><meta charset="utf-8">
        <title>IMU 角度标定 — CSV 导出</title>
        <style>body{font-family:-apple-system,sans-serif;margin:2em}li{margin:.4em 0}
        h3{margin:1.2em 0 .3em;border-bottom:1px solid #ccc;padding-bottom:.2em}</style>
        </head><body>
        <h2>IMU 角度标定 — CSV 导出</h2>
        <p>按数据 Profile 分组；点击下载记录文件（IMU 真实角 + 霍尔角，同一 CSV）。</p>
        \(body)
        </body></html>
        """
    }

    /// Wi-Fi (en0) IPv4 address, falling back to any non-loopback interface.
    private nonisolated static func localIPv4() -> String? {
        var addrs: UnsafeMutablePointer<ifaddrs>?
        guard getifaddrs(&addrs) == 0 else { return nil }
        defer { freeifaddrs(addrs) }
        var fallback: String?
        var ptr = addrs
        while let cur = ptr {
            let ifa = cur.pointee
            ptr = ifa.ifa_next
            guard let sa = ifa.ifa_addr,
                  sa.pointee.sa_family == UInt8(AF_INET),
                  (ifa.ifa_flags & UInt32(IFF_UP)) != 0 else { continue }
            var host = [CChar](repeating: 0, count: Int(NI_MAXHOST))
            guard getnameinfo(sa, socklen_t(sa.pointee.sa_len),
                              &host, socklen_t(host.count),
                              nil, 0, NI_NUMERICHOST) == 0 else { continue }
            let ip = String(cString: host)
            let name = String(cString: ifa.ifa_name)
            if name == "en0" { return ip }
            if !name.hasPrefix("lo"), fallback == nil { fallback = ip }
        }
        return fallback
    }
}
