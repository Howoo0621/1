# IMU Angle Calib — iPhone as angle ground truth for hall-sensor calibration

Small SwiftUI tool that turns an iPhone strapped to the rotating member into a
reference angle instrument for calibrating the hall-effect angle encoder
(MT6701 or any other I2C hall sensor the slave firmware reads). It connects to
the `VeryFun BLE` gateway (`ble_esp32/`), observes a node while the IMU
streams the **real mechanical angle**, plots IMU-vs-hall live, and exports
paired IMU-vs-encoder CSV data grouped into named data profiles. The UI is in
Simplified Chinese. The app is observe-only — drive the motors from the
gateway side (it can still send `estop`).

## How the angle is measured

The phone is rigid on the rotating member, so the hinge axis is a constant
vector in the phone's body frame. With CoreMotion attitude quaternions `q(t)`
(`.xArbitraryZVertical`, no magnetometer) and a zero pose `q0`, the relative
rotation `Q(t) = q0⁻¹ ⊗ q(t)` rotates about that fixed axis `û`. The app:

1. **Set Zero** — captures `q0` at the motor's zero posture.
2. **Capture / Lock Axis** — while you sweep the motor through its travel, it
   estimates `û` as the |θ|-weighted, sign-corrected mean of the rotation-vector
   axes (samples under 2° discarded), and reports the off-axis RMS residual as
   a mount-quality metric.
3. **Live angle** — the signed swing–twist "twist" about `û`:
   `θ(t) = 2·atan2(⟨Q_v, û⟩, Q_w)`, exact on-axis and insensitive to small
   mechanical wobble.

This works for **any mounting orientation** — the axis does not need to be
horizontal or aligned with a phone axis. The algorithm was validated against a
NumPy reference: axis recovery ≤ 0.1° and angle error bounded by sensor noise
for 0.15° attitude noise + 0.3° wobble over a 0–70° sweep; the unit tests
embed analytically generated ground-truth vectors.

**Drift note:** roll/pitch are gravity-stabilized, but the frame's yaw
component is gyro-integrated and drifts slowly. Re-run *Set Zero* (and ideally
the axis capture) immediately before each measurement run, and keep runs to
minutes, not hours.

## Calibration workflow

1. Mount the phone **rigidly** on the rotating member (clamp, not hand-held).
2. Connect to the gateway, pick the node under test.
3. Drive the motor to its zero posture from the gateway side, let it rest →
   **Set Zero**.
4. **Capture**, drive the motor across its full travel (gateway side),
   **Lock Axis** (aim for off-axis RMS < 1°).
5. Pick a **data profile（数据 Profile）** — a named dataset (e.g. per motor or
   per bench setup, custom names supported); every recording lands in the
   selected profile. Then **Record（同步记录）** while the motor moves — the
   sampling rate is a slider, 10–100 Hz (100 Hz matches the slave firmware's
   hall-sensor I2C read period, `CONTROL_LOOP_MS = 10 ms`). While recording, a
   live chart plots the IMU (real) angle against the hall/gateway angle.
   CSV rows pair the IMU angle with the latest gateway report in **one
   file** (`encoder_age_s` tells you how stale each gateway value is;
   gateway frames arrive over BLE ~1 Hz). Recording works with or without a
   BLE connection — IMU-only runs simply leave the hall columns empty.
6. **Export to the PC** — stopping a recording auto-saves the CSV into the
   app's Documents folder; the 数据导出 bottom tab manages three routes:
   - **Wi‑Fi（启动服务器）**: the in-app HTTP server binds **port 80** (falls
     back to 8765 if taken), so on the same network the PC just types the
     phone's bare IP into a browser (or `curl -O`) — the index page groups
     files by data profile; the tab shows the URL and a QR code, plus the
     saved file list grouped by profile with per-file share/delete,
     per-profile export, and **batch export of all profiles** at once.
   - **USB**: `UIFileSharingEnabled` — plug the phone into the PC and copy
     from the Files tab in Finder (or the on-phone Files app).
   - **Share sheet（导出 CSV）**: AirDrop / Files / Mail.

The gateway reports wire heights 0–254; the app converts them back to degrees
with the firmware's exact sine map (`ble_esp32/main/app/height_map.c`,
operating range 1.5°–71.5°), so both columns are directly comparable.

## Layout

```
ios_imu_calib/
├── project.yml                 # XcodeGen spec (app + unit tests) — source of truth
├── Sources/
│   ├── IMUAngleCalibApp.swift  # entry point
│   ├── Theme.swift             # design tokens
│   ├── Math/
│   │   ├── Quat.swift                   # portable quaternion/Vec3 (pure)
│   │   └── RotationAxisEstimator.swift  # axis capture + swing–twist angle (pure)
│   ├── Services/
│   │   ├── MotionService.swift  # CoreMotion @ 100 Hz, zero/capture/lock phases
│   │   ├── BLEManager.swift     # VeryFun BLE subset (FFE0/FFE1/FFE2)
│   │   ├── HeightMap.swift      # firmware-exact angle⇄height map
│   │   ├── SessionRecorder.swift# 10–100 Hz paired logging + chart → CSV
│   │   └── ExportServer.swift   # HTTP CSV export to the PC (port 80 → 8765)
│   └── Views/
│       ├── ContentView.swift    # tabbed UI: 标定 tab (cards, Chinese, BLE FAB)
│       └── ExportView.swift     # 数据导出 tab: server info + QR + file list
└── Tests/                      # XCTest: math vectors, height map, quaternions
```

## Build & deploy

```bash
brew install xcodegen           # once
cd tests/ios_imu_calib
xcodegen generate
open IMUAngleCalib.xcodeproj
```

Then exactly as `tests/ios/README.md`: pick your Team under *Signing &
Capabilities* (a free Apple ID works, 7-day expiry), enable Developer Mode on
the phone, ⌘R. The simulator has neither Bluetooth nor an IMU — device only.

Run the unit tests with ⌘U, or headless:

```bash
xcodebuild -project IMUAngleCalib.xcodeproj -scheme IMUAngleCalib \
  -destination 'platform=iOS Simulator,name=iPhone 15' test
```

## Accuracy expectations

- iPhone attitude (gravity-referenced components): ~0.1–0.3° short-term.
- Axis-capture residual (off-axis RMS) is displayed — remount if it exceeds ~1°.
- For the 1.5°–71.5° travel this comfortably out-resolves the 0–254 wire
  quantization (~0.35° max step), making it a usable truth source for
  hall-encoder linearization.

## Protocol notes

- Name `VeryFun BLE`, service `0xFFE0`, notify `0xFFE1`, write `0xFFE2`,
  newline-delimited JSON status frames (see
  `docs/esp32c3-apm32f103_firmware_specs.md`). The app only sends `query`
  and `estop`; motion commands come from the gateway-side tools.
- Writes go **with response** — without-response writes get truncated to the
  ATT MTU right after connect and lines silently never arrive (same pitfall
  documented in `tests/ios`).
