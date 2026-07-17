import Foundation
import CoreBluetooth

/// Minimal client for the `VeryFun BLE` motor gateway (`ble_esp32/`):
/// service `0xFFE0`, TX notify `0xFFE1` (gateway → phone, newline-delimited
/// JSON), RX write `0xFFE2` (phone → gateway). Protocol subset needed for
/// calibration: motion command, query, e-stop, and per-node status frames.
@MainActor final class BLEManager: NSObject, ObservableObject {
    struct Discovered: Identifiable {
        let id: UUID
        let name: String
        let rssi: Int
        let peripheral: CBPeripheral
    }

    struct NodeState {
        var height: Int = -1
        var status: String = "-"
        var updatedAt: Date?
        /// Gateway-side mechanical angle implied by the reported height.
        var gatewayAngleDeg: Double? { height >= 0 ? HeightMap.toAngle(height) : nil }
    }

    struct LogLine: Identifiable {
        let id = UUID()
        let time: Date
        let dir: String   // "TX" / "RX" / "!"
        let text: String
    }

    @Published private(set) var stateText = "初始化"
    @Published private(set) var connected = false
    @Published private(set) var scanning = false
    @Published private(set) var deviceName = "-"
    @Published private(set) var devices: [Discovered] = []
    @Published private(set) var nodes: [Int: NodeState] = [:]
    @Published private(set) var logs: [LogLine] = []
    @Published private(set) var lastError: String?

    static let motorCount = 6
    static let preferredName = "VeryFun BLE"

    private let svcUUID = CBUUID(string: "FFE0")
    private let txUUID = CBUUID(string: "FFE1")
    private let rxUUID = CBUUID(string: "FFE2")

    private var central: CBCentralManager!
    private var peripheral: CBPeripheral?
    private var rxChar: CBCharacteristic?
    private var rxBuffer = ""

    override init() {
        super.init()
        central = CBCentralManager(delegate: self, queue: .main)
    }

    // MARK: scanning / connection

    func startScan() {
        guard central.state == .poweredOn else { return }
        devices.removeAll()
        scanning = true
        stateText = "扫描中"
        // Scan unfiltered: the gateway does not advertise FFE0 in every
        // firmware build; filter by name in the discovery callback instead.
        central.scanForPeripherals(withServices: nil, options: nil)
        Task { [weak self] in
            try? await Task.sleep(nanoseconds: 8_000_000_000)
            self?.stopScan()
        }
    }

    func stopScan() {
        guard scanning else { return }
        central.stopScan()
        scanning = false
        if !connected { stateText = "空闲" }
    }

    func connect(_ d: Discovered) {
        stopScan()
        peripheral = d.peripheral
        d.peripheral.delegate = self
        deviceName = d.name
        stateText = "连接中"
        central.connect(d.peripheral)
    }

    func disconnect() {
        if let p = peripheral { central.cancelPeripheralConnection(p) }
    }

    // MARK: commands

    @discardableResult func send(_ s: String) -> Bool {
        guard let p = peripheral, let rx = rxChar, connected else {
            lastError = "未连接"
            return false
        }
        // Write WITH response: without-response writes are silently truncated
        // to the ATT-MTU payload right after connecting, clipping motion CSV
        // lines (see tests/ios/iOS_BLE_App.swift for the full account).
        let type: CBCharacteristicWriteType =
            rx.properties.contains(.write) ? .withResponse : .withoutResponse
        p.writeValue((s + "\n").data(using: .utf8)!, for: rx, type: type)
        log("TX", s)
        return true
    }

    func query() { send("{\"action\":\"query\"}") }
    func estop() { send("{\"action\":\"estop\"}") }

    func nodeState(_ id: Int) -> NodeState { nodes[id] ?? NodeState() }

    // MARK: parsing

    private func receive(_ chunk: String) {
        rxBuffer += chunk
        let lines = rxBuffer.components(separatedBy: .newlines)
        rxBuffer = lines.last ?? ""
        for line in lines.dropLast() {
            let t = line.trimmingCharacters(in: .whitespaces)
            guard !t.isEmpty else { continue }
            log("RX", t)
            parse(t)
        }
    }

    private func parse(_ line: String) {
        guard let data = line.data(using: .utf8),
              let j = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
        else { return }

        // Periodic per-node status frame: {"id":n, "height":h, "status":...}.
        if let id = j["id"] as? Int, let h = HeightMap.extractHeight(from: j) {
            var n = nodes[id] ?? NodeState()
            n.height = h
            n.status = (j["status"] as? String) ?? "ok"
            n.updatedAt = Date()
            nodes[id] = n
            return
        }
        if let st = j["status"] as? String, st == "error" || st == "estop_triggered" {
            lastError = (j["msg"] as? String) ?? st
        }
    }

    private func log(_ dir: String, _ text: String) {
        logs.append(LogLine(time: Date(), dir: dir, text: text))
        if logs.count > 300 { logs.removeFirst(logs.count - 300) }
    }
}

// MARK: - CoreBluetooth delegates

extension BLEManager: CBCentralManagerDelegate {
    nonisolated func centralManagerDidUpdateState(_ central: CBCentralManager) {
        let state = central.state
        Task { @MainActor in
            switch state {
            case .poweredOn: self.stateText = "空闲"
            case .unauthorized: self.stateText = "蓝牙权限被拒绝"
            case .poweredOff: self.stateText = "蓝牙已关闭"
            default: self.stateText = "不可用"
            }
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager,
                                    didDiscover peripheral: CBPeripheral,
                                    advertisementData: [String: Any],
                                    rssi RSSI: NSNumber) {
        let name = (advertisementData[CBAdvertisementDataLocalNameKey] as? String)
            ?? peripheral.name ?? ""
        guard !name.isEmpty else { return }
        let entry = Discovered(id: peripheral.identifier, name: name,
                               rssi: RSSI.intValue, peripheral: peripheral)
        Task { @MainActor in
            if let i = self.devices.firstIndex(where: { $0.id == entry.id }) {
                self.devices[i] = entry
            } else {
                self.devices.append(entry)
                self.devices.sort {
                    ($0.name == Self.preferredName ? 0 : 1, -$0.rssi)
                        < ($1.name == Self.preferredName ? 0 : 1, -$1.rssi)
                }
            }
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager,
                                    didConnect peripheral: CBPeripheral) {
        Task { @MainActor in
            self.stateText = "发现服务中"
            peripheral.discoverServices([self.svcUUID])
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager,
                                    didFailToConnect peripheral: CBPeripheral,
                                    error: Error?) {
        Task { @MainActor in
            self.stateText = "连接失败"
            self.lastError = error?.localizedDescription ?? "连接失败"
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager,
                                    didDisconnectPeripheral peripheral: CBPeripheral,
                                    error: Error?) {
        Task { @MainActor in
            self.connected = false
            self.rxChar = nil
            self.peripheral = nil
            self.stateText = "已断开"
            self.nodes.removeAll()
        }
    }
}

extension BLEManager: CBPeripheralDelegate {
    nonisolated func peripheral(_ p: CBPeripheral, didDiscoverServices error: Error?) {
        guard let svc = p.services?.first(where: { $0.uuid == CBUUID(string: "FFE0") })
        else { return }
        p.discoverCharacteristics(nil, for: svc)
    }

    nonisolated func peripheral(_ p: CBPeripheral,
                                didDiscoverCharacteristicsFor service: CBService,
                                error: Error?) {
        let chars = service.characteristics ?? []
        let tx = chars.first(where: { $0.uuid == CBUUID(string: "FFE1") })
        let rx = chars.first(where: { $0.uuid == CBUUID(string: "FFE2") })
        if let tx { p.setNotifyValue(true, for: tx) }
        Task { @MainActor in
            self.rxChar = rx
            self.connected = rx != nil
            self.stateText = rx != nil ? "已连接" : "特征缺失"
            if rx != nil { self.query() }
        }
    }

    nonisolated func peripheral(_ p: CBPeripheral,
                                didUpdateValueFor characteristic: CBCharacteristic,
                                error: Error?) {
        guard characteristic.uuid == CBUUID(string: "FFE1"),
              let data = characteristic.value,
              let s = String(data: data, encoding: .utf8) else { return }
        Task { @MainActor in self.receive(s) }
    }
}
