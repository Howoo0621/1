import Foundation

/// Minimal 3-vector. Deliberately not simd so the math module stays portable
/// (host-side XCTest, potential Linux CI) and dependency-free.
struct Vec3: Equatable {
    var x: Double, y: Double, z: Double

    static let zero = Vec3(x: 0, y: 0, z: 0)

    var norm: Double { (x * x + y * y + z * z).squareRoot() }

    var normalized: Vec3? {
        let n = norm
        guard n > 1e-12 else { return nil }
        return Vec3(x: x / n, y: y / n, z: z / n)
    }

    func dot(_ o: Vec3) -> Double { x * o.x + y * o.y + z * o.z }

    static func + (a: Vec3, b: Vec3) -> Vec3 { Vec3(x: a.x + b.x, y: a.y + b.y, z: a.z + b.z) }
    static func * (a: Vec3, s: Double) -> Vec3 { Vec3(x: a.x * s, y: a.y * s, z: a.z * s) }
    static prefix func - (a: Vec3) -> Vec3 { Vec3(x: -a.x, y: -a.y, z: -a.z) }
}

/// Unit quaternion (w, x, y, z), active rotation. Matches CMQuaternion layout
/// apart from member order (CMQuaternion is x,y,z,w).
struct Quat: Equatable {
    var w: Double, x: Double, y: Double, z: Double

    static let identity = Quat(w: 1, x: 0, y: 0, z: 0)

    var vector: Vec3 { Vec3(x: x, y: y, z: z) }

    var norm: Double { (w * w + x * x + y * y + z * z).squareRoot() }

    var normalized: Quat {
        let n = norm
        guard n > 1e-12 else { return .identity }
        return Quat(w: w / n, x: x / n, y: y / n, z: z / n)
    }

    var conjugate: Quat { Quat(w: w, x: -x, y: -y, z: -z) }

    /// Hamilton product.
    static func * (a: Quat, b: Quat) -> Quat {
        Quat(
            w: a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
            x: a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            y: a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            z: a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w
        )
    }

    /// Axis–angle constructor (axis need not be unit; falls back to identity).
    static func axisAngle(_ axis: Vec3, radians: Double) -> Quat {
        guard let u = axis.normalized else { return .identity }
        let h = radians / 2
        let s = sin(h)
        return Quat(w: cos(h), x: u.x * s, y: u.y * s, z: u.z * s)
    }

    /// Rotation vector (unit axis × angle), angle in [0, π]. Zero for identity.
    var rotationVector: Vec3 {
        var q = normalized
        if q.w < 0 { q = Quat(w: -q.w, x: -q.x, y: -q.y, z: -q.z) } // shortest arc
        let s = q.vector.norm
        guard s > 1e-12 else { return .zero }
        let angle = 2 * atan2(s, q.w)
        return q.vector * (angle / s)
    }
}
