import XCTest
@testable import IMUAngleCalib

/// End-to-end test of the Wi-Fi CSV export server: start it, fetch the index
/// and a CSV over real HTTP on loopback, check the port-80-first behavior.
@MainActor final class ExportServerTests: XCTestCase {
    private var server: ExportServer!
    private var csvURL: URL!

    override func setUp() async throws {
        server = ExportServer()
        csvURL = ExportServer.documentsURL.appendingPathComponent("export_server_test.csv")
        try "t_s,imu_angle_deg\n0.0,1.23\n".write(to: csvURL, atomically: true, encoding: .utf8)
    }

    override func tearDown() async throws {
        server.stop()
        try? FileManager.default.removeItem(at: csvURL)
    }

    private func startAndWait() async throws {
        server.start()
        for _ in 0..<100 where !server.running {
            try await Task.sleep(nanoseconds: 50_000_000)
        }
        XCTAssertTrue(server.running, "server failed to start: \(server.lastError ?? "-")")
        XCTAssertTrue(server.activePort == ExportServer.preferredPort
                        || server.activePort == ExportServer.fallbackPort)
    }

    private func fetch(_ path: String) async throws -> (Data, HTTPURLResponse) {
        let url = URL(string: "http://127.0.0.1:\(server.activePort)\(path)")!
        let (data, resp) = try await URLSession.shared.data(from: url)
        return (data, resp as! HTTPURLResponse)
    }

    func testIndexListsCSV() async throws {
        try await startAndWait()
        let (data, resp) = try await fetch("/")
        XCTAssertEqual(resp.statusCode, 200)
        let html = String(data: data, encoding: .utf8) ?? ""
        XCTAssertTrue(html.contains("export_server_test.csv"), "index should list the CSV")
    }

    func testDownloadCSV() async throws {
        try await startAndWait()
        let (data, resp) = try await fetch("/export_server_test.csv")
        XCTAssertEqual(resp.statusCode, 200)
        XCTAssertEqual(String(data: data, encoding: .utf8), "t_s,imu_angle_deg\n0.0,1.23\n")
        XCTAssertEqual(resp.value(forHTTPHeaderField: "Content-Type"), "text/csv; charset=utf-8")
    }

    func testUnknownFileIs404() async throws {
        try await startAndWait()
        let (_, resp) = try await fetch("/nope.csv")
        XCTAssertEqual(resp.statusCode, 404)
    }

    func testAddressOmitsPort80() async throws {
        try await startAndWait()
        guard let addr = server.address, addr.hasPrefix("http") else {
            return  // no routable interface in this environment; nothing to assert
        }
        if server.activePort == 80 {
            XCTAssertFalse(addr.contains(":80"), "port 80 must be implicit: \(addr)")
        } else {
            XCTAssertTrue(addr.contains(":\(server.activePort)"), "fallback port must be explicit: \(addr)")
        }
    }
}
