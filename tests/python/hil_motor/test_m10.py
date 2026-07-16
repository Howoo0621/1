"""
L2-M10 Timeout Fault Test
Test both directions:
1. Move to 0°, then MOVE_SPEED 7150 1700 (forward) -> expect TIMEOUT
2. Move to 71.5°, then MOVE_SPEED 0 1700 (reverse) -> expect TIMEOUT

Both directions must trigger TIMEOUT (reason=2) to PASS.
"""

import serial
import time
import re
import os
from datetime import datetime

PORT = "COM3"
BAUD = 115200
SPEED_LIMIT = 1700
TIMEOUT_MS = 6000
TOLERANCE_MS = 1000
MONITOR_TIMEOUT = 20.0


def send_cmd(ser, cmd, wait=0.05):
    ser.write((cmd + "\n").encode())
    time.sleep(wait)


def read_serial_line(ser, timeout=0.1):
    start = time.time()
    while time.time() - start < timeout:
        if ser.in_waiting:
            return ser.readline().decode(errors='replace').strip()
    return None


def parse_status(line):
    """Parse RUN state=... or [TS] STATUS format"""
    result = {}
    
    if "[TS] STATUS" in line:
        match = re.search(r'fault=(\d+)', line)
        result['fault'] = int(match.group(1)) if match else None
        match = re.search(r'state=(\d+)', line)
        result['state'] = int(match.group(1)) if match else None
        match = re.search(r'pwm=(-?\d+)', line)
        result['pwm'] = int(match.group(1)) if match else None
        match = re.search(r'angle_x100=(\d+)', line)
        result['angle'] = int(match.group(1)) / 100.0 if match else None
        match = re.search(r'target_x100=(\d+)', line)
        result['target'] = int(match.group(1)) / 100.0 if match else None
        match = re.search(r'calib_ok=(\d+)', line)
        result['calib_ok'] = int(match.group(1)) if match else None
        return result
    
    if "RUN state=" in line:
        match = re.search(r'fault=(\d+)', line)
        result['fault'] = int(match.group(1)) if match else None
        match = re.search(r'state=(\d+)', line)
        result['state'] = int(match.group(1)) if match else None
        match = re.search(r'pwm=(-?\d+)', line)
        result['pwm'] = int(match.group(1)) if match else None
        match = re.search(r'angle=([\d.]+)', line)
        result['angle'] = float(match.group(1)) if match else None
        match = re.search(r'target=([\d.]+)', line)
        result['target'] = float(match.group(1)) if match else None
        return result
    
    return None


def get_status(ser):
    ser.reset_input_buffer()
    send_cmd(ser, "STATUS")
    start = time.time()
    while time.time() - start < 1.0:
        line = read_serial_line(ser, timeout=0.1)
        if line:
            result = parse_status(line)
            if result:
                return result
        time.sleep(0.05)
    return None


def wait_for_fault(ser, expected_reason, timeout=20.0):
    """Wait for Motor controller entered ERROR reason=X"""
    start_time = time.time()
    result = {
        'triggered': False,
        'reason': None,
        'trigger_time_ms': None,
        'angle': None,
        'data_log': []
    }

    print(f"\n   Monitoring for ERROR reason={expected_reason}...")
    print("   Time(ms) | Fault | State | PWM | Angle(deg) | Target(deg)")
    print("   ---------|-------|-------|-----|------------|------------")

    ser.reset_input_buffer()

    while time.time() - start_time < timeout:
        line = read_serial_line(ser, timeout=0.05)
        if line:
            elapsed_ms = (time.time() - start_time) * 1000
            result['data_log'].append((elapsed_ms, line))

            # Check for ERROR reason
            if "Motor controller entered ERROR reason=" in line:
                match = re.search(r'reason=(\d+)', line)
                if match:
                    reason = int(match.group(1))
                    angle_match = re.search(r'angle=([\d.]+)', line)
                    angle = float(angle_match.group(1)) if angle_match else None
                    result['triggered'] = True
                    result['reason'] = reason
                    result['trigger_time_ms'] = elapsed_ms
                    result['angle'] = angle
                    print(f"\n   ✅ ERROR reason={reason} triggered at {elapsed_ms:.0f} ms")
                    return result

            # Parse status line
            parsed = parse_status(line)
            if parsed:
                fault = parsed.get('fault', 0)
                state = parsed.get('state', 0)
                pwm = parsed.get('pwm', 0)
                angle = parsed.get('angle', 0)
                target = parsed.get('target', 0)
                
                print(f"     {elapsed_ms:8.0f} | {fault:5} | {state:5} | {pwm:4} | {angle:10.2f} | {target:10.2f}")

        time.sleep(0.02)

    return result


def move_to_position(ser, target_angle, timeout=15.0):
    """Move to target angle and wait for arrival"""
    cmd = f"MOVE {int(target_angle * 100)} 0"
    print(f"   Sending: {cmd}")
    send_cmd(ser, cmd)
    
    start_time = time.time()
    while time.time() - start_time < timeout:
        status = get_status(ser)
        if status and status.get('angle') is not None:
            angle = status['angle']
            error = abs(angle - target_angle)
            print(f"     angle={angle:.2f}°, error={error:.2f}°")
            if error <= 3.0:
                return True, angle
        time.sleep(0.1)
    return False, None


def test_timeout_direction(ser, start_angle, target_angle, speed, direction_name):
    """Test timeout fault in one direction"""
    print("\n" + "=" * 70)
    print(f"Test {direction_name}: MOVE_SPEED {int(target_angle*100)} {speed}")
    print(f"  From {start_angle}° to {target_angle}° (speed={speed})")
    print("=" * 70)

    # Move to start position
    print(f"\n1. Moving to start position: {start_angle}°...")
    success, final_angle = move_to_position(ser, start_angle, timeout=15.0)
    if not success:
        print("   ❌ Timeout moving to start position")
        return {'triggered': False, 'error': 'move_to_start_timeout'}
    print(f"   Reached {final_angle:.2f}°")

    # Clear fault and reset buffer
    send_cmd(ser, "FAULT_CLR")
    time.sleep(0.5)
    ser.reset_input_buffer()

    # Send MOVE_SPEED command
    cmd = f"MOVE_SPEED {int(target_angle * 100)} {speed}"
    print(f"\n2. Sending: {cmd}")
    send_cmd(ser, cmd)

    # Wait for fault
    result = wait_for_fault(ser, expected_reason=2, timeout=MONITOR_TIMEOUT)

    return result

def main():
    print("=" * 70)
    print("L2-M10 Timeout Fault Test")
    print("Test both directions with speed=1700")
    print("Both must trigger TIMEOUT (reason=2) to PASS")
    print("=" * 70)

    # Create data directory
    script_dir = os.path.dirname(os.path.abspath(__file__))
    data_dir = os.path.join(script_dir, "test_data")
    if not os.path.exists(data_dir):
        os.makedirs(data_dir)
        print(f"Created folder: {data_dir}")

    timestamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    log_file = os.path.join(data_dir, f"M10_test_{timestamp}.txt")
    report_file = os.path.join(data_dir, f"M10_report_{timestamp}.txt")

    # Open serial port
    try:
        ser = serial.Serial(PORT, BAUD, timeout=0.5)
        time.sleep(2)
        ser.reset_input_buffer()
    except Exception as e:
        print(f"❌ Cannot open serial port {PORT}: {e}")
        return

    # Check calibration
    print("\n1. Checking calibration...")
    status = get_status(ser)
    if not status:
        print("❌ Cannot read status")
        ser.close()
        return
    print(f"   Current angle: {status.get('angle', 0):.2f}°")
    print(f"   Calibration OK: {status.get('calib_ok', 0)}")
    
    if status.get('calib_ok') != 1:
        print("❌ Sensor not calibrated. Please send CALIB first.")
        ser.close()
        return

    # Clear fault
    print("\n2. Clearing fault...")
    send_cmd(ser, "FAULT_CLR")
    time.sleep(0.5)

    # Test forward direction
    result_forward = test_timeout_direction(
        ser,
        start_angle=0.0,
        target_angle=71.5,
        speed=SPEED_LIMIT,
        direction_name="Forward (0° -> 71.5°)"
    )

    # Test reverse direction
    result_reverse = test_timeout_direction(
        ser,
        start_angle=71.5,
        target_angle=0.0,
        speed=SPEED_LIMIT,
        direction_name="Reverse (71.5° -> 0°)"
    )

    ser.close()

  
    print("\n" + "=" * 70)
    print("Test Results Summary")
    print("=" * 70)

    forward_ok = result_forward.get('triggered') and result_forward.get('reason') == 2
    reverse_ok = result_reverse.get('triggered') and result_reverse.get('reason') == 2

    print(f"\nForward (0° -> 71.5°): {'✅ PASS' if forward_ok else '❌ FAIL'}")
    if result_forward.get('triggered'):
        print(f"   Reason: {result_forward.get('reason')} (2=TIMEOUT)")
        print(f"   Time: {result_forward.get('trigger_time_ms', 0):.0f} ms")
        angle = result_forward.get('angle')
        if angle is not None:
            print(f"   Angle: {angle:.2f}°")
        else:
            print(f"   Angle: N/A")
    else:
        print(f"   Result: {result_forward.get('error', 'not_triggered')}")

    print(f"\nReverse (71.5° -> 0°): {'✅ PASS' if reverse_ok else '❌ FAIL'}")
    if result_reverse.get('triggered'):
        print(f"   Reason: {result_reverse.get('reason')} (2=TIMEOUT)")
        print(f"   Time: {result_reverse.get('trigger_time_ms', 0):.0f} ms")
        angle = result_reverse.get('angle')
        if angle is not None:
            print(f"   Angle: {angle:.2f}°")
        else:
            print(f"   Angle: N/A")
    else:
        print(f"   Result: {result_reverse.get('error', 'not_triggered')}")

    # Final verdict
    print("\n" + "=" * 70)
    if forward_ok and reverse_ok:
        print("🎉 L2-M10 TEST PASSED (Both directions triggered TIMEOUT)")
    else:
        print("❌ L2-M10 TEST FAILED")
        if not forward_ok:
            print("   - Forward direction did not trigger TIMEOUT")
        if not reverse_ok:
            print("   - Reverse direction did not trigger TIMEOUT")

    # Save logs
    all_lines = []
    all_lines.append("=" * 70)
    all_lines.append("L2-M10 Timeout Fault Test")
    all_lines.append(f"Test time: {datetime.now().strftime('%Y-%m-%d %H:%M:%S')}")
    all_lines.append(f"Speed: {SPEED_LIMIT}")
    all_lines.append("=" * 70)
    all_lines.append("")

    # Forward log
    all_lines.append("=== FORWARD TEST (0° -> 71.5°) ===")
    all_lines.append(f"Triggered: {result_forward.get('triggered')}")
    all_lines.append(f"Reason: {result_forward.get('reason')}")
    time_fwd = result_forward.get('trigger_time_ms')
    all_lines.append(f"Time: {time_fwd:.0f} ms" if time_fwd is not None else "Time: N/A")
    angle_fwd = result_forward.get('angle')
    all_lines.append(f"Angle: {angle_fwd:.2f}°" if angle_fwd is not None else "Angle: N/A")
    all_lines.append("")
    for ts, line in result_forward.get('data_log', []):
        all_lines.append(f"{ts:8.0f} | {line}")

    all_lines.append("")
    all_lines.append("=== REVERSE TEST (71.5° -> 0°) ===")
    all_lines.append(f"Triggered: {result_reverse.get('triggered')}")
    all_lines.append(f"Reason: {result_reverse.get('reason')}")
    time_rev = result_reverse.get('trigger_time_ms')
    all_lines.append(f"Time: {time_rev:.0f} ms" if time_rev is not None else "Time: N/A")
    angle_rev = result_reverse.get('angle')
    all_lines.append(f"Angle: {angle_rev:.2f}°" if angle_rev is not None else "Angle: N/A")
    all_lines.append("")
    for ts, line in result_reverse.get('data_log', []):
        all_lines.append(f"{ts:8.0f} | {line}")

    all_lines.append("")
    all_lines.append("=" * 70)
    if forward_ok and reverse_ok:
        all_lines.append("RESULT: L2-M10 TEST PASSED")
    else:
        all_lines.append("RESULT: L2-M10 TEST FAILED")
    all_lines.append("=" * 70)

    with open(log_file, 'w', encoding='utf-8') as f:
        f.write("\n".join(all_lines))
    print(f"\nLog saved: {log_file}")

    # Simple report
    report_lines = []
    report_lines.append("=" * 70)
    report_lines.append("L2-M10 Timeout Fault Test Report")
    report_lines.append(f"Test date: {datetime.now().strftime('%Y-%m-%d %H:%M:%S')}")
    report_lines.append("=" * 70)
    report_lines.append(f"Speed limit: {SPEED_LIMIT}")
    report_lines.append("")
    report_lines.append(f"Forward test (0° -> 71.5°): {'PASS' if forward_ok else 'FAIL'}")
    report_lines.append(f"  Triggered: {result_forward.get('triggered')}")
    report_lines.append(f"  Reason: {result_forward.get('reason')}")
    time_fwd = result_forward.get('trigger_time_ms')
    report_lines.append(f"  Time: {time_fwd:.0f} ms" if time_fwd is not None else "  Time: N/A")
    report_lines.append("")
    report_lines.append(f"Reverse test (71.5° -> 0°): {'PASS' if reverse_ok else 'FAIL'}")
    report_lines.append(f"  Triggered: {result_reverse.get('triggered')}")
    report_lines.append(f"  Reason: {result_reverse.get('reason')}")
    time_rev = result_reverse.get('trigger_time_ms')
    report_lines.append(f"  Time: {time_rev:.0f} ms" if time_rev is not None else "  Time: N/A")
    report_lines.append("")
    report_lines.append("=" * 70)
    report_lines.append(f"OVERALL RESULT: {'PASS' if forward_ok and reverse_ok else 'FAIL'}")
    report_lines.append("=" * 70)

    with open(report_file, 'w', encoding='utf-8') as f:
        f.write("\n".join(report_lines))
    print(f"Report saved: {report_file}")

    print(f"\nFiles saved to: {data_dir}")


if __name__ == "__main__":
    main()