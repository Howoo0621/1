import XCTest
@testable import IMUAngleCalib

final class QuatTests: XCTestCase {
    func testHamiltonProductAgainstKnownValue() {
        // (1+2i+3j+4k)(5+6i+7j+8k) = -60+12i+30j+24k
        let a = Quat(w: 1, x: 2, y: 3, z: 4)
        let b = Quat(w: 5, x: 6, y: 7, z: 8)
        let p = a * b
        XCTAssertEqual(p.w, -60, accuracy: 1e-12)
        XCTAssertEqual(p.x, 12, accuracy: 1e-12)
        XCTAssertEqual(p.y, 30, accuracy: 1e-12)
        XCTAssertEqual(p.z, 24, accuracy: 1e-12)
    }

    func testAxisAngleRoundTrip() {
        let axis = Vec3(x: 0.3, y: -0.8, z: 0.52)
        let angle = 0.7
        let q = Quat.axisAngle(axis, radians: angle)
        let r = q.rotationVector
        let u = axis.normalized!
        XCTAssertEqual(r.norm, angle, accuracy: 1e-12)
        XCTAssertEqual(r.x / angle, u.x, accuracy: 1e-12)
        XCTAssertEqual(r.y / angle, u.y, accuracy: 1e-12)
        XCTAssertEqual(r.z / angle, u.z, accuracy: 1e-12)
    }

    func testRotationVectorTakesShortestArc() {
        // -q represents the same rotation; rotationVector must not return 2π−θ.
        let q = Quat.axisAngle(Vec3(x: 0, y: 0, z: 1), radians: 0.5)
        let negated = Quat(w: -q.w, x: -q.x, y: -q.y, z: -q.z)
        XCTAssertEqual(negated.rotationVector.norm, 0.5, accuracy: 1e-12)
    }

    func testConjugateInvertsRotation() {
        let q = Quat.axisAngle(Vec3(x: 1, y: 2, z: -1), radians: 1.1)
        let i = q * q.conjugate
        XCTAssertEqual(i.w, 1, accuracy: 1e-12)
        XCTAssertEqual(i.vector.norm, 0, accuracy: 1e-12)
    }

    func testIdentityRotationVectorIsZero() {
        XCTAssertEqual(Quat.identity.rotationVector.norm, 0, accuracy: 1e-15)
    }
}
