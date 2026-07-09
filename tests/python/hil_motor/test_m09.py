"""
L2-M09 Stall Detection Test - Full Version
Complete CTO requirements:
- Stall detection: 0.8A / 500ms -> fault=1
- Software overcurrent: 1.0A / 200ms -> fault=4 (backup)
- DRV8876 hardware limit: ~1.5A
- CAN fault frame reporting
- Record stall current
- Recovery: MANUAL verification (user must decide how to recover)

Hardware setup:
- APM32 UART: COM3
- CAN bus: USB-CAN adapter connected to CANH/CANL (optional)
"""

import serial
import time
import re
import os
from datetime import datetime

PORT = "COM3"
BAUD = 115200
START_ANGLE = 0.0
TARGET_ANGLE = 71.5
STALL_TIMEOUT = 10.0
MONITOR_INTERVAL = 0.02
HARDWARE_CURRENT_LIMIT_MA = 1500  # DRV8876 hardware limit ~1.5A


def send_cmd(ser, cmd, wait=0.05):
    ser.write((cmd + "\n").encode())
    time.sleep(wait)


def read_serial_line(ser, timeout=0.5):
    start = time.time()
    while time.time() - start < timeout:
        if ser.in_waiting:
            line = ser.readline().decode(errors='replace').strip()
            if line:
                return line
    return None


def get_status(ser):
    ser.reset_input_buffer()
    send_cmd(ser, "STATUS")
    start = time.time()
    while time.time() - start < 1.0:
        if ser.in_waiting:
            line = ser.readline().decode(errors='replace').strip()
            
            # Parse [TS] STATUS format (contains calib_ok)
            if "[TS] STATUS" in line:
                result = {}
                match = re.search(r'fault=(\d+)', line)
                result['fault'] = int(match.group(1)) if match else None
                match = re.search(r'state=(\d+)', line)
                result['state'] = int(match.group(1)) if match else None
                match = re.search(r'pwm=(-?\d+)', line)
                result['pwm'] = int(match.group(1)) if match else None
                match = re.search(r'angle_x100=(\d+)', line)
                result['angle'] = int(match.group(1)) / 100.0 if match else None
                match = re.search(r'calib_ok=(\d+)', line)
                result['calib_ok'] = int(match.group(1)) if match else None
                return result
            
            # Parse RUN state= format
            if "RUN state=" in line:
                result = {}
                match = re.search(r'fault=(\d+)', line)
                result['fault'] = int(match.group(1)) if match else None
                match = re.search(r'state=(\d+)', line)
                result['state'] = int(match.group(1)) if match else None
                match = re.search(r'pwm=(-?\d+)', line)
                result['pwm'] = int(match.group(1)) if match else None
                match = re.search(r'angle=([\d.]+)', line)
                result['angle'] = float(match.group(1)) if match else None
                return result
        time.sleep(0.05)
    return None


def wait_for_position(ser, target_angle, timeout=10.0):
    start_time = time.time()
    last_angle = None
    stable_count = 0
    while time.time() - start_time < timeout:
        status = get_status(ser)
        if status and status['angle'] is not None:
            angle = status['angle']
            error = abs(angle - target_angle)
            print(f"     angle={angle:.2f}°, error={error:.2f}°")
            if error <= 1.5:
                return True, angle
            if last_angle is not None and abs(angle - last_angle) < 0.05:
                stable_count += 1
                if stable_count >= 5 and error <= 3.0:
                    return True, angle
            else:
                stable_count = 0
            last_angle = angle
        time.sleep(0.1)
    return False, None


def monitor_protection(ser, timeout=10.0):
    start_time = time.time()
    result = {
        'triggered': False,
        'fault_type': None,
        'fault_code': None,
        'trigger_time_ms': None,
        'current_ma': None,
        'raw_line': None,
        'data_log': []
    }

    print("\n   Monitoring protection...")
    print("   Time(ms) | Fault | PWM | Angle(deg) | Current(mA)")
    print("   ---------|-------|-----|------------|------------")

    ser.reset_input_buffer()

    while time.time() - start_time < timeout:
        line = read_serial_line(ser, timeout=0.1)
        if line:
            elapsed_ms = (time.time() - start_time) * 1000

            if "current_mA=" in line:
                match = re.search(r'current_mA=(\d+)', line)
                if match:
                    result['current_ma'] = int(match.group(1))
                    result['raw_line'] = line

            if "RUN state=" in line or "[TS] STATUS" in line:
                fault_match = re.search(r'fault=(\d+)', line)
                pwm_match = re.search(r'pwm=(-?\d+)', line)
                angle_match = re.search(r'angle=([\d.]+)', line) or re.search(r'angle_x100=(\d+)', line)

                fault = int(fault_match.group(1)) if fault_match else 0
                pwm = int(pwm_match.group(1)) if pwm_match else 0
                angle = float(angle_match.group(1)) / 100.0 if angle_match and 'angle_x100' in line else float(angle_match.group(1)) if angle_match else 0

                current_str = f"{result['current_ma']} mA" if result['current_ma'] else "N/A"
                print(f"     {elapsed_ms:8.0f} | {fault:5} | {pwm:4} | {angle:10.2f} | {current_str}")

                result['data_log'].append((elapsed_ms, line))

                if fault == 1:
                    result['triggered'] = True
                    result['fault_type'] = 'STALL'
                    result['fault_code'] = 1
                    result['trigger_time_ms'] = elapsed_ms
                    print(f"\n   ✅ STALL triggered at {elapsed_ms:.0f} ms")
                    return result
                elif fault == 4:
                    result['triggered'] = True
                    result['fault_type'] = 'OVERCURRENT'
                    result['fault_code'] = 4
                    result['trigger_time_ms'] = elapsed_ms
                    print(f"\n   ⚠️  OVERCURRENT triggered at {elapsed_ms:.0f} ms")
                    return result

            if "Current protection trip" in line:
                match = re.search(r'current_mA=(\d+)', line)
                if match:
                    result['current_ma'] = int(match.group(1))
                result['raw_line'] = line
                if "reason=1" in line:
                    result['triggered'] = True
                    result['fault_type'] = 'STALL'
                    result['fault_code'] = 1
                    result['trigger_time_ms'] = elapsed_ms
                    return result
                elif "reason=4" in line:
                    result['triggered'] = True
                    result['fault_type'] = 'OVERCURRENT'
                    result['fault_code'] = 4
                    result['trigger_time_ms'] = elapsed_ms
                    return result

        time.sleep(MONITOR_INTERVAL)

    return result


def main():
    print("=" * 70)
    print("L2-M09 Stall Detection Test")
    print("Requirements:")
    print("  - Stall detection: 0.8A / 500ms -> fault=1")
    print("  - Overcurrent: 1.0A / 200ms -> fault=4 (backup)")
    print("  - Hardware limit: ~1.5A (DRV8876)")
    print("  - CAN fault frame reporting (requires USB-CAN)")
    print("  - Record stall current")
    print("  - Recovery: MUST be verified manually (no auto FAULT_CLR)")
    print("=" * 70)

    script_dir = os.path.dirname(os.path.abspath(__file__))
    data_dir = os.path.join(script_dir, "test_data")
    if not os.path.exists(data_dir):
        os.makedirs(data_dir)

    timestamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    csv_file = os.path.join(data_dir, f"M09_test_{timestamp}.csv")
    txt_file = os.path.join(data_dir, f"M09_test_{timestamp}.txt")

    try:
        ser = serial.Serial(PORT, BAUD, timeout=0.5)
        time.sleep(2)
        ser.reset_input_buffer()
    except Exception as e:
        print(f"❌ Cannot open serial port {PORT}: {e}")
        return

    report_lines = []
    report_lines.append("=" * 70)
    report_lines.append("L2-M09 Stall Detection Test Report")
    report_lines.append(f"Test time: {datetime.now().strftime('%Y-%m-%d %H:%M:%S')}")
    report_lines.append("=" * 70)

    # 1. Check calibration
    print("\n1. Checking calibration...")
    status = get_status(ser)
    if not status or status.get('calib_ok') != 1:
        print("❌ Sensor not calibrated")
        ser.close()
        return
    print(f"   Calibration: OK, current angle: {status['angle']:.2f}°")
    report_lines.append(f"Initial angle: {status['angle']:.2f}°")

    # 2. Check if there is a fault already (manual clearance required)
    print("\n2. Checking current fault status...")
    if status and status.get('fault', 0) != 0:
        print(f"   ⚠️  Fault detected: fault={status.get('fault')}")
        print("   Please manually clear the fault before continuing.")
        print("   Options:")
        print("   1. Send FAULT_CLR via serial")
        print("   2. Power cycle (unplug 24V, wait, replug)")
        response = input("   Press Enter after fault is cleared...")
        
        # Re-check status
        status = get_status(ser)
        if status and status.get('fault', 0) != 0:
            print("   ❌ Fault still present. Exiting.")
            ser.close()
            return
        else:
            print("   ✅ Fault cleared.")
    else:
        print("   No fault detected.")

    report_lines.append(f"Initial fault: {status.get('fault', 0) if status else 'N/A'}")

    # 3. Move to start position
    print(f"\n3. Moving to start position: {START_ANGLE}°...")
    send_cmd(ser, f"MOVE {int(START_ANGLE * 100)} 0")
    success, final_angle = wait_for_position(ser, START_ANGLE, timeout=15.0)
    if not success:
        print("❌ Timeout moving to start position")
        ser.close()
        return
    print(f"   Reached {final_angle:.2f}°")
    report_lines.append(f"Start position: {final_angle:.2f}°")

    # 4. Prompt for stall
    print(f"\n4. Ready for stall test...")
    print(f"   Motor will move from {START_ANGLE}° to {TARGET_ANGLE}°")
    print(f"   >>> Use pliers to LOCK the motor shaft IMMEDIATELY after motion starts <<<")
    print()

    input("   Press Enter to start motion and then LOCK the shaft...")

    # 5. Start motion
    ser.reset_input_buffer()
    cmd = f"MOVE {int(TARGET_ANGLE * 100)} 0"
    print(f"\n5. Starting motion: {cmd}")
    send_cmd(ser, cmd)

    # 6. Monitor for protection
    result = monitor_protection(ser, timeout=STALL_TIMEOUT)

    # 7. Print result
    print("\n" + "=" * 70)
    print("Test Result")
    print("=" * 70)

    if result['triggered']:
        fault_names = {1: "STALL", 4: "OVERCURRENT"}
        fault_name = fault_names.get(result['fault_code'], 'UNKNOWN')
        
        print(f"✅ {fault_name} triggered at {result['trigger_time_ms']:.0f} ms")
        if result['current_ma']:
            print(f"   Trigger current: {result['current_ma']} mA")
        print(f"   Fault code: {result['fault_code']}")

        report_lines.append("")
        report_lines.append("=" * 70)
        report_lines.append("Test Result")
        report_lines.append("=" * 70)
        report_lines.append(f"Protection triggered: {fault_name}")
        report_lines.append(f"Trigger time: {result['trigger_time_ms']:.0f} ms")
        report_lines.append(f"Trigger current: {result['current_ma']} mA")
        report_lines.append(f"Fault code: {result['fault_code']}")

        # Evaluate hardware limit
        if result['current_ma'] is not None:
            if result['current_ma'] < HARDWARE_CURRENT_LIMIT_MA:
                hw_limit_status = "PASS (Software protection triggered first, hardware limit not required)"
                print(f"\n   Hardware limit ({HARDWARE_CURRENT_LIMIT_MA}mA): Not triggered")
                print(f"   Reason: Software protection triggered at {result['current_ma']}mA (< {HARDWARE_CURRENT_LIMIT_MA}mA)")
            else:
                hw_limit_status = "INFO (Current exceeded hardware limit, check hardware behavior)"
                print(f"\n   Hardware limit ({HARDWARE_CURRENT_LIMIT_MA}mA): Current exceeded limit")
        else:
            hw_limit_status = "N/A (Current value not captured)"
        
        report_lines.append(f"Hardware limit status: {hw_limit_status}")

        # CAN fault frame note
        report_lines.append("CAN fault frame: REQUIRES USB-CAN MONITORING")
        print("\n   ⚠️  CAN fault frame verification requires USB-CAN adapter")

    else:
        print("❌ No protection triggered within timeout")
        report_lines.append("")
        report_lines.append("=" * 70)
        report_lines.append("Test Result")
        report_lines.append("=" * 70)
        report_lines.append("Result: NO PROTECTION TRIGGERED")

    # 8. Final status
    time.sleep(0.5)
    final_status = get_status(ser)
    if final_status:
        print(f"\n   Final angle: {final_status.get('angle', 0):.2f}°")
        print(f"   Final fault: {final_status.get('fault', 0)}")
        print(f"   Final PWM: {final_status.get('pwm', 0)}")
        report_lines.append(f"Final angle: {final_status.get('angle', 0):.2f}°")
        report_lines.append(f"Final fault: {final_status.get('fault', 0)}")
        report_lines.append(f"Final PWM: {final_status.get('pwm', 0)}")

    # 9. Recovery note (manual - NO AUTO FAULT_CLR)
    print("\n" + "=" * 70)
    print("Recovery Verification (MANUAL)")
    print("=" * 70)
    print("⚠️  Motor is stopped due to protection (fault != 0).")
    print("   According to spec: 'Power cycle required to recover'.")
    print("   Please manually verify recovery methods:")
    print("   1. Send FAULT_CLR via serial and check if motor recovers")
    print("   2. Power cycle (unplug 24V, wait 5s, replug) and check if motor recovers")
    print("   Record which method works (or both).")
    print()
    print("   Current fault status:")
    print(f"   fault={final_status.get('fault', 0) if final_status else 'N/A'}")
    print(f"   state={final_status.get('state', 0) if final_status else 'N/A'}")
    print(f"   pwm={final_status.get('pwm', 0) if final_status else 'N/A'}")
    
    report_lines.append("")
    report_lines.append("=" * 70)
    report_lines.append("Recovery Verification (MANUAL)")
    report_lines.append("=" * 70)
    report_lines.append("Motor is stopped due to protection (fault != 0).")
    report_lines.append("According to spec: 'Power cycle required to recover'.")
    report_lines.append("Please manually verify recovery methods and record result:")
    report_lines.append("  1. FAULT_CLR via serial")
    report_lines.append("  2. Power cycle (unplug 24V, wait, replug)")
    report_lines.append(f"Final fault: {final_status.get('fault', 0) if final_status else 'N/A'}")
    report_lines.append(f"Final state: {final_status.get('state', 0) if final_status else 'N/A'}")
    report_lines.append(f"Final PWM: {final_status.get('pwm', 0) if final_status else 'N/A'}")
    report_lines.append("")
    report_lines.append("RECOVERY RESULT: [MANUAL ENTRY REQUIRED]")

    # 10. Summary
    print("\n" + "=" * 70)
    print("Test Summary")
    print("=" * 70)

    if result['triggered']:
        print("✅ Protection triggered")
        print(f"   Fault type: {fault_name}")
        print(f"   Trigger current: {result['current_ma']} mA" if result['current_ma'] else "   Trigger current: N/A")
        print("⚠️  CAN fault frame: requires USB-CAN verification")
        print("⚠️  Recovery: MANUAL verification required (no auto FAULT_CLR)")
        print("\n🎉 L2-M09 TEST COMPLETED - Recovery pending manual verification")
        report_lines.append("")
        report_lines.append("RESULT: L2-M09 TEST COMPLETED (Protection triggered, recovery pending manual verification)")
    else:
        print("❌ No protection triggered")
        print("\n❌ L2-M09 TEST FAILED")
        report_lines.append("")
        report_lines.append("RESULT: L2-M09 TEST FAILED")

    ser.close()

    # 11. Save files
    import csv
    with open(csv_file, 'w', newline='', encoding='utf-8') as f:
        writer = csv.writer(f)
        writer.writerow(['Timestamp_ms', 'Line'])
        for ts, line in result['data_log']:
            writer.writerow([f"{ts:.0f}", line])
        writer.writerow([])
        writer.writerow(['Summary', 'Value'])
        writer.writerow(['ProtectionTriggered', str(result['triggered'])])
        writer.writerow(['FaultType', result['fault_type'] if result['fault_type'] else 'N/A'])
        writer.writerow(['FaultCode', result['fault_code'] if result['fault_code'] else 'N/A'])
        writer.writerow(['TriggerTime_ms', f"{result['trigger_time_ms']:.0f}" if result['trigger_time_ms'] else 'N/A'])
        writer.writerow(['Current_mA', result['current_ma'] if result['current_ma'] else 'N/A'])
        writer.writerow(['HardwareLimitStatus', hw_limit_status if result['triggered'] else 'N/A'])
        writer.writerow(['RecoveryResult', 'MANUAL_ENTRY_REQUIRED'])
    print(f"   CSV saved: {csv_file}")

    with open(txt_file, 'w', encoding='utf-8') as f:
        f.write("\n".join(report_lines))
    print(f"   Report saved: {txt_file}")

    print(f"\nFiles saved to: {data_dir}")


if __name__ == "__main__":
    main()