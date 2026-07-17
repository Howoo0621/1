import XCTest
@testable import IMUAngleCalib

final class ProfileNamingTests: XCTestCase {
    func testSanitizeStripsSeparatorAndUnsafeChars() {
        XCTAssertEqual(SessionRecorder.sanitizeProfile("a__b"), "a_b")
        XCTAssertEqual(SessionRecorder.sanitizeProfile("台架/1号:测试"), "台架_1号_测试")
        XCTAssertEqual(SessionRecorder.sanitizeProfile("  "), SessionRecorder.defaultProfile)
        XCTAssertEqual(SessionRecorder.sanitizeProfile("电机A"), "电机A")
    }

    func testProfileRoundTripThroughFilename() {
        let name = SessionRecorder.sanitizeProfile("电机A") + "__imu_hall_n1_100Hz_20260717_120000.csv"
        XCTAssertEqual(SessionRecorder.profile(ofFileNamed: name), "电机A")
    }

    func testFilenameWithoutPrefixHasNoProfile() {
        XCTAssertNil(SessionRecorder.profile(ofFileNamed: "imu_hall_n1.csv"))
        XCTAssertNil(SessionRecorder.profile(ofFileNamed: "__leading.csv"))
    }
}
