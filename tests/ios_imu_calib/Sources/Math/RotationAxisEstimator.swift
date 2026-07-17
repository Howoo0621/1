import Foundation

/// Estimates the mechanism's rotation axis from a captured attitude sweep and
/// then reports the signed rotation angle about that axis.
///
/// Model: the phone is rigidly mounted on the rotating member, so the hinge
/// axis is constant in the phone's body frame. With attitude quaternions q(t)
/// (body → reference, CoreMotion convention), the relative rotation
///
///     Q(t) = q0⁻¹ ⊗ q(t)
///
/// is a rotation about that fixed body-frame axis û. The estimator:
///  1. converts each Q(t) to a rotation vector r = û·θ,
///  2. discards samples with |θ| < 2° (axis direction is noise-dominated),
///  3. averages sign-corrected unit axes weighted by |θ|,
/// and the live angle is the swing–twist "twist" about the locked axis:
///
///     θ(t) = 2·atan2(⟨Q_v, û⟩, Q_w)
///
/// which is exact for on-axis rotation and rejects small off-axis wobble.
///
/// Numerically validated against a NumPy reference (see Tests): axis recovery
/// ≤ 0.1° and angle error bounded by sensor noise for 0.15° attitude noise +
/// 0.3° mechanical wobble over a 0–70° sweep.
struct RotationAxisEstimator {
    /// Samples below this rotation magnitude carry an unreliable axis.
    static let minSampleAngle = 2.0 * Double.pi / 180
    /// Minimum usable samples after thresholding.
    static let minSampleCount = 5

    struct AxisFit {
        /// Unit rotation axis in the zero-pose body frame.
        let axis: Vec3
        /// RMS of the off-axis (swing) residual over the capture, radians.
        let offAxisRMS: Double
        /// Peak |twist| seen during the capture, radians.
        let capturedRange: Double
    }

    private(set) var samples: [Quat] = []

    mutating func reset() { samples.removeAll(keepingCapacity: true) }

    /// Append one *relative* attitude Q = q0⁻¹ ⊗ q(t).
    mutating func add(relative q: Quat) { samples.append(q.normalized) }

    var sampleCount: Int { samples.count }

    /// Current usable (≥ 2° rotation) sample count — drive UI progress off this.
    var significantSampleCount: Int {
        samples.lazy.filter { $0.rotationVector.norm >= Self.minSampleAngle }.count
    }

    /// Fit the axis to the captured sweep. Returns nil until the sweep contains
    /// enough rotation to determine an axis.
    func fit() -> AxisFit? {
        let rotVecs = samples.map { $0.rotationVector }
        let significant = rotVecs.filter { $0.norm >= Self.minSampleAngle }
        guard significant.count >= Self.minSampleCount else { return nil }

        // Seed direction: the largest rotation seen (best SNR).
        guard let seedVec = significant.max(by: { $0.norm < $1.norm }),
              let seed = seedVec.normalized else { return nil }

        // |θ|-weighted mean of sign-corrected unit axes.
        var acc = Vec3.zero
        for r in significant {
            guard let u = r.normalized else { continue }
            let signed = u.dot(seed) < 0 ? -u : u
            acc = acc + signed * r.norm
        }
        guard let axis = acc.normalized else { return nil }

        // Quality: RMS of the swing residual, and the captured twist range.
        var sumSq = 0.0
        var peak = 0.0
        for q in samples {
            let t = Self.twist(of: q, about: axis)
            let swing = q * Quat.axisAngle(axis, radians: t).conjugate
            let e = swing.rotationVector.norm
            sumSq += e * e
            peak = max(peak, abs(t))
        }
        let rms = (sumSq / Double(samples.count)).squareRoot()
        return AxisFit(axis: axis, offAxisRMS: rms, capturedRange: peak)
    }

    /// Signed twist of a relative attitude about `axis`, radians, in (−2π, 2π).
    /// Continuous through 0; monotone over any physical single-hinge travel.
    static func twist(of relative: Quat, about axis: Vec3) -> Double {
        let q = relative.normalized
        return 2 * atan2(q.vector.dot(axis), q.w)
    }
}
