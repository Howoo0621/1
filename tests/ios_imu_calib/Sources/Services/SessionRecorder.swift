import Foundation

/// Continuous recording: samples the live IMU angle and the latest gateway
/// report for one node at a configurable rate (up to 100 Hz — the slave
/// firmware reads its hall angle sensor, e.g. MT6701, every CONTROL_LOOP_MS
/// = 10 ms) and renders the run as a single CSV pairing both series. The
/// encoder frames arrive over BLE ~1 Hz, so each row carries the age of the
/// last gateway report — filter on `encoder_age_s` when regressing hall
/// counts against IMU truth.
///
/// Each run belongs to a named data profile; the profile is the filename
/// prefix (`<profile>__imu_hall_…csv`), which is how the export tab and the
/// local HTTP server group and batch-export runs.
///
/// On stop the CSV is written into the app's Documents directory, so it is
/// immediately reachable from a PC via Finder (USB), the Files app, or the
/// in-app Wi-Fi export server (`ExportServer`).
@MainActor final class SessionRecorder: ObservableObject {
    struct Sample {
        let t: TimeInterval          // seconds since record start
        let epochMs: Int64
        let imuDeg: Double?
        let nodeId: Int
        let height: Int?             // wire height 0–254 as last reported
        let gatewayDeg: Double?      // firmware's angle for that height
        let nodeStatus: String
        let encoderAgeS: Double?     // staleness of the gateway report
    }

    /// Decimated point for the live IMU-vs-hall comparison chart.
    struct ChartPoint: Identifiable {
        let id: Int
        let t: TimeInterval
        let imuDeg: Double?
        let hallDeg: Double?
    }

    @Published private(set) var recording = false
    @Published private(set) var sampleCount = 0
    @Published private(set) var startedAt: Date?
    @Published private(set) var chart: [ChartPoint] = []
    @Published private(set) var savedURL: URL?

    private(set) var samples: [Sample] = []
    private var timer: Timer?
    private var usedRateHz = defaultRateHz
    private var recordedNode = 0
    private var profileName = SessionRecorder.defaultProfile

    static let defaultProfile = "默认"

    /// Matches the slave firmware's hall-sensor I2C read rate (CONTROL_LOOP_MS = 10 ms).
    static let maxRateHz = 100.0
    static let minRateHz = 10.0
    static let defaultRateHz = 100.0

    /// Chart decimation: ~10 points/s regardless of the sampling rate.
    private static let chartInterval: TimeInterval = 0.1
    private static let chartMaxPoints = 3600   // ≈ 6 min of plot history

    /// - Parameters:
    ///   - node: node id whose gateway frames to pair with the IMU stream.
    ///   - rateHz: sampling rate, clamped to [minRateHz, maxRateHz].
    ///   - profile: data-profile name the run is saved under.
    ///   - imuAngle: returns the live IMU angle (deg) or nil if axis unlocked.
    ///   - nodeState: returns the latest gateway state for `node`.
    func start(node: Int,
               rateHz: Double,
               profile: String,
               imuAngle: @escaping () -> Double?,
               nodeState: @escaping () -> BLEManager.NodeState) {
        stop()
        samples.removeAll()
        chart.removeAll()
        sampleCount = 0
        savedURL = nil
        usedRateHz = min(Self.maxRateHz, max(Self.minRateHz, rateHz))
        recordedNode = node
        profileName = profile.isEmpty ? Self.defaultProfile : profile
        let t0 = Date()
        startedAt = t0
        recording = true
        let t = Timer(timeInterval: 1.0 / usedRateHz, repeats: true) { [weak self] _ in
            Task { @MainActor [weak self] in
                guard let self, self.recording else { return }
                let now = Date()
                let st = nodeState()
                let sample = Sample(
                    t: now.timeIntervalSince(t0),
                    epochMs: Int64(now.timeIntervalSince1970 * 1000),
                    imuDeg: imuAngle(),
                    nodeId: node,
                    height: st.height >= 0 ? st.height : nil,
                    gatewayDeg: st.gatewayAngleDeg,
                    nodeStatus: st.status,
                    encoderAgeS: st.updatedAt.map { now.timeIntervalSince($0) }
                )
                self.samples.append(sample)
                self.sampleCount = self.samples.count
                self.appendChartPoint(sample)
            }
        }
        RunLoop.main.add(t, forMode: .common)
        timer = t
    }

    func stop() {
        timer?.invalidate()
        timer = nil
        guard recording else { return }
        recording = false
        savedURL = save()   // land the CSV in Documents right away
    }

    private func appendChartPoint(_ s: Sample) {
        if let last = chart.last, s.t - last.t < Self.chartInterval { return }
        chart.append(ChartPoint(id: chart.count, t: s.t,
                                imuDeg: s.imuDeg, hallDeg: s.gatewayDeg))
        if chart.count > Self.chartMaxPoints {
            chart.removeFirst(chart.count - Self.chartMaxPoints)
        }
    }

    var csv: String {
        var out = "t_s,epoch_ms,imu_angle_deg,node_id,height,hall_angle_deg,node_status,encoder_age_s\n"
        out.reserveCapacity(samples.count * 64)
        for s in samples {
            out += String(format: "%.4f", s.t)
            out += ",\(s.epochMs)"
            out += "," + (s.imuDeg.map { String(format: "%.4f", $0) } ?? "")
            out += ",\(s.nodeId)"
            out += "," + (s.height.map(String.init) ?? "")
            out += "," + (s.gatewayDeg.map { String(format: "%.4f", $0) } ?? "")
            out += ",\(s.nodeStatus)"
            out += "," + (s.encoderAgeS.map { String(format: "%.2f", $0) } ?? "")
            out += "\n"
        }
        return out
    }

    /// Write the CSV into Documents (Finder / Files / Wi-Fi export server).
    /// Returns nil if there is nothing to save.
    @discardableResult private func save() -> URL? {
        guard !samples.isEmpty else { return nil }
        let fmt = DateFormatter()
        fmt.dateFormat = "yyyyMMdd_HHmmss"
        let name = Self.sanitizeProfile(profileName) + "__"
            + String(format: "imu_hall_n%d_%.0fHz_%@.csv",
                     recordedNode, usedRateHz,
                     fmt.string(from: startedAt ?? Date()))
        let url = ExportServer.documentsURL.appendingPathComponent(name)
        do {
            try csv.write(to: url, atomically: true, encoding: .utf8)
            return url
        } catch {
            return nil
        }
    }

    /// URL for the share sheet; saves first if stop() has not run yet.
    func exportURL() -> URL? {
        if let savedURL { return savedURL }
        savedURL = save()
        return savedURL
    }

    /// Filename-safe profile name; "__" is reserved as the profile separator.
    nonisolated static func sanitizeProfile(_ s: String) -> String {
        var out = s.replacingOccurrences(of: "__", with: "_")
        for c in ["/", "\\", ":", "%", "?", "#", "\"", "<", ">", "|"] {
            out = out.replacingOccurrences(of: c, with: "_")
        }
        let trimmed = out.trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ? defaultProfile : trimmed
    }

    /// Profile name encoded in an exported filename, if any.
    nonisolated static func profile(ofFileNamed name: String) -> String? {
        guard let r = name.range(of: "__"), r.lowerBound != name.startIndex
        else { return nil }
        return String(name[..<r.lowerBound])
    }
}
