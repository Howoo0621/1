/*
 iPhone 原生 BLE 控制 App（重构优化版）
 1. 结构优化：修复代码堆叠，逻辑清晰。
 2. 交互优化：连接成功后自动收起设备列表，节省屏幕空间。
 3. 日志优化：支持“全部/发送/接收/系统”筛选，且新消息自动滚动到底部。
 */

import SwiftUI
import CoreBluetooth

// MARK: - 数据模型
struct Dev: Identifiable {
    let p: CBPeripheral
    let name: String
    let rssi: NSNumber
    var id: UUID { p.identifier }
}

struct Motor: Identifiable {
    let id: Int
    var pos = "--"
    var st = "offline"
}

struct Log: Identifiable, Equatable {
    let id = UUID()
    let t = Date()
    let k: String // 类别：发送, 接收, 提示, 错误
    let m: String
}

struct MemorySlot: Identifiable, Codable, Equatable {
    let id: Int
    var heights: [Double]
    var timestamp: String
    var time: TimeInterval
    
    enum CodingKeys: String, CodingKey {
        case id, heights, angles, timestamp, time
    }
    
    init(id: Int, heights: [Double], timestamp: String, time: TimeInterval) {
        self.id = id
        self.heights = heights
        self.timestamp = timestamp
        self.time = time
    }
    
    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        id = try c.decode(Int.self, forKey: .id)
        let raw = try c.decodeIfPresent([Double].self, forKey: .heights)
            ?? c.decode([Double].self, forKey: .angles)
        heights = HeightMap.normalizeStored(raw)
        timestamp = try c.decode(String.self, forKey: .timestamp)
        time = try c.decode(TimeInterval.self, forKey: .time)
    }
    
    func encode(to encoder: Encoder) throws {
        var c = encoder.container(keyedBy: CodingKeys.self)
        try c.encode(id, forKey: .id)
        try c.encode(heights, forKey: .heights)
        try c.encode(timestamp, forKey: .timestamp)
        try c.encode(time, forKey: .time)
    }
}

enum HeightMap {
    static let maxValue = 254
    static let angleMaxDeg: Double = 75
    
    static func fromAngle(_ deg: Double) -> Int {
        let clamped = min(angleMaxDeg, max(0, deg))
        let sinMax = sin(angleMaxDeg * .pi / 180)
        guard sinMax > 0 else { return 0 }
        let ratio = sin(clamped * .pi / 180) / sinMax
        return Int((Double(maxValue) * min(1, max(0, ratio))).rounded())
    }
    
    static func displayText(_ height: Int) -> String {
        guard height >= 0 else { return "--" }
        let pct = Double(height) / Double(maxValue) * 100.0
        return String(format: "%.1f%% (%d)", pct, height)
    }
    
    static func extractHeight(from json: [String: Any]) -> Int? {
        if let h = json["height"] as? Int { return h }
        if let h = json["height"] as? Double { return Int(h.rounded()) }
        if let pos = json["pos"] as? Double {
            return pos <= 90 ? fromAngle(pos) : Int(pos.rounded())
        }
        if let pos = json["pos"] as? Int {
            let d = Double(pos)
            return d <= 90 ? fromAngle(d) : pos
        }
        if let angle = json["angle"] as? Double { return fromAngle(angle) }
        return nil
    }
    
    static func normalizeStored(_ values: [Double]) -> [Double] {
        let positives = values.filter { $0 >= 0 }
        guard let maxV = positives.max(), maxV <= angleMaxDeg else { return values }
        return values.map { $0 < 0 ? $0 : Double(fromAngle($0)) }
    }
}

enum LoopMode: String {
    case idle
    case singleAxis
    case memory
}

// MARK: - 蓝牙管理逻辑
@MainActor final class BLE: NSObject, ObservableObject {
    // 状态控制
    @Published var state = "初始化"
    @Published var connected = false
    @Published var scanning = false
    @Published var devName = "-"
    
    // 数据列表
    @Published var devs: [Dev] = []
    @Published var motors = (1...6).map { Motor(id: $0) }
    @Published var logs: [Log] = []
    
    // 告警管理
    @Published var alarmTitle = "系统正常"
    @Published var alarmMsg = "暂无告警"
    @Published var alarmBad = false
    
    struct CalibPanelRow: Identifiable {
        let id: Int
        var status: String = "等待"
        var fwdAngle: Double?
        var fwdCount: Int?
        var revAngle: Double?
        var revCount: Int?
        var span: Double?
        var updated: String = "—"
    }
    
    private struct CalibLimit {
        var forward: Double?
        var reverse: Double?
    }
    private var calibTrack: [Int: CalibLimit] = [:]
    @Published var calibPanelRows: [CalibPanelRow] = (1...6).map { CalibPanelRow(id: $0) }
    
    private var cm: CBCentralManager!
    private var p: CBPeripheral?
    private var tx: CBCharacteristic?
    private var rx: CBCharacteristic?
    private var buf = ""
    private var pendingScan = false
    
    // 配置参数 (FFE0 服务组)
    private let SVC_UUID = CBUUID(string: "FFE0")
    private let TX_UUID = CBUUID(string: "FFE1")
    private let RX_UUID = CBUUID(string: "FFE2")
    
    override init() {
        super.init()
        resetBluetooth()
    }
    
    func resetBluetooth() {
        pendingScan = false
        scanning = false
        state = "初始化"
        log("提示", "BLE 管理器已初始化")
        cm = CBCentralManager(delegate: self, queue: .main, options: [CBCentralManagerOptionShowPowerAlertKey: true])
    }
    
    func scan() {
        guard cm.state == .poweredOn else {
            if cm.state == .unknown || cm.state == .resetting {
                pendingScan = true
                state = "等待蓝牙就绪"
            } else {
                alarm("蓝牙未就绪", "请在设置中开启蓝牙并允许权限", true)
            }
            return
        }
        startScanNow()
    }
    
    private func startScanNow() {
        devs.removeAll()
        scanning = true
        state = "扫描中"
        cm.scanForPeripherals(withServices: nil, options: [CBCentralManagerScanOptionAllowDuplicatesKey: false])
        
        // 12秒自动停止扫描节省能耗
        DispatchQueue.main.asyncAfter(deadline: .now() + 12) {
            Task { @MainActor in self.stopScan() }
        }
    }
    
    func stopScan() {
        cm.stopScan()
        scanning = false
        if !connected { state = "未连接" }
    }
    
    func connect(_ d: Dev) {
        stopScan()
        p = d.p
        p?.delegate = self
        devName = d.name
        state = "连接中..."
        cm.connect(d.p)
    }
    
    func disconnect() {
        if let p { cm.cancelPeripheralConnection(p) }
    }
    
    @discardableResult func send(_ s: String) -> Bool {
        guard let p, let rx, connected else {
            alarm("未连接", "请先连接设备", true)
            return false
        }
        let data = (s + "\n").data(using: .utf8)!
        p.writeValue(data, for: rx, type: rx.properties.contains(.writeWithoutResponse) ? .withoutResponse : .withResponse)
        log("发送", s)
        return true
    }
    
    func move(heights: [Double], ts: String, limit: String) {
        let timestamp = ts.isEmpty ? String(Int(Date().timeIntervalSince1970 * 1000)) : ts
        var cmd = timestamp + "," + heights.map { String(Int($0)) }.joined(separator: ",")
        if !limit.isEmpty { cmd += "," + limit }
        send(cmd)
    }

    func moveSingle(motorId: Int, height: Double, ts: String, limit: String) {
        let timestamp = ts.isEmpty ? String(Int(Date().timeIntervalSince1970 * 1000)) : ts
        var cmd = timestamp + ","
        for i in 1...6 {
            if i == motorId {
                cmd += String(Int(height))
            } else {
                cmd += "-1"
            }
            if i < 6 { cmd += "," }
        }
        if !limit.isEmpty { cmd += "," + limit }
        send(cmd)
    }
    
    private func resetCalibTrack() {
        calibTrack.removeAll()
        calibPanelRows = (1...6).map {
            CalibPanelRow(id: $0, status: "标定中", updated: calibTimeNow())
        }
    }
    
    private func resetCalibPanel() {
        calibPanelRows = (1...6).map { CalibPanelRow(id: $0) }
    }
    
    func clearCalibPanel() {
        calibTrack.removeAll()
        resetCalibPanel()
    }
    
    private func calibTimeNow() -> String {
        let f = DateFormatter()
        f.dateFormat = "HH:mm:ss"
        return f.string(from: Date())
    }
    
    private func updateCalibPanel(_ id: Int, _ mutate: (inout CalibPanelRow) -> Void) {
        guard let idx = calibPanelRows.firstIndex(where: { $0.id == id }) else { return }
        var row = calibPanelRows[idx]
        mutate(&row)
        row.updated = calibTimeNow()
        calibPanelRows[idx] = row
    }
    
    private func fmtLimitCell(angle: Double?, count: Int?) -> String {
        guard let angle else { return "—" }
        var s = "角 \(fmtCalibAngle(angle))°"
        if let count { s += "\n计数 \(count)" }
        return s
    }
    
    private func jsonDouble(_ j: [String: Any], _ key: String) -> Double? {
        if let v = j[key] as? Double { return v }
        if let n = j[key] as? NSNumber { return n.doubleValue }
        return nil
    }
    
    private func fmtCalibAngle(_ v: Double?) -> String {
        guard let v else { return "--" }
        return String(format: "%.2f", v)
    }
    
    private func handleCalibrationLimit(_ j: [String: Any]) {
        guard let id = j["id"] as? Int,
              let dir = j["direction"] as? String,
              let raw = jsonDouble(j, "raw_angle") else { return }
        var entry = calibTrack[id] ?? CalibLimit()
        if dir == "forward" { entry.forward = raw }
        if dir == "reverse" { entry.reverse = raw }
        calibTrack[id] = entry
        let count = jsonDouble(j, "raw_count").map { Int($0) }
        updateCalibPanel(id) { row in
            row.status = "到限中"
            if dir == "forward" {
                row.fwdAngle = raw
                row.fwdCount = count
            }
            if dir == "reverse" {
                row.revAngle = raw
                row.revCount = count
            }
        }
        let dirText = dir == "forward" ? "正转" : "反转"
        var msg = "原始角: \(fmtCalibAngle(raw))°"
        if let count = jsonDouble(j, "raw_count") {
            msg += "\n传感器计数: \(Int(count)) (0~16383)"
        }
        log("接收", "节点 0\(id) \(dirText)到限，\(msg.replacingOccurrences(of: "\n", with: "，"))")
        alarm("标定进度", "节点 0\(id) \(dirText)到限\n\(msg)", false)
    }
    
    private func formatCalibratedSummary(_ j: [String: Any]) -> String {
        let id = j["id"] as? Int
        var lines: [String] = []
        if let id {
            lines.append("节点 0\(id) 标定完成并已保存")
            let entry = calibTrack[id]
            let rev = jsonDouble(j, "reverse_raw") ?? entry?.reverse
            let fwd = jsonDouble(j, "forward_raw") ?? entry?.forward
            let span = jsonDouble(j, "raw_span")
            if let rev { lines.append("反转极限原始角: \(fmtCalibAngle(rev))°") }
            if let fwd { lines.append("正转极限原始角: \(fmtCalibAngle(fwd))°") }
            if let span { lines.append("两极限原始角行程差: \(fmtCalibAngle(span))° (用于角度映射)") }
            updateCalibPanel(id) { row in
                if let rev { row.revAngle = rev }
                if let fwd { row.fwdAngle = fwd }
                if let span { row.span = span }
                row.status = "已完成"
            }
            calibTrack.removeValue(forKey: id)
        } else {
            lines.append("节点标定完成并已保存")
        }
        return lines.joined(separator: "\n")
    }
    
    // 标定指令封装
    func calibrate() {
        guard send("{\"action\":\"calibrate\"}") else { return }
        resetCalibTrack()
        alarm("系统提示", "自动标定已启动，请等待各节点完成并保存", false)
        motors = motors.map { Motor(id: $0.id, pos: $0.pos, st: "calibrating") }
    }
    
    // CFG 指令封装
    func cfg(_ d: String, _ delay: String, _ pwm: String, _ timeout: String, _ report: String, _ start: String) {
        send("CFG,\(d),\(delay),\(pwm),\(timeout),\(report),\(start)")
    }

    func log(_ k: String, _ m: String) {
        let newLog = Log(k: k, m: m)
        logs.append(newLog)
        if logs.count > 150 { logs.removeFirst() } // 限制日志条数
    }
    
    func alarm(_ t: String, _ m: String, _ bad: Bool) {
        alarmTitle = t; alarmMsg = m; alarmBad = bad
    }
    
    func recv(_ s: String) {
        log("接收", s.trimmingCharacters(in: .whitespacesAndNewlines))
        buf += s
        let lines = buf.components(separatedBy: .newlines)
        buf = lines.last ?? ""
        for l in lines.dropLast() where !l.trimmingCharacters(in: .whitespaces).isEmpty {
            parse(l)
        }
    }
    
    private func parse(_ l: String) {
        guard let data = l.data(using: .utf8),
              let j = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else { return }
        
        let st = j["status"] as? String
        
        // 自动标定处理
        if st == "calibration_started" {
            resetCalibTrack()
            alarm("系统提示", "自动标定已启动，请等待各节点完成并保存", false)
            motors = motors.map { Motor(id: $0.id, pos: $0.pos, st: "calibrating") }
            return
        }
        if st == "calibration_limit" {
            handleCalibrationLimit(j)
            return
        }
        if st == "calibrated" {
            let id = j["id"] as? Int
            if let id, let i = motors.firstIndex(where: { $0.id == id }) {
                motors[i].st = "standby"
            }
            let summary = formatCalibratedSummary(j)
            log("接收", summary)
            alarm("标定完成", summary, false)
            return
        }
        if st == "calibration_failed" {
            if let id = j["id"] as? Int {
                updateCalibPanel(id) { $0.status = "失败" }
            }
            if let id = j["id"] as? Int, let i = motors.firstIndex(where: { $0.id == id }) {
                motors[i].st = "error"
            }
            alarm("标定失败", (j["msg"] as? String) ?? "请检查机械限位、电源和编码器", true)
            return
        }
        if st == "calibration_complete" {
            motors = motors.map { Motor(id: $0.id, pos: $0.pos, st: "standby") }
            log("接收", "所有节点标定完成")
            alarm("标定完成", "所有节点已完成自动标定并保存", false)
            return
        }
        if st == "calibration_timeout" {
            alarm("标定超时", (j["msg"] as? String) ?? "标定在限定时间内未完成，请检查机械限位、电源与编码器", true)
            return
        }
        if st == "queue_skip" {
            let idTxt = (j["id"] as? Int).map { "节点 0\($0)" } ?? "节点"
            if let id = j["id"] as? Int, let i = motors.firstIndex(where: { $0.id == id }) { motors[i].st = "stalled" }
            alarm("队列跳过", "\(idTxt) 因堵转被跳过：\((j["msg"] as? String) ?? "")", false)
            return
        }
        if st == "sensor_error" {
            let idTxt = (j["id"] as? Int).map { "节点 0\($0)" } ?? "节点"
            if let id = j["id"] as? Int, let i = motors.firstIndex(where: { $0.id == id }) { motors[i].st = "sensor_error" }
            alarm("传感器故障", (j["msg"] as? String) ?? "\(idTxt) 编码器读取失败", true)
            return
        }
        if st == "sensor_recovered" {
            let idTxt = (j["id"] as? Int).map { "节点 0\($0)" } ?? "节点"
            if let id = j["id"] as? Int, let i = motors.firstIndex(where: { $0.id == id }) { motors[i].st = "standby" }
            log("接收", "\(idTxt) 编码器已恢复")
            return
        }
        if st == "config_updated" {
            let f: (String) -> String = { k in (j[k] as? NSNumber)?.stringValue ?? "未知" }
            let pwm = (j["min_pwm"] as? NSNumber)?.doubleValue ?? 0
            let pct = pwm > 0 ? String(format: "%.1f", pwm / 100) : "未知"
            alarm("配置已生效",
                  "高度限幅 \(f("max_diff"))，延时 \(f("delay"))ms，死区 \(pct)%，超时 \(f("timeout"))s，上报 \(f("report_rate"))s，启动间隔 \(f("motor_start_delay"))ms",
                  false)
            return
        }

        if st == "calibration_status" {
            if let results = j["results"] as? [String: String] {
                let summary = results.keys.sorted().map { "节点 0\($0): \(results[$0] ?? "unknown")" }.joined(separator: "\n")
                alarm("标定状态", summary.isEmpty ? "暂无标定结果" : summary, false)
            }
            return
        }
        
        if let id = j["id"] as? Int,
           let i = motors.firstIndex(where: { $0.id == id }),
           let h = HeightMap.extractHeight(from: j) {
            motors[i].pos = HeightMap.displayText(h)
            motors[i].st = st ?? "ok"
        }
        
        // 错误处理
        if st == "error" || st == "estop_triggered" {
            alarm("系统警告", (j["msg"] as? String) ?? "未知错误", true)
        }
    }
}

// MARK: - 蓝牙代理实现
extension BLE: CBCentralManagerDelegate, CBPeripheralDelegate {
    nonisolated func centralManagerDidUpdateState(_ c: CBCentralManager) {
        Task { @MainActor in
            switch c.state {
            case .poweredOn:
                self.state = "蓝牙就绪"
                if self.pendingScan { self.startScanNow() }
            case .poweredOff:
                self.state = "蓝牙关闭"
                self.alarm("蓝牙已关闭", "请打开 iPhone 蓝牙", true)
            case .unauthorized:
                self.state = "未授权"
                self.alarm("权限不足", "请在设置中允许 App 使用蓝牙", true)
            default:
                self.state = "状态未知"
            }
        }
    }

    nonisolated func centralManager(_ c: CBCentralManager, didDiscover p: CBPeripheral, advertisementData: [String: Any], rssi RSSI: NSNumber) {
        Task { @MainActor in
            let name = advertisementData[CBAdvertisementDataLocalNameKey] as? String ?? p.name ?? "未知设备"
            let d = Dev(p: p, name: name, rssi: RSSI)
            if let i = self.devs.firstIndex(where: { $0.id == d.id }) {
                self.devs[i] = d
            } else {
                self.devs.append(d)
            }
        }
    }

    nonisolated func centralManager(_ c: CBCentralManager, didConnect p: CBPeripheral) {
        Task { @MainActor in
            self.connected = true
            self.state = "已连接"
            p.discoverServices([SVC_UUID])
        }
    }
    
    nonisolated func centralManager(_ c: CBCentralManager, didDisconnectPeripheral p: CBPeripheral, error: Error?) {
        Task { @MainActor in
            self.connected = false
            self.state = "已断开"
            self.alarm("设备断开", error?.localizedDescription ?? "BLE 链接已失效", true)
        }
    }

    nonisolated func peripheral(_ p: CBPeripheral, didDiscoverServices error: Error?) {
        if let services = p.services {
            for s in services where s.uuid == SVC_UUID {
                p.discoverCharacteristics([TX_UUID, RX_UUID], for: s)
            }
        }
    }

    nonisolated func peripheral(_ p: CBPeripheral, didDiscoverCharacteristicsFor s: CBService, error: Error?) {
        Task { @MainActor in
            s.characteristics?.forEach { ch in
                if ch.uuid == TX_UUID { self.tx = ch; p.setNotifyValue(true, for: ch) }
                if ch.uuid == RX_UUID { self.rx = ch }
            }
        }
    }

    nonisolated func peripheral(_ p: CBPeripheral, didUpdateValueFor c: CBCharacteristic, error: Error?) {
        if let d = c.value, let s = String(data: d, encoding: .utf8) {
            Task { @MainActor in self.recv(s) }
        }
    }
}

// MARK: - UI 界面
struct ContentView: View {
    @StateObject var ble = BLE()
    @State private var logFilter = "全部"
    
    // 控制参数
    @State private var heights = Array(repeating: 127.0, count: 6)
    @State private var ts = ""
    @State private var lim = ""
    @State private var cfgDiff = "20.0"
    @State private var cfgDelay = "500"
    @State private var cfgPwm = "4500"
    @State private var cfgTimeout = "6"
    @State private var cfgReport = "1"
    @State private var cfgStart = "1500"
    @State private var rawCmd = ""
    @State private var memorySlots: [MemorySlot?] = Array(repeating: nil, count: 3)
    @State private var currentSlot: Int?
    @State private var loopCycles = "3"
    @State private var loopInterval = "1000"
    @State private var singleHeight1 = 0.0
    @State private var singleHeight2 = 254.0
    @State private var loopRunning = false
    @State private var loopPaused = false
    @State private var loopShouldStop = false
    @State private var loopMode: LoopMode = .idle
    @State private var loopStatus = "未运行"

    var body: some View {
        NavigationView {
            ZStack {
                Color(red: 0.08, green: 0.08, blue: 0.14).ignoresSafeArea()
                
                ScrollView {
                    VStack(spacing: 16) {
                        // 1. 扫描与连接模块 (连接成功后折叠)
                        if !ble.connected {
                            scanSection
                        } else {
                            connectedHeader
                        }
                        
                        // 2. 状态反馈
                        alarmHeader
                        calibDataPanel
                        motorStatusGrid
                        
                        // 3. 控制面板
                        controlPanel
                        
                        // 4. 通信日志 (带自动滚动和筛选)
                        logPanel
                    }
                    .padding()
                }
            }
            .navigationTitle("DC Motor Master")
            .navigationBarTitleDisplayMode(.inline)
            .preferredColorScheme(.dark)
            .onAppear(perform: loadMemorySlots)
        }
    }

    // MARK: - UI 子模块
    
    // 扫描区域：未连接时显示
    private var scanSection: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                Text("搜索设备").font(.headline)
                Spacer()
                if ble.scanning { ProgressView() }
            }
            
            HStack {
                Button(ble.scanning ? "扫描中..." : "开始扫描") { ble.scan() }
                    .buttonStyle(.borderedProminent)
                    .disabled(ble.scanning)
                
                Button("重置") { ble.resetBluetooth() }
                    .buttonStyle(.bordered)
            }
            
            if !ble.devs.isEmpty {
                Divider().background(Color.gray)
                ForEach(ble.devs) { d in
                    Button(action: { ble.connect(d) }) {
                        HStack {
                            VStack(alignment: .leading) {
                                Text(d.name).bold()
                                Text(d.p.identifier.uuidString.prefix(8)).font(.caption2).foregroundColor(.gray)
                            }
                            Spacer()
                            Text("\(d.rssi) dBm").font(.caption).foregroundColor(.orange)
                        }
                        .padding(8)
                        .background(Color.white.opacity(0.05))
                        .cornerRadius(8)
                    }
                }
            }
        }
        .padding()
        .background(Color(red: 0.16, green: 0.16, blue: 0.23))
        .cornerRadius(12)
    }
    
    // 连接成功后的头部
    private var connectedHeader: some View {
        HStack {
            Image(systemName: "link").foregroundColor(.green)
            Text("已连接: \(ble.devName)").bold()
            Spacer()
            Button("断开") { ble.disconnect() }
                .foregroundColor(.red).font(.caption).padding(6).background(Color.red.opacity(0.1)).cornerRadius(6)
        }
        .padding()
        .background(Color.green.opacity(0.1))
        .cornerRadius(10)
    }

    private var alarmHeader: some View {
        HStack {
            Image(systemName: ble.alarmBad ? "exclamationmark.triangle.fill" : "checkmark.circle.fill")
                .foregroundColor(ble.alarmBad ? .red : .green)
            VStack(alignment: .leading) {
                Text(ble.alarmTitle).font(.subheadline).bold()
                Text(ble.alarmMsg).font(.caption2).opacity(0.8)
            }
            Spacer()
            if ble.alarmBad {
                Button("清除") { ble.alarmTitle = "系统正常"; ble.alarmBad = false }
                    .font(.caption).padding(4).background(Color.white.opacity(0.1)).cornerRadius(4)
            }
        }
        .padding()
        .background(ble.alarmBad ? Color.red.opacity(0.15) : Color.white.opacity(0.05))
        .cornerRadius(10)
    }
    
    private func calibStatusColor(_ status: String) -> Color {
        switch status {
        case "已完成": return .green
        case "失败": return .red
        case "标定中", "到限中": return .orange
        default: return .gray
        }
    }
    
    private var calibDataPanel: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack {
                Text("标定传感器数据").font(.headline).foregroundColor(.orange)
                Spacer()
                Button("清空") { ble.clearCalibPanel() }
                    .font(.caption)
                    .padding(.horizontal, 8)
                    .padding(.vertical, 4)
                    .background(Color.white.opacity(0.1))
                    .cornerRadius(6)
            }
            Text("固定记录，不随日志滚动。计数 0~16383，行程差用于角度映射。")
                .font(.caption2)
                .foregroundColor(.gray)
            ForEach(ble.calibPanelRows) { row in
                VStack(alignment: .leading, spacing: 4) {
                    HStack {
                        Text("0x0\(row.id)").font(.caption).bold().foregroundColor(.purple)
                        Text(row.status)
                            .font(.caption2)
                            .foregroundColor(calibStatusColor(row.status))
                        Spacer()
                        Text(row.updated).font(.caption2).foregroundColor(.gray)
                    }
                    HStack(alignment: .top, spacing: 8) {
                        VStack(alignment: .leading, spacing: 2) {
                            Text("正转").font(.caption2).foregroundColor(.gray)
                            Text(fmtLimitCell(angle: row.fwdAngle, count: row.fwdCount))
                                .font(.system(size: 11, design: .monospaced))
                        }
                        .frame(maxWidth: .infinity, alignment: .leading)
                        VStack(alignment: .leading, spacing: 2) {
                            Text("反转").font(.caption2).foregroundColor(.gray)
                            Text(fmtLimitCell(angle: row.revAngle, count: row.revCount))
                                .font(.system(size: 11, design: .monospaced))
                        }
                        .frame(maxWidth: .infinity, alignment: .leading)
                        VStack(alignment: .leading, spacing: 2) {
                            Text("行程差").font(.caption2).foregroundColor(.gray)
                            Text(row.span != nil ? "\(String(format: "%.2f", row.span!))°" : "—")
                                .font(.system(size: 11, design: .monospaced))
                                .foregroundColor(.green)
                        }
                        .frame(width: 56, alignment: .leading)
                    }
                }
                .padding(8)
                .background(Color.white.opacity(0.04))
                .cornerRadius(8)
            }
        }
        .padding()
        .background(Color(red: 0.16, green: 0.16, blue: 0.23))
        .cornerRadius(12)
    }
    
    private func fmtLimitCell(angle: Double?, count: Int?) -> String {
        guard let angle else { return "—" }
        var s = String(format: "角 %.2f°", angle)
        if let count { s += "\n计数 \(count)" }
        return s
    }

    private var motorStatusGrid: some View {
        LazyVGrid(columns: [GridItem(.flexible()), GridItem(.flexible()), GridItem(.flexible())], spacing: 8) {
            ForEach(ble.motors) { m in
                VStack {
                    Text("Node 0\(m.id)").font(.caption2).foregroundColor(.gray)
                    Text(m.pos).font(.system(.body, design: .monospaced)).foregroundColor(.green).bold()
                    Text(m.st).font(.system(size: 10)).opacity(0.7)
                }
                .frame(maxWidth: .infinity)
                .padding(.vertical, 8)
                .background(Color.white.opacity(0.07))
                .cornerRadius(8)
            }
        }
    }

    private var controlPanel: some View {
        VStack(spacing: 12) {
            DisclosureGroup("运动控制与配置") {
                VStack(spacing: 10) {
                    Group {
                        TextField("时间戳 (留空自动)", text: $ts).textFieldStyle(.roundedBorder)
                        TextField("动态限幅 (可选)", text: $lim).textFieldStyle(.roundedBorder)
                    }
                    .foregroundColor(.black)
                    
                    ForEach(0..<6) { i in
                        HStack {
                            Text("ID \(i+1)").font(.caption).frame(width: 30)
                            Slider(value: $heights[i], in: 0...254, step: 1)
                            Text(HeightMap.displayText(Int(heights[i]))).font(.system(.caption, design: .monospaced)).frame(width: 92, alignment: .trailing)
                            Button("单发") {
                                ble.moveSingle(motorId: i+1, height: heights[i], ts: ts, limit: lim)
                            }
                            .buttonStyle(.bordered)
                            .tint(.orange)
                            .controlSize(.small)
                        }
                    }
                    
                    Button("下发运动指令") { ble.move(heights: heights, ts: ts, limit: lim) }
                        .buttonStyle(.borderedProminent).tint(.green)
                    
                    memorySection
                    loopSection
                    
                    Divider().padding(.vertical, 5)
                    
                    VStack(spacing: 8) {
                        HStack {
                            btnSmall("查询", .blue) { ble.send("{\"action\":\"query\"}") }
                            btnSmall("急停", .red) { ble.send("{\"action\":\"estop\"}") }
                        }
                        Button("发送 CFG 配置") { ble.cfg(cfgDiff, cfgDelay, cfgPwm, cfgTimeout, cfgReport, cfgStart) }
                            .buttonStyle(.bordered).tint(.cyan)
                    }
                }
                .padding(.top, 10)
            }
        }
        .padding()
        .background(Color.white.opacity(0.05))
        .cornerRadius(12)
    }

    private var memorySection: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                Text("高度记忆槽").font(.headline).foregroundColor(.cyan)
                Spacer()
                ForEach(1...3, id: \.self) { slotId in
                    Button("存槽\(slotId)") { saveCurrentHeights(to: slotId) }
                        .buttonStyle(.borderedProminent)
                        .tint(.cyan)
                        .controlSize(.mini)
                }
            }
            
            ForEach(0..<3) { index in
                memorySlotRow(slotId: index + 1, slot: memorySlots[index])
            }
        }
        .padding(.top, 8)
    }

    private func memorySlotRow(slotId: Int, slot: MemorySlot?) -> some View {
        HStack(alignment: .center) {
            Button(action: { loadMemorySlot(slotId) }) {
                VStack(alignment: .leading, spacing: 4) {
                    Text("记忆槽 \(slotId)")
                        .font(.subheadline)
                        .bold()
                        .foregroundColor(currentSlot == slotId ? .green : .purple)
                    if let slot {
                        Text(slot.heights.enumerated().map { "M\($0.offset + 1): \(HeightMap.displayText(Int($0.element)))" }.joined(separator: "  "))
                            .font(.system(size: 11, design: .monospaced))
                            .foregroundColor(.white)
                            .lineLimit(2)
                        Text(slot.timestamp)
                            .font(.caption2)
                            .foregroundColor(.gray)
                    } else {
                        Text("空")
                            .font(.caption)
                            .foregroundColor(.gray)
                    }
                }
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            .buttonStyle(.plain)
            
            Button("清除") { clearMemorySlot(slotId) }
                .buttonStyle(.bordered)
                .tint(.red)
                .controlSize(.mini)
                .disabled(slot == nil)
        }
        .padding(10)
        .background(currentSlot == slotId ? Color.green.opacity(0.12) : Color.white.opacity(0.06))
        .overlay(
            RoundedRectangle(cornerRadius: 8)
                .stroke(currentSlot == slotId ? Color.green : Color.gray.opacity(0.35), lineWidth: 1)
        )
        .cornerRadius(8)
    }

    private var loopSection: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text("循环测试控制").font(.headline).foregroundColor(.yellow)
            
            HStack(spacing: 10) {
                TextField("循环次数", text: $loopCycles)
                    .keyboardType(.numberPad)
                    .textFieldStyle(.roundedBorder)
                    .foregroundColor(.black)
                TextField("间隔 ms", text: $loopInterval)
                    .keyboardType(.numberPad)
                    .textFieldStyle(.roundedBorder)
                    .foregroundColor(.black)
            }
            
            HStack {
                VStack(alignment: .leading) {
                    Text("单轴高度1: \(HeightMap.displayText(Int(singleHeight1)))").font(.caption).foregroundColor(.gray)
                    Slider(value: $singleHeight1, in: 0...254, step: 1)
                }
                VStack(alignment: .leading) {
                    Text("单轴高度2: \(HeightMap.displayText(Int(singleHeight2)))").font(.caption).foregroundColor(.gray)
                    Slider(value: $singleHeight2, in: 0...254, step: 1)
                }
            }
            
            Text("状态：\(loopStatus)")
                .font(.caption)
                .foregroundColor(loopRunning ? .yellow : .gray)
            
            HStack {
                Button(loopMode == .singleAxis && loopRunning ? "单轴运行中" : "单轴循环测试") {
                    Task { await runSingleAxisLoop() }
                }
                .buttonStyle(.borderedProminent)
                .tint(.yellow)
                .disabled(loopRunning)
                
                Button(loopMode == .memory && loopRunning ? "记忆槽运行中" : "记忆槽循环测试") {
                    Task { await runMemoryLoop() }
                }
                .buttonStyle(.borderedProminent)
                .tint(.orange)
                .disabled(loopRunning)
            }
            
            HStack {
                Button(loopPaused ? "继续" : "暂停") { pauseLoop() }
                    .buttonStyle(.bordered)
                    .tint(.gray)
                    .disabled(!loopRunning)
                Button("停止") { stopLoop() }
                    .buttonStyle(.borderedProminent)
                    .tint(.red)
                    .disabled(!loopRunning)
            }
        }
        .padding(.top, 8)
    }

    private var logPanel: some View {
        VStack(alignment: .leading) {
            HStack {
                Text("通信日志").font(.headline)
                Spacer()
                Picker("筛选", selection: $logFilter) {
                    ForEach(["全部", "发送", "接收", "提示"], id: \.self) { Text($0) }
                }
                .pickerStyle(.segmented).frame(width: 180)
            }
            
            ScrollViewReader { proxy in
                ScrollView {
                    LazyVStack(alignment: .leading, spacing: 6) {
                        ForEach(ble.logs.filter { logFilter == "全部" || $0.k == logFilter }) { log in
                            HStack(alignment: .top) {
                                Text("[\(log.k)]")
                                    .foregroundColor(log.k == "发送" ? .purple : log.k == "接收" ? .green : .orange)
                                    .font(.system(size: 10, weight: .bold))
                                Text(log.m)
                                    .font(.system(size: 11, design: .monospaced))
                                Spacer()
                                Text(log.t, style: .time).font(.system(size: 9)).foregroundColor(.gray)
                            }
                            .padding(6)
                            .background(Color.black.opacity(0.2))
                            .cornerRadius(6)
                            .id(log.id)
                        }
                    }
                }
                .frame(height: 250)
                .onChange(of: ble.logs) { _ in
                    if let last = ble.logs.last {
                        withAnimation { proxy.scrollTo(last.id, anchor: .bottom) }
                    }
                }
            }
            
            HStack {
                TextField("手动命令", text: $rawCmd).textFieldStyle(.roundedBorder).foregroundColor(.black)
                Button("发送") { ble.send(rawCmd); rawCmd = "" }.buttonStyle(.borderedProminent)
                Button("清空") { ble.logs.removeAll() }.buttonStyle(.bordered)
            }
        }
        .padding()
        .background(Color.black.opacity(0.3))
        .cornerRadius(12)
    }

    private func btnSmall(_ t: String, _ c: Color, _ a: @escaping () -> Void) -> some View {
        Button(t, action: a).controlSize(.small).buttonStyle(.borderedProminent).tint(c)
    }

    private func loadMemorySlots() {
        for slotId in 1...3 {
            guard let data = UserDefaults.standard.data(forKey: memoryKey(slotId)),
                  let slot = try? JSONDecoder().decode(MemorySlot.self, from: data) else { continue }
            memorySlots[slotId - 1] = slot
        }
    }

    private func saveCurrentHeights(to slotId: Int) {
        let formatter = DateFormatter()
        formatter.dateStyle = .short
        formatter.timeStyle = .medium
        let slot = MemorySlot(id: slotId, heights: heights, timestamp: formatter.string(from: Date()), time: Date().timeIntervalSince1970)
        memorySlots[slotId - 1] = slot
        currentSlot = slotId
        persist(slot)
        ble.log("提示", "已保存当前高度到记忆槽 \(slotId)")
    }

    private func loadMemorySlot(_ slotId: Int) {
        guard let slot = memorySlots[slotId - 1] else {
            ble.alarm("记忆槽为空", "记忆槽 \(slotId) 暂无高度数据", true)
            return
        }
        heights = normalizedHeights(slot.heights)
        currentSlot = slotId
        ble.log("提示", "已加载记忆槽 \(slotId) 的高度数据")
    }

    private func clearMemorySlot(_ slotId: Int) {
        memorySlots[slotId - 1] = nil
        UserDefaults.standard.removeObject(forKey: memoryKey(slotId))
        if currentSlot == slotId { currentSlot = nil }
        ble.log("提示", "已清除记忆槽 \(slotId)")
    }

    private func persist(_ slot: MemorySlot) {
        guard let data = try? JSONEncoder().encode(slot) else { return }
        UserDefaults.standard.set(data, forKey: memoryKey(slot.id))
    }

    private func memoryKey(_ slotId: Int) -> String {
        "motor_memory_slot_\(slotId)"
    }

    private func normalizedHeights(_ source: [Double]) -> [Double] {
        var result = Array(repeating: 127.0, count: 6)
        let converted = HeightMap.normalizeStored(source)
        for index in 0..<min(6, converted.count) {
            result[index] = converted[index]
        }
        return result
    }

    private func validatedLoopParams() -> (cycles: Int, intervalMs: Int)? {
        let cycles = max(1, min(Int(loopCycles) ?? 3, 100))
        let intervalMs = max(100, Int(loopInterval) ?? 1000)
        loopCycles = String(cycles)
        loopInterval = String(intervalMs)
        guard ble.connected else {
            ble.alarm("未连接", "请先连接设备", true)
            return nil
        }
        guard !loopRunning else {
            ble.alarm("循环测试运行中", "请先停止当前测试", true)
            return nil
        }
        return (cycles, intervalMs)
    }

    private func runSingleAxisLoop() async {
        guard let params = validatedLoopParams() else { return }
        loopRunning = true
        loopPaused = false
        loopShouldStop = false
        loopMode = .singleAxis
        ble.log("提示", "启动单轴循环测试：共 \(params.cycles) 轮，间隔 \(params.intervalMs)ms")
        defer { finishLoop(defaultStatus: loopShouldStop ? "单轴循环测试已停止" : "单轴循环测试完成") }

        for cycle in 1...params.cycles {
            if loopShouldStop { break }
            ble.log("提示", "开始第 \(cycle) 轮单轴测试")
            for motorId in 1...6 {
                if loopShouldStop { break }
                await waitIfPaused()
                if loopShouldStop { break }
                loopStatus = "单轴 [\(cycle)/\(params.cycles)] M\(motorId) → \(HeightMap.displayText(Int(singleHeight1)))"
                ble.moveSingle(motorId: motorId, height: singleHeight1, ts: "", limit: lim)
                await interruptibleSleep(milliseconds: params.intervalMs)

                await waitIfPaused()
                if loopShouldStop { break }
                loopStatus = "单轴 [\(cycle)/\(params.cycles)] M\(motorId) → \(HeightMap.displayText(Int(singleHeight2)))"
                ble.moveSingle(motorId: motorId, height: singleHeight2, ts: "", limit: lim)
                await interruptibleSleep(milliseconds: params.intervalMs)
            }
        }
    }

    private func runMemoryLoop() async {
        guard let params = validatedLoopParams() else { return }
        let slots = memorySlots.compactMap { $0 }
        guard !slots.isEmpty else {
            ble.alarm("没有可用记忆槽", "请先保存高度数据", true)
            return
        }

        loopRunning = true
        loopPaused = false
        loopShouldStop = false
        loopMode = .memory
        ble.log("提示", "启动记忆槽循环测试：共 \(params.cycles) 轮，\(slots.count) 个槽位，间隔 \(params.intervalMs)ms")
        defer { finishLoop(defaultStatus: loopShouldStop ? "记忆槽循环测试已停止" : "记忆槽循环测试完成") }

        for cycle in 1...params.cycles {
            if loopShouldStop { break }
            ble.log("提示", "开始第 \(cycle) 轮记忆槽测试")
            for slot in slots {
                if loopShouldStop { break }
                await waitIfPaused()
                if loopShouldStop { break }
                loopStatus = "记忆槽 [\(cycle)/\(params.cycles)] 槽位\(slot.id)"
                ble.move(heights: normalizedHeights(slot.heights), ts: "", limit: lim)
                ble.log("提示", "下发记忆槽 \(slot.id)：[\(slot.heights.map { String(Int($0)) }.joined(separator: ", "))]")
                await interruptibleSleep(milliseconds: params.intervalMs)
            }
        }
    }

    private func waitIfPaused() async {
        while loopPaused && !loopShouldStop {
            try? await Task.sleep(nanoseconds: 100_000_000)
        }
    }

    private func interruptibleSleep(milliseconds: Int) async {
        var elapsed = 0
        while elapsed < milliseconds && !loopShouldStop {
            await waitIfPaused()
            if loopShouldStop { break }
            let step = min(100, milliseconds - elapsed)
            try? await Task.sleep(nanoseconds: UInt64(step) * 1_000_000)
            elapsed += step
        }
    }

    private func pauseLoop() {
        guard loopRunning else { return }
        loopPaused.toggle()
        loopStatus = loopPaused ? "已暂停" : "继续运行"
        ble.log("提示", loopPaused ? "循环测试已暂停" : "循环测试继续运行")
    }

    private func stopLoop() {
        guard loopRunning else { return }
        loopShouldStop = true
        loopPaused = false
        loopStatus = "正在停止..."
        ble.log("提示", "正在停止循环测试")
    }

    private func finishLoop(defaultStatus: String) {
        ble.log("提示", defaultStatus)
        loopStatus = defaultStatus
        loopRunning = false
        loopPaused = false
        loopShouldStop = false
        loopMode = .idle
    }
}

// MARK: - 程序入口
@main struct DCMotorApp: App {
    var body: some Scene { WindowGroup { ContentView() } }
}