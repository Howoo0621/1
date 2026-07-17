import SwiftUI
import UIKit
import Charts

struct ContentView: View {
    @StateObject private var motion = MotionService()
    @StateObject private var ble = BLEManager()
    @StateObject private var recorder = SessionRecorder()
    @StateObject private var exporter = ExportServer()

    @State private var node = 1
    @State private var sampleRate: Double = SessionRecorder.defaultRateHz
    @State private var share: ShareItems?

    // Data profiles: JSON-encoded name list + current selection.
    @AppStorage("profilesJSON") private var profilesJSON = ""
    @AppStorage("currentProfile") private var currentProfile = SessionRecorder.defaultProfile
    @State private var showNewProfileAlert = false
    @State private var newProfileName = ""

    // Floating BLE button: nil = default resting spot (bottom trailing).
    @State private var fabHome: CGPoint?
    @State private var fabDrag: CGSize = .zero
    @State private var showConnectionSheet = false

    // Remembered across launches; also drivable via `-selectedTab 1`.
    @AppStorage("selectedTab") private var selectedTab = 0

    var body: some View {
        TabView(selection: $selectedTab) {
            calibrationTab
                .tabItem { Label("标定", systemImage: "dial.min") }
                .tag(0)
            ExportView(exporter: exporter, share: $share)
                .tabItem { Label("数据导出", systemImage: "externaldrive.badge.wifi") }
                .tag(1)
        }
        .tint(Theme.accent)
        .onAppear { motion.start() }
        .sheet(item: $share) { items in
            ShareSheet(urls: items.urls)
        }
        .sheet(isPresented: $showConnectionSheet) {
            connectionSheet
                .presentationDetents([.medium, .large])
        }
        .onChange(of: ble.connected) { connected in
            if connected { showConnectionSheet = false }
        }
        .alert("新建数据 Profile", isPresented: $showNewProfileAlert) {
            TextField("名称", text: $newProfileName)
            Button("创建") { addProfile(newProfileName) }
            Button("取消", role: .cancel) {}
        } message: {
            Text("之后的记录将归入该 Profile，导出文件按 Profile 分组。")
        }
    }

    // MARK: data profiles

    private var profiles: [String] {
        let list = (try? JSONDecoder().decode([String].self, from: Data(profilesJSON.utf8))) ?? []
        var out = list.isEmpty ? [SessionRecorder.defaultProfile] : list
        if !out.contains(currentProfile) { out.append(currentProfile) }
        return out
    }

    private func addProfile(_ name: String) {
        let n = SessionRecorder.sanitizeProfile(name)
        var list = profiles
        if !list.contains(n) { list.append(n) }
        if let d = try? JSONEncoder().encode(list),
           let s = String(data: d, encoding: .utf8) {
            profilesJSON = s
        }
        currentProfile = n
    }

    private var calibrationTab: some View {
        ZStack {
            Theme.bg.ignoresSafeArea()
            ScrollView {
                VStack(spacing: 12) {
                    header
                    liveCard
                    axisCard
                    recordCard
                }
                .padding(12)
            }
            GeometryReader { geo in
                floatingBLEButton(in: geo.size)
            }
        }
    }

    private var header: some View {
        VStack(spacing: 2) {
            Text("IMU 角度标定")
                .font(.system(size: 22, weight: .bold))
                .foregroundColor(Theme.ink)
            Text("以 iPhone IMU 作为霍尔角度传感器标定的真实角度基准")
                .font(.system(size: 12))
                .foregroundColor(Theme.sub)
                .multilineTextAlignment(.center)
        }
        .frame(maxWidth: .infinity)
        .padding(.top, 4)
    }

    // MARK: connection — floating draggable button + sheet

    /// Color mirrors the connection state so the button doubles as an indicator.
    private var fabColor: Color {
        if ble.connected { return Theme.good }
        if ble.scanning { return Theme.warn }
        return Theme.ink
    }

    private func floatingBLEButton(in size: CGSize) -> some View {
        let home = fabHome ?? CGPoint(x: size.width - 52, y: size.height - 96)
        let pos = CGPoint(x: home.x + fabDrag.width, y: home.y + fabDrag.height)
        let clamped = CGPoint(x: min(max(pos.x, 40), size.width - 40),
                              y: min(max(pos.y, 60), size.height - 48))
        return Button {
            showConnectionSheet = true
        } label: {
            ZStack(alignment: .topTrailing) {
                Circle()
                    .fill(fabColor)
                    .frame(width: 60, height: 60)
                    .shadow(color: .black.opacity(0.25), radius: 6, y: 3)
                Image(systemName: ble.connected
                        ? "antenna.radiowaves.left.and.right"
                        : "antenna.radiowaves.left.and.right.slash")
                    .font(.system(size: 24, weight: .semibold))
                    .foregroundColor(.white)
                    .frame(width: 60, height: 60)
            }
        }
        .position(clamped)
        .gesture(
            DragGesture()
                .onChanged { fabDrag = $0.translation }
                .onEnded { v in
                    let end = CGPoint(x: home.x + v.translation.width,
                                      y: home.y + v.translation.height)
                    fabHome = CGPoint(x: min(max(end.x, 40), size.width - 40),
                                      y: min(max(end.y, 60), size.height - 48))
                    fabDrag = .zero
                }
        )
    }

    private var connectionSheet: some View {
        ZStack {
            Theme.bg.ignoresSafeArea()
            ScrollView {
                VStack(spacing: 12) {
                    Text("网关连接")
                        .font(.system(size: 18, weight: .bold))
                        .foregroundColor(Theme.ink)
                        .padding(.top, 16)
                    Card(title: "网关（\(ble.stateText)）") {
                        if ble.connected {
                            HStack {
                                Text(ble.deviceName).font(.system(size: 15, weight: .semibold))
                                    .foregroundColor(Theme.ink)
                                Spacer()
                                Button("查询") { ble.query() }.font(.system(size: 14))
                                Button("急停") { ble.estop() }
                                    .font(.system(size: 14)).foregroundColor(Theme.warn)
                                Button("断开") { ble.disconnect() }.font(.system(size: 14))
                            }
                        } else {
                            PrimaryButton(label: ble.scanning ? "扫描中…" : "扫描 VeryFun BLE",
                                          enabled: !ble.scanning) { ble.startScan() }
                            ForEach(ble.devices) { d in
                                Button {
                                    ble.connect(d)
                                } label: {
                                    HStack {
                                        Text(d.name).foregroundColor(Theme.ink)
                                        Spacer()
                                        Text("\(d.rssi) dBm").foregroundColor(Theme.sub)
                                    }
                                    .font(.system(size: 14))
                                    .padding(.vertical, 6)
                                }
                            }
                        }
                        if let e = ble.lastError {
                            Text(e).font(.system(size: 12)).foregroundColor(Theme.warn)
                        }
                    }
                }
                .padding(12)
            }
        }
        .onAppear {
            if !ble.connected && !ble.scanning { ble.startScan() }
        }
    }

    // MARK: axis setup

    private var axisCard: some View {
        Card(title: "轴向设置 — \(phaseLabel)") {
            if !motion.available {
                Text("本设备不支持设备运动传感器。")
                    .font(.system(size: 13)).foregroundColor(Theme.warn)
            }
            Text(axisInstruction)
                .font(.system(size: 13))
                .foregroundColor(Theme.sub)
                .fixedSize(horizontal: false, vertical: true)

            HStack(spacing: 8) {
                PrimaryButton(label: "1 · 置零", enabled: motion.available) {
                    motion.setZero()
                }
                PrimaryButton(label: "2 · 采集",
                              color: Theme.danger,
                              enabled: motion.phase == .zeroed || motion.phase == .locked) {
                    motion.beginAxisCapture()
                }
                PrimaryButton(label: "3 · 锁定轴",
                              color: Theme.good,
                              enabled: motion.phase == .capturingAxis && motion.significantSamples >= 50) {
                    motion.lockAxis()
                }
            }

            if motion.phase == .capturingAxis {
                Text(String(format: "距零位摆角 %.1f° · 有效样本 %d（需 ≥ 50）",
                            motion.relativeMagnitudeDeg, motion.significantSamples))
                    .font(.system(size: 12).monospacedDigit())
                    .foregroundColor(Theme.sub)
            }
            if let fit = motion.axisFit {
                VStack(alignment: .leading, spacing: 2) {
                    Text(String(format: "转轴（机体系）: [%.3f, %.3f, %.3f]",
                                fit.axis.x, fit.axis.y, fit.axis.z))
                    Text(String(format: "离轴 RMS: %.2f° · 采集行程: %.1f°",
                                fit.offAxisRMS * 180 / .pi,
                                fit.capturedRange * 180 / .pi))
                    if let g = motion.axisGravityAngleDeg {
                        Text(String(format: "转轴与重力夹角: %.1f°（90° = 水平铰链）", g))
                    }
                }
                .font(.system(size: 12).monospacedDigit())
                .foregroundColor(fit.offAxisRMS * 180 / .pi < 1.0 ? Theme.good : Theme.warn)
            }
        }
    }

    private var phaseLabel: String {
        switch motion.phase {
        case .idle: return "未置零"
        case .zeroed: return "已置零"
        case .capturingAxis: return "采集中"
        case .locked: return "已锁定"
        }
    }

    private var axisInstruction: String {
        switch motion.phase {
        case .idle:
            return "将手机刚性固定在转动部件上，把电机驱动到零位并静置，然后点“置零”。"
        case .zeroed:
            return "点“采集”，再让电机转过尽可能大的行程（由网关侧驱动电机），最后点“锁定轴”。"
        case .capturingAxis:
            return "转动中… 行程覆盖大部分范围后即可锁定。"
        case .locked:
            return "转轴已锁定。下方实时角度即绕铰链的真实机械角。每次测量前请重新置零（偏航漂移）。"
        }
    }

    // MARK: live readout — large-digit realtime display

    private var liveCard: some View {
        Card(title: "实时角度 — 节点 0\(node)") {
            // Big digits: the IMU real angle, readable across the bench.
            if let deg = motion.angleDeg {
                Text(String(format: "%.2f°", deg))
                    .font(.system(size: 84, weight: .heavy).monospacedDigit())
                    .minimumScaleFactor(0.4)
                    .lineLimit(1)
                    .foregroundColor(Theme.ink)
                    .frame(maxWidth: .infinity)
                    .padding(.vertical, 2)
            } else {
                VStack(spacing: 6) {
                    Text("--")
                        .font(.system(size: 44, weight: .bold).monospacedDigit())
                        .foregroundColor(Theme.sub.opacity(0.45))
                    Text("锁定转轴后显示真实机械角")
                        .font(.system(size: 12))
                        .foregroundColor(Theme.sub)
                }
                .frame(maxWidth: .infinity)
                .padding(.vertical, 10)
            }
            HStack(alignment: .firstTextBaseline, spacing: 18) {
                readout("霍尔（网关）",
                        ble.nodeState(node).gatewayAngleDeg.map { String(format: "%.2f°", $0) } ?? "--")
                readout("Δ", delta.map { String(format: "%+.2f°", $0) } ?? "--")
                Spacer()
            }
            HStack {
                Text("状态: \(ble.nodeState(node).status)")
                Spacer()
                Picker("节点", selection: $node) {
                    ForEach(1...BLEManager.motorCount, id: \.self) { Text("节点 0\($0)").tag($0) }
                }
                .pickerStyle(.menu)
            }
            .font(.system(size: 13))
            .foregroundColor(Theme.sub)
        }
    }

    private var delta: Double? {
        guard let imu = motion.angleDeg,
              let gw = ble.nodeState(node).gatewayAngleDeg else { return nil }
        return imu - gw
    }

    private func readout(_ label: String, _ value: String, big: Bool = false) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(label).font(.system(size: 11)).foregroundColor(Theme.sub)
            Text(value)
                .font(.system(size: big ? 34 : 20, weight: .bold).monospacedDigit())
                .foregroundColor(Theme.ink)
        }
    }

    // MARK: recorder

    private var recordCard: some View {
        Card(title: "同步记录（IMU + 霍尔）") {
            HStack {
                Text("数据 Profile")
                    .font(.system(size: 13))
                    .foregroundColor(Theme.sub)
                Picker("数据 Profile", selection: $currentProfile) {
                    ForEach(profiles, id: \.self) { Text($0).tag($0) }
                }
                .pickerStyle(.menu)
                .disabled(recorder.recording)
                Spacer()
                Button {
                    newProfileName = ""
                    showNewProfileAlert = true
                } label: {
                    Label("新建", systemImage: "plus")
                        .font(.system(size: 13))
                }
                .disabled(recorder.recording)
            }
            HStack {
                Text(String(format: "采样率 %.0f Hz", sampleRate))
                    .font(.system(size: 13).monospacedDigit())
                    .foregroundColor(Theme.ink)
                Slider(value: $sampleRate,
                       in: SessionRecorder.minRateHz...SessionRecorder.maxRateHz,
                       step: 10)
                    .tint(Theme.accent)
                    .disabled(recorder.recording)
            }
            Text("100 Hz 与固件霍尔角度传感器的 I2C 读取周期一致（每 10 ms）")
                .font(.system(size: 11))
                .foregroundColor(Theme.sub)

            HStack(spacing: 8) {
                PrimaryButton(label: recorder.recording ? "停止" : "开始记录",
                              color: Theme.danger,
                              enabled: motion.phase == .locked || recorder.recording) {
                    if recorder.recording {
                        recorder.stop()
                    } else {
                        let id = node
                        recorder.start(node: id,
                                       rateHz: sampleRate,
                                       profile: currentProfile,
                                       imuAngle: { [weak motion] in motion?.angleDeg },
                                       nodeState: { [weak ble] in ble?.nodeState(id) ?? .init() })
                    }
                }
                PrimaryButton(label: "导出 CSV",
                              color: Theme.ink,
                              enabled: !recorder.recording && recorder.sampleCount > 0) {
                    if let u = recorder.exportURL() { share = ShareItems(urls: [u]) }
                }
            }
            Text("\(recorder.sampleCount) 个样本" +
                 (recorder.savedURL.map { " · 已保存 \($0.lastPathComponent)" } ?? ""))
                .font(.system(size: 12).monospacedDigit())
                .foregroundColor(Theme.sub)

            if !recorder.chart.isEmpty {
                comparisonChart
            }
        }
    }

    /// IMU truth vs hall (gateway) angle over the recording.
    private var comparisonChart: some View {
        VStack(alignment: .leading, spacing: 4) {
            Chart {
                ForEach(recorder.chart) { p in
                    if let v = p.imuDeg {
                        LineMark(x: .value("时间 (s)", p.t),
                                 y: .value("角度 (°)", v))
                            .foregroundStyle(by: .value("序列", "IMU 真实角"))
                    }
                }
                ForEach(recorder.chart) { p in
                    if let v = p.hallDeg {
                        LineMark(x: .value("时间 (s)", p.t),
                                 y: .value("角度 (°)", v))
                            .foregroundStyle(by: .value("序列", "霍尔角"))
                    }
                }
            }
            .chartForegroundStyleScale([
                "IMU 真实角": Theme.accent,
                "霍尔角": Theme.danger,
            ])
            .chartLegend(position: .top, alignment: .leading)
            .frame(height: 180)
        }
    }

}

// MARK: - share sheet helpers

/// One or more files handed to the system share sheet.
struct ShareItems: Identifiable {
    let id = UUID()
    let urls: [URL]
}

struct ShareSheet: UIViewControllerRepresentable {
    let urls: [URL]
    func makeUIViewController(context: Context) -> UIActivityViewController {
        UIActivityViewController(activityItems: urls, applicationActivities: nil)
    }
    func updateUIViewController(_ vc: UIActivityViewController, context: Context) {}
}
