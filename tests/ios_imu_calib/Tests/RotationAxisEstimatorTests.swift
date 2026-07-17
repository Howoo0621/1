import XCTest
@testable import IMUAngleCalib

/// Ground-truth vectors generated analytically (NumPy reference,
/// tools/ref_axis.py history): a clean single-axis sweep about a known oblique
/// axis with a non-identity mounting pose q0. attitude = q0 ⊗ rot(axis, deg);
/// the app under test only ever sees the attitudes and q0.
final class RotationAxisEstimatorTests: XCTestCase {
    struct TV { let q: Quat; let deg: Double }

    // Unit ground-truth axis in the zero-pose body frame.
    static let axis = Vec3(x: 0.299940017994, y: -0.799840047984, z: 0.519896031190)
    static let q0 = Quat(w: 0.852524522060, x: 0.092040088887,
                         y: 0.230100222218, z: -0.460200444437)

    static let vectors: [TV] = [
        TV(q: Quat(w: 0.852524522060, x: 0.092040088887, y: 0.230100222218, z: -0.460200444437), deg: 0.0),
        TV(q: Quat(w: 0.864210780398, x: 0.092218493528, y: 0.203492585507, z: -0.450806215729), deg: 3.5),
        TV(q: Quat(w: 0.880942208170, x: 0.092325005427, y: 0.161306681106, z: -0.435197741110), deg: 9.0),
        TV(q: Quat(w: 0.902224189309, x: 0.092086120328, y: 0.097361817233, z: -0.409917473662), deg: 17.25),
        TV(q: Quat(w: 0.919685987907, x: 0.091311477758, y: 0.028997653102, z: -0.380787386598), deg: 26.0),
        TV(q: Quat(w: 0.932573519644, x: 0.089868149046, y: -0.045404711676, z: -0.346653657709), deg: 35.5),
        TV(q: Quat(w: 0.938676273450, x: 0.088053108322, y: -0.111726051679, z: -0.314087238127), deg: 44.0),
        TV(q: Quat(w: 0.939566039810, x: 0.085678973680, y: -0.179352481453, z: -0.278760574152), deg: 52.75),
        TV(q: Quat(w: 0.935389493288, x: 0.082982893678, y: -0.242164012355, z: -0.243960911468), deg: 61.0),
        TV(q: Quat(w: 0.927386142601, x: 0.080158416816, y: -0.298185093143, z: -0.211223154393), deg: 68.5),
        TV(q: Quat(w: 0.923070370961, x: 0.078931788597, y: -0.320249261725, z: -0.197866807137), deg: 71.5),
        TV(q: Quat(w: 0.936446065002, x: 0.088968240530, y: -0.080570333764, z: -0.329638955278), deg: 40.0),
        TV(q: Quat(w: 0.889215511029, x: 0.092293471168, y: 0.138133351750, z: -0.426259155045), deg: 12.0),
        TV(q: Quat(w: 0.857630948848, x: 0.092127072623, y: 0.218721789094, z: -0.456226409850), deg: 1.5),
    ]

    private func relatives() -> [Quat] {
        Self.vectors.map { (Self.q0.conjugate * $0.q).normalized }
    }

    func testAxisRecoveredFromCleanSweep() {
        var est = RotationAxisEstimator()
        relatives().forEach { est.add(relative: $0) }
        guard let fit = est.fit() else { return XCTFail("fit returned nil") }
        // fit axis may be ±ground truth; compare |dot|.
        let d = abs(fit.axis.dot(Self.axis))
        XCTAssertGreaterThan(d, cos(0.05 * Double.pi / 180), "axis error > 0.05°")
        XCTAssertLessThan(fit.offAxisRMS * 180 / .pi, 0.01, "clean sweep must have ~0 swing residual")
        XCTAssertEqual(fit.capturedRange * 180 / .pi, 71.5, accuracy: 0.05)
    }

    func testTwistAnglesMatchGroundTruth() {
        var est = RotationAxisEstimator()
        let rel = relatives()
        rel.forEach { est.add(relative: $0) }
        guard let fit = est.fit() else { return XCTFail("fit returned nil") }
        let sign: Double = fit.axis.dot(Self.axis) >= 0 ? 1 : -1
        for (q, tv) in zip(rel, Self.vectors) {
            let deg = sign * RotationAxisEstimator.twist(of: q, about: fit.axis) * 180 / .pi
            XCTAssertEqual(deg, tv.deg, accuracy: 0.01,
                           "twist mismatch at \(tv.deg)°")
        }
    }

    func testFitRefusesTinySweep() {
        var est = RotationAxisEstimator()
        // Only sub-threshold rotations (< 2°): axis is indeterminate.
        for i in 0..<50 {
            let q = Quat.axisAngle(Vec3(x: 1, y: 0, z: 0),
                                   radians: Double(i % 5) * 0.005)
            est.add(relative: q)
        }
        XCTAssertNil(est.fit())
    }

    func testTwistIsSignedAndContinuousThroughZero() {
        let axis = Vec3(x: 0, y: 1, z: 0)
        for deg in [-30.0, -1.0, -0.01, 0.01, 1.0, 30.0] {
            let q = Quat.axisAngle(axis, radians: deg * .pi / 180)
            let t = RotationAxisEstimator.twist(of: q, about: axis) * 180 / .pi
            XCTAssertEqual(t, deg, accuracy: 1e-9)
        }
    }

    func testTwistRejectsOffAxisWobble() {
        // 40° about the axis plus 0.5° wobble about a perpendicular axis:
        // the twist must stay within the wobble bound of 40°.
        let axis = Vec3(x: 0, y: 0, z: 1)
        let q = Quat.axisAngle(axis, radians: 40 * .pi / 180)
            * Quat.axisAngle(Vec3(x: 1, y: 0, z: 0), radians: 0.5 * .pi / 180)
        let t = RotationAxisEstimator.twist(of: q, about: axis) * 180 / .pi
        XCTAssertEqual(t, 40.0, accuracy: 0.05)
    }
}
