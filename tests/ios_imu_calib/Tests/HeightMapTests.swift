import XCTest
@testable import IMUAngleCalib

final class HeightMapTests: XCTestCase {
    func testEndpoints() {
        XCTAssertEqual(HeightMap.fromAngle(HeightMap.opMinDeg), 0)
        XCTAssertEqual(HeightMap.fromAngle(HeightMap.opMaxDeg), HeightMap.maxValue)
        XCTAssertEqual(HeightMap.toAngle(0), HeightMap.opMinDeg, accuracy: 1e-9)
        XCTAssertEqual(HeightMap.toAngle(HeightMap.maxValue), HeightMap.opMaxDeg, accuracy: 1e-9)
    }

    func testRoundTripWithinQuantization() {
        // height→angle→height must be exact; angle→height→angle within the
        // 1/254 sine-quantization step (< 0.35° anywhere in range).
        for h in 0...HeightMap.maxValue {
            XCTAssertEqual(HeightMap.fromAngle(HeightMap.toAngle(h)), h)
        }
        var deg = HeightMap.opMinDeg
        while deg <= HeightMap.opMaxDeg {
            let rt = HeightMap.toAngle(HeightMap.fromAngle(deg))
            XCTAssertEqual(rt, deg, accuracy: 0.35)
            deg += 0.25
        }
    }

    func testClampOutOfRange() {
        XCTAssertEqual(HeightMap.fromAngle(-10), 0)
        XCTAssertEqual(HeightMap.fromAngle(90), HeightMap.maxValue)
    }

    func testExtractHeightVariants() {
        XCTAssertEqual(HeightMap.extractHeight(from: ["height": 120]), 120)
        XCTAssertEqual(HeightMap.extractHeight(from: ["height": 120.4]), 120)
        // pos ≤ 90 is an angle; above is already a height.
        XCTAssertEqual(HeightMap.extractHeight(from: ["pos": 200]), 200)
        XCTAssertEqual(HeightMap.extractHeight(from: ["pos": HeightMap.opMaxDeg]),
                       HeightMap.maxValue)
        XCTAssertEqual(HeightMap.extractHeight(from: ["angle": HeightMap.opMinDeg]), 0)
        XCTAssertNil(HeightMap.extractHeight(from: ["status": "ok"]))
    }

    func testMonotonicity() {
        var prev = HeightMap.toAngle(0)
        for h in 1...HeightMap.maxValue {
            let a = HeightMap.toAngle(h)
            XCTAssertGreaterThan(a, prev)
            prev = a
        }
    }
}
