import Foundation

/// Real mechanical angle ⇄ wire-height conversion — must mirror the gateway
/// firmware exactly (`ble_esp32/main/app/height_map.c`). Identical to the map
/// in `tests/ios` (DCMotorBLE); duplicated so this tool stays standalone.
enum HeightMap {
    static let maxValue = 254              // HEIGHT_CMD_MAX
    /// ANGLE_OP_MIN_DEG = ANGLE_CALIB_MIN(0°) + 1.5° reverse limit margin.
    static let opMinDeg: Double = 1.5
    /// ANGLE_OP_MAX_DEG = ANGLE_CALIB_MAX(75°) − 3.5° forward limit margin.
    static let opMaxDeg: Double = 71.5

    private static let sinMin = sin(opMinDeg * .pi / 180)
    private static let sinMax = sin(opMaxDeg * .pi / 180)

    static func clampAngle(_ deg: Double) -> Double { min(opMaxDeg, max(opMinDeg, deg)) }

    /// Real mechanical angle (deg) → wire height [0, 254].
    static func fromAngle(_ deg: Double) -> Int {
        let span = sinMax - sinMin
        guard span > 0 else { return 0 }
        let ratio = (sin(clampAngle(deg) * .pi / 180) - sinMin) / span
        return Int((Double(maxValue) * min(1, max(0, ratio))).rounded())
    }

    /// Wire height [0, 254] → real mechanical angle (deg).
    static func toAngle(_ height: Int) -> Double {
        let h = min(maxValue, max(0, height))
        if h == 0 { return opMinDeg }
        if h == maxValue { return opMaxDeg }
        let sinVal = sinMin + Double(h) / Double(maxValue) * (sinMax - sinMin)
        return asin(min(sinMax, sinVal)) * 180 / .pi
    }

    /// Extract the reported wire height from a gateway status frame.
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
}
