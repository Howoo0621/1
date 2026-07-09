/*
 iPhone 原生 BLE 控制 App（重构优化版）
 1. 结构优化：修复代码堆叠，逻辑清晰。
 2. 交互优化：连接成功后自动收起设备列表，节省屏幕空间。
 3. 日志优化：支持“全部/发送/接收/提示/警告/错误”筛选，新消息自动滚动到底部，可一键暂停滚动。
 */

import SwiftUI
import CoreBluetooth

// MARK: - 设计系统 (On-inspired engineered Swiss minimalism)
enum Theme {
    static let paper  = Color(red: 0.949, green: 0.945, blue: 0.925)  // #F2F1EC
    static let paper2 = Color(red: 0.918, green: 0.910, blue: 0.882)  // #EAE8E1
    static let card   = Color.white
    static let ink    = Color(red: 0.039, green: 0.039, blue: 0.039)  // #0A0A0A
    static let mut    = Color(red: 0.431, green: 0.431, blue: 0.408)  // #6E6E68
    static let dim    = Color(red: 0.604, green: 0.604, blue: 0.576)  // #9A9A93
    static let line   = Color(red: 0.847, green: 0.839, blue: 0.804)  // #D8D6CD
    static let signal = Color(red: 1.0, green: 0.302, blue: 0.0)      // #FF4D00
    static let ok     = Color(red: 0.118, green: 0.478, blue: 0.267)  // #1E7A44

    // 圆角设计令牌
    static let rCard: CGFloat = 18
    static let rControl: CGFloat = 11
}

// MARK: - 玻璃卡片处理 (Native Liquid Glass on iOS 26+, material fallback below)
extension View {
    @ViewBuilder
    func glassCard(radius: CGFloat = Theme.rCard) -> some View {
        if #available(iOS 26.0, *) {
            self.glassEffect(.regular, in: .rect(cornerRadius: radius))
        } else {
            self
                .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: radius, style: .continuous))
                .overlay(
                    RoundedRectangle(cornerRadius: radius, style: .continuous)
                        .stroke(Theme.line, lineWidth: 1)
                )
        }
    }
}

// MARK: - 背景 (subtle static backdrop so glass has something to refract)
struct PaperBackdrop: View {
    var body: some View {
        ZStack {
            Theme.paper
            RadialGradient(
                colors: [Theme.signal.opacity(0.06), .clear],
                center: .topLeading, startRadius: 0, endRadius: 420
            )
            .blur(radius: 60)
            RadialGradient(
                colors: [Theme.paper2, .clear],
                center: .bottomTrailing, startRadius: 0, endRadius: 480
            )
            .blur(radius: 60)
        }
        .ignoresSafeArea()
    }
}

// 数据模型
struct Dev: Identifiable, Equatable {
    let p: CBPeripheral
    let name: String
    let rssi: NSNumber
    var id: UUID { p.identifier }

    static func == (lhs: Dev, rhs: Dev) -> Bool {
        lhs.p.identifier == rhs.p.identifier
            && lhs.name == rhs.name
            && lhs.rssi == rhs.rssi
    }
}

struct Motor: Identifiable {
    let id: Int
    var pos = "--"
    var st = "offline"
}

struct Log: Identifiable, Equatable {
    let id = UUID()
    let t = Date()
    let k: String // 类别：发送, 接收, 提示, 警告, 错误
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
    
    struct CalibPanelRow: Identifiable, Equatable {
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
    private var calibWatchdog: Task<Void, Never>?
    /// 主控固件的标定硬超时是 30s（CALIBRATION_TIMEOUT_MS）。本地看门狗取 40s：
    /// 正常时主控的 calibration_complete / calibration_timeout 一定先到；只有
    /// 该终态 BLE 通知丢失（通知不重传）或主控广播失败后静默清态时，才由本地
    /// 兜底结束界面上的标定状态，否则面板会永远停在"标定中"。
    private let calibWatchdogSeconds: UInt64 = 40
    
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
        // Prefer a write-WITH-response. CoreBluetooth silently truncates a
        // write-without-response to the negotiated ATT-MTU payload (often only
        // ~20–24 B right after connecting). That let short JSON commands
        // (query/estop/calibrate, <24 B) through while quietly clipping the
        // longer motion CSV (~38 B) and `CFG` (~27 B) lines — so the motor never
        // moved and config never applied. A with-response write is delivered as
        // a proper (segmented as needed) GATT write up to 512 B and is ack'd.
        // FFE2 advertises WRITE, so fall back to without-response only if it
        // somehow lacks that property.
        let writeType: CBCharacteristicWriteType =
            rx.properties.contains(.write) ? .withResponse : .withoutResponse
        p.writeValue(data, for: rx, type: writeType)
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

    // MARK: - 下发监督：确保每个电机都收到指令并到位，未到位自动重发
    /// 到位容差（高度 0~254）。从机到位死区 0.3° ≈ 1~2 个高度单位，
    /// 加上角度→高度换算的舍入，8 已足够宽松且仍有意义（约 3% 行程）。
    private let arriveTolerance = 8
    /// 每个电机的最大自动重发次数。
    private let maxResendAttempts = 3
    /// 单轮（一个指令队列）的兜底等待时间，按本轮电机数缩放：主控对每个电机
    /// 最多等 10s 到位 + 1.5s 启动间隔。提前收到 queue_complete 立即结束等待；
    /// 超时过短会在队列还在跑时就重发、把队列清掉，宁可放宽。
    private func roundTimeout(motorCount: Int) -> Double {
        Double(motorCount) * 12.0 + 5.0
    }

    @Published var dispatchStatus = ""
    private var superviseTask: Task<Void, Never>?
    private var superviseTargets: [Int: Int] = [:]
    private var superviseAttempts: [Int: Int] = [:]
    private var lastHeights: [Int: Int] = [:]
    private var queueStarted = false
    private var queueFinished = false

    /// 下发运动指令并监督执行：先发全量 6 电机指令，队列结束后核对每个
    /// 电机上报的高度，对未到位的电机逐个重发单电机指令（等效于原 单发），
    /// 直到全部到位或重试用尽。
    func dispatchAll(heights: [Double], ts: String, limit: String) {
        guard connected else {
            alarm("未连接", "请先连接设备", true)
            return
        }
        superviseTask?.cancel()
        superviseTargets = Dictionary(uniqueKeysWithValues: (1...6).map { ($0, Int(heights[$0 - 1])) })
        superviseAttempts = [:]
        queueStarted = false
        queueFinished = false
        dispatchStatus = "已下发，等待全部电机到位…"
        move(heights: heights, ts: ts, limit: limit)
        superviseTask = Task { [weak self] in
            await self?.superviseDispatch(limit: limit)
        }
    }

    func cancelSupervision(_ reason: String = "") {
        superviseTask?.cancel()
        superviseTask = nil
        if !reason.isEmpty {
            dispatchStatus = reason
            log("提示", reason)
        }
    }

    private func laggards() -> [Int] {
        superviseTargets.compactMap { id, target in
            guard let h = lastHeights[id] else { return id } // 从未上报 = 未到位
            return abs(h - target) > arriveTolerance ? id : nil
        }.sorted()
    }

    private func superviseDispatch(limit: String) async {
        var motorsInRound = superviseTargets.count
        while !Task.isCancelled {
            // 等待当前指令队列结束（queue_complete / 指令被拒绝的 error / 超时兜底）
            var waited = 0.0
            let timeout = roundTimeout(motorCount: motorsInRound)
            while !queueFinished && waited < timeout && !Task.isCancelled {
                try? await Task.sleep(nanoseconds: 500_000_000)
                waited += 0.5
            }
            if Task.isCancelled { return }

            let missing = laggards()
            if missing.isEmpty {
                dispatchStatus = "全部电机已到位"
                log("提示", "下发运动指令完成：全部电机已到位")
                return
            }
            guard let m = missing.first(where: { (superviseAttempts[$0] ?? 0) < maxResendAttempts }) else {
                let failed = missing.map { "0\($0)" }.joined(separator: ", ")
                dispatchStatus = "节点 \(failed) 未到位（重发已达上限）"
                alarm("运动指令未完成", "节点 \(failed) 多次重发后仍未到位，请检查供电、堵转或标定", true)
                return
            }
            superviseAttempts[m, default: 0] += 1
            let attempt = superviseAttempts[m] ?? 0
            dispatchStatus = "节点 0\(m) 未到位，自动重发（第 \(attempt)/\(maxResendAttempts) 次）"
            log("提示", "节点 0\(m) 未到位（目标 \(superviseTargets[m] ?? -1)），自动重发")
            queueStarted = false
            queueFinished = false
            motorsInRound = 1
            moveSingle(motorId: m, height: Double(superviseTargets[m] ?? 0), ts: "", limit: limit)
        }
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
        stopCalibWatchdog()
        calibTrack.removeAll()
        resetCalibPanel()
    }

    private func startCalibWatchdog() {
        calibWatchdog?.cancel()
        calibWatchdog = Task { [weak self] in
            let seconds = self?.calibWatchdogSeconds ?? 40
            try? await Task.sleep(nanoseconds: seconds * 1_000_000_000)
            guard let self, !Task.isCancelled else { return }
            self.finishCalibration(unresolvedAs: "超时")
            self.alarm("标定超时",
                       "超过 \(seconds)s 未收到主控的标定完成/超时消息，已在本机结束标定状态。\n请检查电机能否转动、机械限位、供电与编码器",
                       true)
        }
    }

    private func stopCalibWatchdog() {
        calibWatchdog?.cancel()
        calibWatchdog = nil
    }

    /// 是否有一轮标定在界面上仍未收尾（看门狗在跑）。
    var calibrationInFlight: Bool { calibWatchdog != nil }

    /// 结束本轮标定的界面状态：未收到结果的节点行标记为给定状态，
    /// 电机状态从 calibrating 收回，防止面板永远停在"标定中"。
    private func finishCalibration(unresolvedAs status: String) {
        stopCalibWatchdog()
        calibTrack.removeAll()
        for row in calibPanelRows where row.status == "标定中" || row.status == "到限中" {
            updateCalibPanel(row.id) { $0.status = status }
        }
        motors = motors.map { $0.st == "calibrating" ? Motor(id: $0.id, pos: $0.pos, st: "standby") : $0 }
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
        cancelSupervision()
        guard send("{\"action\":\"calibrate\"}") else { return }
        resetCalibTrack()
        startCalibWatchdog()
        alarm("系统提示", "自动标定已启动，请等待各节点完成并保存", false)
        motors = motors.map { Motor(id: $0.id, pos: $0.pos, st: "calibrating") }
    }

    // 急停封装：从机收到 ESTOP 会取消进行中的标定且不再上报结果，主控只能
    // 等 30s 超时。界面上立即把未完成的标定行收尾为"已急停"，不留悬挂状态。
    func estop() {
        cancelSupervision("已急停，自动重发已取消")
        if calibrationInFlight {
            finishCalibration(unresolvedAs: "已急停")
            log("提示", "急停已取消进行中的标定")
        }
        send("{\"action\":\"estop\"}")
    }
    
    // CFG 指令封装
    func cfg(_ d: String, _ delay: String, _ pwm: String, _ timeout: String, _ report: String, _ start: String) {
        send("CFG,\(d),\(delay),\(pwm),\(timeout),\(report),\(start)")
    }

    func log(_ k: String, _ m: String) {
        let newLog = Log(k: k, m: m)
        logs.append(newLog)
        if logs.count > 200 { logs.removeFirst(logs.count - 200) } // 限制日志条数
    }
    
    func alarm(_ t: String, _ m: String, _ bad: Bool) {
        alarmTitle = t; alarmMsg = m; alarmBad = bad
        // 错误同时写入通信日志，便于按类别筛选回溯
        if bad { log("错误", "\(t)：\(m.replacingOccurrences(of: "\n", with: "，"))") }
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
            startCalibWatchdog()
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
            // 主控只等在网的节点：不在网的节点行仍停在"标定中"，一并收尾。
            finishCalibration(unresolvedAs: "未上报")
            motors = motors.map { Motor(id: $0.id, pos: $0.pos, st: "standby") }
            log("接收", "所有节点标定完成")
            alarm("标定完成", "所有节点已完成自动标定并保存", false)
            return
        }
        if st == "calibration_timeout" {
            // 收尾面板：不然超时后节点行永远停在"标定中"，看起来标定不会结束。
            finishCalibration(unresolvedAs: "超时")
            alarm("标定超时", (j["msg"] as? String) ?? "标定在限定时间内未完成，请检查机械限位、电源与编码器", true)
            return
        }
        if st == "queue_retry" {
            let idTxt = (j["id"] as? Int).map { "节点 0\($0)" } ?? "节点"
            let attempt = (j["attempt"] as? Int) ?? 0
            if let id = j["id"] as? Int, let i = motors.firstIndex(where: { $0.id == id }) { motors[i].st = "retrying" }
            log("警告", "\(idTxt) 堵转，网关自动重发运动指令（第 \(attempt) 次）")
            return
        }
        if st == "queue_skip" {
            let idTxt = (j["id"] as? Int).map { "节点 0\($0)" } ?? "节点"
            if let id = j["id"] as? Int, let i = motors.firstIndex(where: { $0.id == id }) { motors[i].st = "stalled" }
            log("警告", "\(idTxt) 因堵转被跳过：\((j["msg"] as? String) ?? "")")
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
        
        // 监督轮次跟踪：以本轮指令的 queue_created 为界，丢弃上一队列迟到的
        // queue_complete，避免监督提前核对并用重发打断正在执行的队列。
        if st == "queue_created" {
            queueStarted = true
            return
        }
        if st == "queue_complete" {
            if queueStarted { queueFinished = true }
            return
        }

        // 带 id 的帧是节点周期状态上报（含 status:"error" 的堵转锁存帧，无 msg）。
        // 它不是指令拒绝，绝不能据此结束监督轮次或弹"未知错误"——否则一个
        // 堵转锁存的节点每秒一帧就会把刚下发的队列误判为已结束，监督重发
        // 随即清掉还在执行的队列，表现为"卡在该节点 + 反复未知错误"。
        if let id = j["id"] as? Int,
           let i = motors.firstIndex(where: { $0.id == id }),
           let h = HeightMap.extractHeight(from: j) {
            let newSt = st ?? "ok"
            if newSt == "error" && motors[i].st != "error" {
                log("警告", "节点 0\(id) 上报故障状态（可能堵转）")
            }
            motors[i].pos = HeightMap.displayText(h)
            motors[i].st = newSt
            lastHeights[id] = h
            return
        }

        if st == "estop_triggered" {
            queueFinished = true
            alarm("系统警告", (j["msg"] as? String) ?? "急停已触发", true)
            return
        }

        // 不带 id 的 error = 指令级错误。建队前到达的（相邻限幅、时间戳过期等
        // 拒绝）结束本轮，让监督立即核对；队列执行中的（如单帧 CAN 发送失败）
        // 不结束本轮。
        if st == "error" {
            if !queueStarted { queueFinished = true }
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
            // Only list devices that advertise a usable name — drop the anonymous
            // "未知设备" noise so the scan sheet stays readable.
            guard let name = (advertisementData[CBAdvertisementDataLocalNameKey] as? String) ?? p.name,
                  !name.trimmingCharacters(in: .whitespaces).isEmpty else { return }
            // Only show the motor gateways: keep names containing "BLE"
            // (case-insensitive), e.g. "VeryFun BLE".
            guard name.range(of: "BLE", options: .caseInsensitive) != nil else { return }
            let d = Dev(p: p, name: name, rssi: RSSI)
            if let i = self.devs.firstIndex(where: { $0.id == d.id }) {
                // Avoid churning the scan sheet on every advertisement: only
                // replace when the name changed or the RSSI moved >= 4 dBm.
                let existing = self.devs[i]
                let rssiDelta = abs(existing.rssi.intValue - d.rssi.intValue)
                guard existing.name != d.name || rssiDelta >= 4 else { return }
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
            self.cancelSupervision()
            if self.calibrationInFlight { self.finishCalibration(unresolvedAs: "中断") }
            self.alarm("设备断开", error?.localizedDescription ?? "BLE 链接已失效", true)
        }
    }

    nonisolated func peripheral(_ p: CBPeripheral, didDiscoverServices error: Error?) {
        Task { @MainActor in
            if let services = p.services {
                for s in services where s.uuid == self.SVC_UUID {
                    p.discoverCharacteristics([self.TX_UUID, self.RX_UUID], for: s)
                }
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
    @State private var logAutoScroll = true
    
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
    @State private var showCalibConfirm = false

    var body: some View {
        NavigationView {
            ZStack {
                PaperBackdrop()

                ScrollView {
                    VStack(spacing: 14) {
                        // 1. 扫描与连接模块 (连接成功后折叠)
                        if !ble.connected {
                            scanSection
                        } else {
                            connectedHeader
                        }
                        
                        // 2. 状态反馈（节点实时状态 + 标定数据统一视图）
                        alarmHeader
                        nodeStatusPanel
                        
                        // 3. 控制面板
                        controlPanel
                        
                        // 4. 通信日志 (带自动滚动和筛选)
                        logPanel
                    }
                    .padding()
                }
                .scrollDismissesKeyboard(.interactively)
            }
            .navigationTitle("BLE Motor Controller")
            .navigationBarTitleDisplayMode(.inline)
            .preferredColorScheme(.light)
            .onAppear(perform: loadMemorySlots)
        }
    }

    // MARK: - UI 子模块
    
    // 微标签：On 风格的细字距大写小标题
    private func microLabel(_ text: String, dash: Bool = true) -> some View {
        HStack(spacing: 8) {
            if dash {
                RoundedRectangle(cornerRadius: 1, style: .continuous)
                    .fill(Theme.signal).frame(width: 14, height: 2)
            }
            Text(text)
                .font(.system(size: 11, weight: .semibold))
                .kerning(1.8)
                .foregroundColor(Theme.ink)
        }
    }

    // 扫描区域：未连接时显示
    private var scanSection: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                microLabel("搜索设备")
                Spacer()
                if ble.scanning { ProgressView() }
            }

            HStack {
                Button(ble.scanning ? "扫描中..." : "开始扫描") { ble.scan() }
                    .buttonStyle(.borderedProminent)
                    .buttonBorderShape(.capsule)
                    .tint(Theme.ink)
                    .disabled(ble.scanning)

                Button("重置") { ble.resetBluetooth() }
                    .buttonStyle(.bordered)
                    .buttonBorderShape(.capsule)
                    .tint(Theme.ink)
            }

            if !ble.devs.isEmpty {
                Divider().background(Theme.line)
                ForEach(ble.devs) { d in
                    Button(action: { ble.connect(d) }) {
                        HStack {
                            VStack(alignment: .leading) {
                                Text(d.name).bold().foregroundColor(Theme.ink)
                                Text(d.p.identifier.uuidString.prefix(8)).font(.caption2).foregroundColor(Theme.dim)
                            }
                            Spacer()
                            Text("\(d.rssi) dBm").font(.caption).foregroundColor(Theme.mut)
                        }
                        .padding(10)
                        .background(Theme.card.opacity(0.6), in: RoundedRectangle(cornerRadius: Theme.rControl, style: .continuous))
                    }
                }
            }
        }
        .padding(16)
        .glassCard()
    }

    // 连接成功后的头部
    private var connectedHeader: some View {
        HStack {
            Image(systemName: "link").foregroundColor(Theme.ok)
            Text("已连接: \(ble.devName)").bold().foregroundColor(Theme.ink)
            Spacer()
            Button("断开") { ble.disconnect() }
                .buttonStyle(.bordered)
                .buttonBorderShape(.capsule)
                .controlSize(.small)
                .tint(Theme.signal)
        }
        .padding(16)
        .glassCard()
    }

    private var alarmHeader: some View {
        HStack {
            Image(systemName: ble.alarmBad ? "exclamationmark.triangle.fill" : "checkmark.circle.fill")
                .foregroundColor(ble.alarmBad ? Theme.signal : Theme.ok)
            VStack(alignment: .leading) {
                Text(ble.alarmTitle).font(.subheadline).bold()
                    .foregroundColor(ble.alarmBad ? Theme.signal : Theme.ok)
                Text(ble.alarmMsg).font(.caption2).foregroundColor(Theme.mut)
            }
            Spacer()
            if ble.alarmBad {
                Button("清除") { ble.alarmTitle = "系统正常"; ble.alarmBad = false }
                    .buttonStyle(.bordered)
                    .buttonBorderShape(.capsule)
                    .controlSize(.small)
                    .tint(Theme.ink)
            }
        }
        .padding(16)
        .background(
            ble.alarmBad ? Theme.signal.opacity(0.08) : Color.clear,
            in: RoundedRectangle(cornerRadius: Theme.rCard, style: .continuous)
        )
        .glassCard()
        .overlay(
            RoundedRectangle(cornerRadius: Theme.rCard, style: .continuous)
                .stroke(ble.alarmBad ? Theme.signal : Color.clear, lineWidth: 1)
        )
        .animation(.snappy, value: ble.alarmBad)
    }
    
    private func calibStatusColor(_ status: String) -> Color {
        switch status {
        case "已完成": return Theme.ok
        case "失败", "超时", "已急停", "中断": return Theme.signal
        case "标定中", "到限中": return Theme.signal
        default: return Theme.dim // 等待 / 未上报
        }
    }
    
    private func motorStatusColor(_ status: String) -> Color {
        switch status {
        case "stalled", "error", "sensor_error", "estop_triggered": return Theme.signal
        case "calibrating", "running", "retrying": return Theme.signal
        case "arrived": return Theme.ok
        default: return Theme.mut
        }
    }

    // 节点状态 + 标定传感器数据 统一视图：每个节点一张卡片
    private var nodeStatusPanel: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack {
                microLabel("节点状态与标定")
                Spacer()
                Button("清空标定") { ble.clearCalibPanel() }
                    .buttonStyle(.bordered)
                    .buttonBorderShape(.capsule)
                    .controlSize(.small)
                    .tint(Theme.signal)
            }
            Text("实时高度与状态 + 标定记录。计数 0~16383，行程差用于角度映射。")
                .font(.caption2)
                .foregroundColor(Theme.mut)
            ForEach(ble.calibPanelRows) { row in
                let motor = ble.motors[row.id - 1]
                VStack(alignment: .leading, spacing: 6) {
                    // 实时：节点号 · 运行状态 · 当前高度
                    HStack {
                        Text("0x0\(row.id)").font(.caption).bold().foregroundColor(Theme.ink)
                        Text(motor.st)
                            .font(.system(size: 10, weight: .medium))
                            .foregroundColor(motorStatusColor(motor.st))
                            .padding(.horizontal, 7).padding(.vertical, 2)
                            .background(Capsule().strokeBorder(motorStatusColor(motor.st).opacity(0.45), lineWidth: 1))
                        Spacer()
                        Text(motor.pos)
                            .font(.system(size: 13, design: .monospaced)).bold()
                            .foregroundColor(Theme.ink)
                    }
                    // 标定：状态 · 更新时间
                    HStack {
                        Text("标定 · \(row.status)")
                            .font(.caption2)
                            .foregroundColor(calibStatusColor(row.status))
                        Spacer()
                        Text(row.updated).font(.caption2).foregroundColor(Theme.dim)
                    }
                    // 标定数据：正转 / 反转 / 行程差
                    HStack(alignment: .top, spacing: 8) {
                        VStack(alignment: .leading, spacing: 2) {
                            Text("正转").font(.caption2).foregroundColor(Theme.mut)
                            Text(fmtLimitCell(angle: row.fwdAngle, count: row.fwdCount))
                                .font(.system(size: 11, design: .monospaced))
                                .foregroundColor(Theme.ink)
                        }
                        .frame(maxWidth: .infinity, alignment: .leading)
                        VStack(alignment: .leading, spacing: 2) {
                            Text("反转").font(.caption2).foregroundColor(Theme.mut)
                            Text(fmtLimitCell(angle: row.revAngle, count: row.revCount))
                                .font(.system(size: 11, design: .monospaced))
                                .foregroundColor(Theme.ink)
                        }
                        .frame(maxWidth: .infinity, alignment: .leading)
                        VStack(alignment: .leading, spacing: 2) {
                            Text("行程差").font(.caption2).foregroundColor(Theme.mut)
                            Text(row.span != nil ? "\(String(format: "%.2f", row.span!))°" : "—")
                                .font(.system(size: 11, design: .monospaced))
                                .foregroundColor(Theme.ok)
                        }
                        .frame(width: 56, alignment: .leading)
                    }
                }
                .padding(10)
                .background(Theme.card.opacity(0.6), in: RoundedRectangle(cornerRadius: Theme.rControl, style: .continuous))
            }
        }
        .padding(16)
        .glassCard()
    }

    private func fmtLimitCell(angle: Double?, count: Int?) -> String {
        guard let angle else { return "—" }
        var s = String(format: "角 %.2f°", angle)
        if let count { s += "\n计数 \(count)" }
        return s
    }

    private var controlPanel: some View {
        VStack(spacing: 12) {
            DisclosureGroup {
                VStack(spacing: 10) {
                    Group {
                        themedField("时间戳 (留空自动)", text: $ts)
                        themedField("动态限幅 (可选)", text: $lim)
                    }

                    Text("单发：经网关队列调度　单帧：直发单条 CAN 帧到该节点（调试，不重试）")
                        .font(.caption2)
                        .foregroundColor(Theme.dim)
                        .frame(maxWidth: .infinity, alignment: .leading)

                    ForEach(0..<6) { i in
                        MotorSliderRow(index: i, height: $heights[i])
                    }

                    HStack(spacing: 10) {
                        // 等效于长按主控板 BOOT 键：广播标定所有节点的最小/最大行程角
                        Button("标定") { showCalibConfirm = true }
                            .buttonStyle(.borderedProminent)
                            .buttonBorderShape(.roundedRectangle(radius: Theme.rControl))
                            .tint(Theme.signal)
                            .confirmationDialog("开始自动标定？", isPresented: $showCalibConfirm, titleVisibility: .visible) {
                                Button("开始标定", role: .destructive) { ble.calibrate() }
                                Button("取消", role: .cancel) {}
                            } message: {
                                Text("等效于长按主控板 BOOT 键：先急停，再驱动所有节点依次寻找正/反机械极限并保存行程角。请确认机构无遮挡，必要时随时急停。")
                            }

                        Button("下发运动指令") { ble.dispatchAll(heights: heights, ts: ts, limit: lim) }
                            .buttonStyle(.borderedProminent)
                            .buttonBorderShape(.roundedRectangle(radius: Theme.rControl))
                            .frame(maxWidth: .infinity)
                            .tint(Theme.ink)
                    }

                    if !ble.dispatchStatus.isEmpty {
                        HStack(spacing: 6) {
                            Circle()
                                .fill(ble.dispatchStatus == "全部电机已到位" ? Theme.ok : Theme.signal)
                                .frame(width: 6, height: 6)
                            Text(ble.dispatchStatus)
                                .font(.caption2)
                                .foregroundColor(Theme.mut)
                            Spacer()
                        }
                    }

                    memorySection
                    loopSection

                    Divider().padding(.vertical, 5)

                    VStack(spacing: 8) {
                        HStack {
                            btnSmall("查询", Theme.ink) { ble.send("{\"action\":\"query\"}") }
                            btnSmall("急停", Theme.signal) { ble.estop() }
                        }
                        Button("发送 CFG 配置") { ble.cfg(cfgDiff, cfgDelay, cfgPwm, cfgTimeout, cfgReport, cfgStart) }
                            .buttonStyle(.bordered)
                            .buttonBorderShape(.roundedRectangle(radius: Theme.rControl))
                            .frame(maxWidth: .infinity)
                            .tint(Theme.ink)
                    }
                }
                .padding(.top, 10)
            } label: {
                microLabel("运动控制与配置")
            }
            .tint(Theme.ink)
        }
        .padding(16)
        .glassCard()
    }

    // 主题化输入框
    private func themedField(_ placeholder: String, text: Binding<String>) -> some View {
        TextField(placeholder, text: text)
            .textFieldStyle(.plain)
            .foregroundColor(Theme.ink)
            .padding(10)
            .background(.thinMaterial, in: RoundedRectangle(cornerRadius: Theme.rControl, style: .continuous))
            .overlay(
                RoundedRectangle(cornerRadius: Theme.rControl, style: .continuous)
                    .stroke(Theme.line, lineWidth: 1)
            )
    }

    private var memorySection: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                microLabel("高度记忆槽")
                Spacer()
                ForEach(1...3, id: \.self) { slotId in
                    Button("存槽\(slotId)") { saveCurrentHeights(to: slotId) }
                        .buttonStyle(.borderedProminent)
                        .buttonBorderShape(.capsule)
                        .tint(Theme.ink)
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
                        .foregroundColor(currentSlot == slotId ? Theme.ok : Theme.ink)
                    if let slot {
                        Text(slot.heights.enumerated().map { "M\($0.offset + 1): \(HeightMap.displayText(Int($0.element)))" }.joined(separator: "  "))
                            .font(.system(size: 11, design: .monospaced))
                            .foregroundColor(Theme.ink)
                            .lineLimit(2)
                        Text(slot.timestamp)
                            .font(.caption2)
                            .foregroundColor(Theme.dim)
                    } else {
                        Text("空")
                            .font(.caption)
                            .foregroundColor(Theme.dim)
                    }
                }
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            .buttonStyle(.plain)

            Button("清除") { clearMemorySlot(slotId) }
                .buttonStyle(.bordered)
                .buttonBorderShape(.capsule)
                .tint(Theme.signal)
                .controlSize(.mini)
                .disabled(slot == nil)
        }
        .padding(10)
        .background(
            currentSlot == slotId ? Theme.ok.opacity(0.08) : Theme.card.opacity(0.6),
            in: RoundedRectangle(cornerRadius: Theme.rControl, style: .continuous)
        )
        .overlay(
            RoundedRectangle(cornerRadius: Theme.rControl, style: .continuous)
                .stroke(currentSlot == slotId ? Theme.ok : Color.clear, lineWidth: 1)
        )
    }

    private var loopSection: some View {
        VStack(alignment: .leading, spacing: 10) {
            microLabel("循环测试控制")

            HStack(spacing: 10) {
                themedField("循环次数", text: $loopCycles)
                    .keyboardType(.numberPad)
                themedField("间隔 ms", text: $loopInterval)
                    .keyboardType(.numberPad)
            }

            HStack {
                VStack(alignment: .leading) {
                    Text("单轴高度1: \(HeightMap.displayText(Int(singleHeight1)))").font(.caption).foregroundColor(Theme.mut)
                    Slider(value: $singleHeight1, in: 0...254, step: 1).tint(Theme.ink)
                }
                VStack(alignment: .leading) {
                    Text("单轴高度2: \(HeightMap.displayText(Int(singleHeight2)))").font(.caption).foregroundColor(Theme.mut)
                    Slider(value: $singleHeight2, in: 0...254, step: 1).tint(Theme.ink)
                }
            }

            Text("状态：\(loopStatus)")
                .font(.caption)
                .foregroundColor(loopRunning ? Theme.signal : Theme.mut)

            HStack {
                Button(loopMode == .singleAxis && loopRunning ? "单轴运行中" : "单轴循环测试") {
                    Task { await runSingleAxisLoop() }
                }
                .buttonStyle(.borderedProminent)
                .buttonBorderShape(.capsule)
                .tint(Theme.ink)
                .disabled(loopRunning)

                Button(loopMode == .memory && loopRunning ? "记忆槽运行中" : "记忆槽循环测试") {
                    Task { await runMemoryLoop() }
                }
                .buttonStyle(.borderedProminent)
                .buttonBorderShape(.capsule)
                .tint(Theme.ink)
                .disabled(loopRunning)
            }

            HStack {
                Button(loopPaused ? "继续" : "暂停") { pauseLoop() }
                    .buttonStyle(.bordered)
                    .buttonBorderShape(.capsule)
                    .tint(Theme.ink)
                    .disabled(!loopRunning)
                Button("停止") { stopLoop() }
                    .buttonStyle(.borderedProminent)
                    .buttonBorderShape(.capsule)
                    .tint(Theme.signal)
                    .disabled(!loopRunning)
            }
        }
        .padding(.top, 8)
    }

    private var filteredLogs: [Log] {
        logFilter == "全部" ? ble.logs : ble.logs.filter { $0.k == logFilter }
    }

    private func logTagColor(_ k: String) -> Color {
        switch k {
        case "发送": return Theme.ink
        case "接收": return Theme.ok
        case "提示": return Theme.mut
        default: return Theme.signal // 警告 / 错误
        }
    }

    private var logPanel: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack {
                microLabel("通信日志")
                Spacer()
                Button(action: { logAutoScroll.toggle() }) {
                    Label(logAutoScroll ? "暂停滚动" : "恢复滚动",
                          systemImage: logAutoScroll ? "pause.fill" : "play.fill")
                        .font(.system(size: 11, weight: .semibold))
                }
                .buttonStyle(.bordered)
                .buttonBorderShape(.capsule)
                .controlSize(.small)
                .tint(logAutoScroll ? Theme.ink : Theme.signal)
            }

            Picker("筛选", selection: $logFilter) {
                ForEach(["全部", "发送", "接收", "提示", "警告", "错误"], id: \.self) { Text($0) }
            }
            .pickerStyle(.segmented)

            ScrollViewReader { proxy in
                ScrollView {
                    LazyVStack(alignment: .leading, spacing: 6) {
                        ForEach(filteredLogs) { log in
                            HStack(alignment: .top) {
                                Text("[\(log.k)]")
                                    .foregroundColor(logTagColor(log.k))
                                    .font(.system(size: 10, weight: .bold))
                                Text(log.m)
                                    .font(.system(size: 11, design: .monospaced))
                                    .foregroundColor(Theme.ink)
                                Spacer()
                                Text(log.t, style: .time).font(.system(size: 9)).foregroundColor(Theme.dim)
                            }
                            .padding(8)
                            .background(Theme.card.opacity(0.6), in: RoundedRectangle(cornerRadius: Theme.rControl, style: .continuous))
                            .id(log.id)
                        }
                    }
                }
                .frame(height: 250)
                .onChange(of: ble.logs.count) { _ in
                    guard logAutoScroll, let last = filteredLogs.last else { return }
                    withAnimation { proxy.scrollTo(last.id, anchor: .bottom) }
                }
                .onChange(of: logFilter) { _ in
                    guard let last = filteredLogs.last else { return }
                    proxy.scrollTo(last.id, anchor: .bottom)
                }
                .onChange(of: logAutoScroll) { on in
                    guard on, let last = filteredLogs.last else { return }
                    withAnimation { proxy.scrollTo(last.id, anchor: .bottom) }
                }
            }

            HStack {
                themedField("手动命令", text: $rawCmd)
                Button("发送") { ble.send(rawCmd); rawCmd = "" }
                    .buttonStyle(.borderedProminent)
                    .buttonBorderShape(.capsule)
                    .tint(Theme.ink)
                Button("清空") { ble.logs.removeAll() }
                    .buttonStyle(.borderedProminent)
                    .buttonBorderShape(.capsule)
                    .tint(Theme.signal)
            }
        }
        .padding(16)
        .glassCard()
    }

    private func btnSmall(_ t: String, _ c: Color, _ a: @escaping () -> Void) -> some View {
        Button(t, action: a)
            .controlSize(.small)
            .buttonStyle(.borderedProminent)
            .buttonBorderShape(.capsule)
            .tint(c)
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
        ble.cancelSupervision() // 循环测试自己掌握节奏，不能让监督重发抢队列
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

// MARK: - 单电机滑块行 (isolated so a drag doesn't re-render unrelated panels)
struct MotorSliderRow: View {
    let index: Int
    @Binding var height: Double

    var body: some View {
        HStack(spacing: 10) {
            Text("ID \(index + 1)").font(.caption).foregroundColor(Theme.ink).frame(width: 34, alignment: .leading)
            Slider(value: $height, in: 0...254, step: 1).tint(Theme.ink)
            Text(HeightMap.displayText(Int(height)))
                .font(.system(.caption, design: .monospaced))
                .foregroundColor(Theme.ink)
                .frame(width: 92, alignment: .trailing)
        }
    }
}

// MARK: - 程序入口
@main struct DCMotorApp: App {
    var body: some Scene { WindowGroup { ContentView() } }
}
