import Foundation
import CoreMotion

/// CoreMotion wrapper: streams device attitude at 100 Hz and exposes the
/// zero-referenced relative quaternion plus (once an axis is locked) the live
/// mechanical angle.
///
/// Reference frame: `.xArbitraryZVertical` — gravity-stabilized roll/pitch,
/// gyro-integrated yaw, no magnetometer (magnetically noisy motor benches
/// would corrupt a compass-fused frame). Yaw drift is why axis capture and a
/// measurement run should happen within the same few minutes and the zero
/// should be re-taken before each run.
@MainActor final class MotionService: ObservableObject {
    enum Phase: Equatable {
        case idle
        case zeroed
        case capturingAxis
        case locked
    }

    @Published private(set) var phase: Phase = .idle
    @Published private(set) var available = false
    @Published private(set) var attitude: Quat = .identity
    /// Signed mechanical angle about the locked axis, degrees. nil until locked.
    @Published private(set) var angleDeg: Double?
    /// Live rotation magnitude relative to zero, degrees (any axis) — feedback
    /// while sweeping for axis capture.
    @Published private(set) var relativeMagnitudeDeg: Double = 0
    @Published private(set) var significantSamples = 0
    @Published private(set) var axisFit: RotationAxisEstimator.AxisFit?
    /// Angle between the locked axis and gravity, degrees (90° = horizontal
    /// hinge). Purely informative.
    @Published private(set) var axisGravityAngleDeg: Double?

    private let manager = CMMotionManager()
    private var zero: Quat?
    private var estimator = RotationAxisEstimator()
    private var lastGravityBody: Vec3 = .zero

    static let sampleRateHz = 100.0

    func start() {
        guard manager.isDeviceMotionAvailable else {
            available = false
            return
        }
        available = true
        guard !manager.isDeviceMotionActive else { return }
        manager.deviceMotionUpdateInterval = 1.0 / Self.sampleRateHz
        manager.startDeviceMotionUpdates(using: .xArbitraryZVertical,
                                         to: .main) { [weak self] motion, _ in
            guard let self, let m = motion else { return }
            self.ingest(m)
        }
    }

    func stop() {
        manager.stopDeviceMotionUpdates()
        phase = .idle
        angleDeg = nil
    }

    private func ingest(_ m: CMDeviceMotion) {
        let q = Quat(w: m.attitude.quaternion.w,
                     x: m.attitude.quaternion.x,
                     y: m.attitude.quaternion.y,
                     z: m.attitude.quaternion.z).normalized
        attitude = q
        lastGravityBody = Vec3(x: m.gravity.x, y: m.gravity.y, z: m.gravity.z)

        guard let zero else { return }
        let rel = (zero.conjugate * q).normalized
        relativeMagnitudeDeg = rel.rotationVector.norm * 180 / .pi

        switch phase {
        case .capturingAxis:
            estimator.add(relative: rel)
            significantSamples = estimator.significantSampleCount
        case .locked:
            if let fit = axisFit {
                angleDeg = RotationAxisEstimator.twist(of: rel, about: fit.axis) * 180 / .pi
            }
        default:
            break
        }
    }

    /// Capture the current pose as the zero reference (motor at its zero /
    /// reverse-limit posture, rig at rest).
    func setZero() {
        zero = attitude
        estimator.reset()
        significantSamples = 0
        axisFit = nil
        angleDeg = nil
        axisGravityAngleDeg = nil
        relativeMagnitudeDeg = 0
        phase = .zeroed
    }

    /// Begin accumulating the axis-capture sweep (then rotate the motor
    /// through as much travel as possible).
    func beginAxisCapture() {
        guard phase == .zeroed || phase == .locked else { return }
        estimator.reset()
        significantSamples = 0
        axisFit = nil
        angleDeg = nil
        phase = .capturingAxis
    }

    /// Fit and lock the axis. Returns false if the sweep was too small.
    @discardableResult func lockAxis() -> Bool {
        guard phase == .capturingAxis, let fit = estimator.fit() else { return false }
        axisFit = fit
        // Gravity in the *current* body frame is fine for an orientation
        // quality hint; the axis is fixed in the body frame.
        if let g = lastGravityBody.normalized {
            let c = min(1, max(-1, abs(fit.axis.dot(g))))
            axisGravityAngleDeg = acos(c) * 180 / .pi
        }
        phase = .locked
        return true
    }
}
