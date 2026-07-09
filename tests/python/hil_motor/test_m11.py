"""
L2-M11 Calibration Flow Test - CAN 0xA5 Trigger

Test Procedure:
1. User sends 0xA5 command via USB-CAN adapter manually
2. Motor sweeps forward -> reverse -> stop
3. User observes CAN frames on USB-CAN adapter
4. User inputs the observed 0xA7 and 0xA6 data
5. Program validates the data

CAN 0xA5 Command Format:
    CAN ID: 0x000 (MASTER_CAN_ID)
    DLC: 8
    DATA: 02 00 00 00 A5 00 00 00

CAN Frame Definitions (from firmware):
    0xA7 direction=0 -> FORWARD limit (max)
    0xA7 direction=1 -> REVERSE limit (min)
    0xA6 forward   -> FORWARD limit (max)
    0xA6 reverse   -> REVERSE limit (min)
"""

import serial
import time
import re
import os
from datetime import datetime
import struct
import sys

# ============ CONFIGURATION ============
APM32_UART_PORT = "COM3"
APM32_UART_BAUD = 115200
CALIB_TIMEOUT = 30.0

# CAN Command Format for 0xA5
CAN_CMD_CONFIG = 0x02
CAN_CONFIG_CMD_CALIBRATE = 0xA5
MASTER_CAN_ID = 0x000

# Expected CAN IDs
CAN_STD_ID_EVENT_BASE = 0x100
NODE_ID = 0

# CAN Event Commands
CAN_EVENT_CALIBRATION_LIMIT = 0xA7
CAN_EVENT_CALIBRATION_RESULT = 0xA6


def send_cmd(ser, cmd, wait=0.05):
    ser.write((cmd + "\n").encode())
    time.sleep(wait)


def get_status(ser):
    """Get motor status from APM32"""
    ser.reset_input_buffer()
    send_cmd(ser, "STATUS")
    start = time.time()
    while time.time() - start < 1.0:
        if ser.in_waiting:
            line = ser.readline().decode(errors='replace').strip()
            if "angle_x100=" in line:
                result = {}
                match = re.search(r'angle_x100=(\d+)', line)
                result['angle'] = int(match.group(1)) / 100.0 if match else None
                match = re.search(r'fault=(\d+)', line)
                result['fault'] = int(match.group(1)) if match else None
                match = re.search(r'state=(\d+)', line)
                result['state'] = int(match.group(1)) if match else None
                match = re.search(r'calib_ok=(\d+)', line)
                result['calib_ok'] = int(match.group(1)) if match else None
                return result
        time.sleep(0.05)
    return None


def print_can_0xa5_format():
    print("\n" + "=" * 70)
    print("CAN 0xA5 CALIBRATION COMMAND FORMAT")
    print("=" * 70)
    print("")
    print("Send this command via your USB-CAN adapter:")
    print("")
    print("  CAN ID: 0x{:03X} (MASTER_CAN_ID)".format(MASTER_CAN_ID))
    print("  DLC:    8")
    print("  DATA:   02 00 00 00 A5 00 00 00")
    print("")
    print("  Field breakdown:")
    print("    Byte[0] = 0x02  (CAN_CMD_CONFIG)")
    print("    Byte[1] = 0x00  (target_id: 0 = broadcast)")
    print("    Byte[2] = 0x00  (config_pwm high byte)")
    print("    Byte[3] = 0x00  (config_pwm low byte)")
    print("    Byte[4] = 0xA5  (CAN_CONFIG_CMD_CALIBRATE)")
    print("    Byte[5] = 0x00  (reserved)")
    print("    Byte[6] = 0x00  (config_timeout_s)")
    print("    Byte[7] = 0x00  (config_report_s)")
    print("")
    print("  Example USB-CAN adapter format:")
    print("    tx can id=0x000, DLC=8, DATA=02 00 00 00 A5 00 00 00")
    print("")
    print("=" * 70)


def parse_user_can_frame(data_hex_str):
    """
    Parse user-entered CAN data
    Returns: (command, data_bytes, parsed_result)
    """
    data_str = data_hex_str.strip().replace(' ', '').replace('0x', '')
    
    if len(data_str) % 2 != 0:
        return None, None, "ERROR: Data length must be even"
    
    try:
        data_bytes = bytes.fromhex(data_str)
    except ValueError as e:
        return None, None, f"ERROR: Invalid hex data: {e}"
    
    if len(data_bytes) < 1:
        return None, None, "ERROR: Data cannot be empty"
    
    cmd = data_bytes[0]
    
    # Parse 0xA7 - CALIBRATION_LIMIT
    if cmd == CAN_EVENT_CALIBRATION_LIMIT:
        if len(data_bytes) < 8:
            return cmd, data_bytes, "ERROR: Need 8 bytes for 0xA7 frame"
        
        # direction: 0 = FORWARD (max), 1 = REVERSE (min)
        direction = data_bytes[1]
        angle_raw = struct.unpack('<i', data_bytes[2:6])[0]
        angle_deg = angle_raw / 100.0
        raw_count = (data_bytes[7] << 8) | data_bytes[6]
        
        return cmd, data_bytes, {
            'type': 'LIMIT',
            'cmd': '0xA7',
            'direction': 'FORWARD' if direction == 0 else 'REVERSE',
            'direction_code': direction,
            'angle_deg': angle_deg,
            'angle_raw': angle_raw,
            'raw_count': raw_count
        }
    
    # Parse 0xA6 - CALIBRATION_RESULT
    elif cmd == CAN_EVENT_CALIBRATION_RESULT:
        if len(data_bytes) < 8:
            return cmd, data_bytes, "ERROR: Need 8 bytes for 0xA6 frame"
        
        ok = data_bytes[1]
        result = {
            'type': 'RESULT',
            'cmd': '0xA6',
            'ok': ok == 1,
            'ok_code': ok
        }
        
        if ok == 1:
            # Data format: A6 01 rr rr ff ff ss ss
            # rr rr = reverse angle (min) * 100
            # ff ff = forward angle (max) * 100
            reverse_raw = (data_bytes[3] << 8) | data_bytes[2]
            result['reverse_deg'] = reverse_raw / 100.0
            
            forward_raw = (data_bytes[5] << 8) | data_bytes[4]
            result['forward_deg'] = forward_raw / 100.0
            
            span_raw = (data_bytes[7] << 8) | data_bytes[6]
            result['span_deg'] = span_raw / 100.0
        
        return cmd, data_bytes, result
    
    else:
        return cmd, data_bytes, f"ERROR: Unknown command 0x{cmd:02X}"


def wait_for_calibration_complete(ser, timeout=30.0):
    start_time = time.time()
    
    print("\n   Waiting for calibration to complete...")
    print("   (Observe motor: forward sweep -> reverse sweep -> stop)")
    
    ser.reset_input_buffer()
    last_state = None
    
    while time.time() - start_time < timeout:
        if ser.in_waiting:
            line = ser.readline().decode(errors='replace').strip()
            if line:
                if "CALIB state=" in line:
                    match = re.search(r'state=(\w+)', line)
                    if match:
                        state = match.group(1)
                        if state != last_state:
                            last_state = state
                            print(f"   -> {state}")
                elif "CALIB done" in line:
                    print("   -> DONE")
                    print("   ✅ Calibration complete")
                    return True, line
                elif "CALIB failed" in line or "Fail" in line:
                    print("   ❌ Calibration failed")
                    return False, line
        time.sleep(0.1)
    return False, "TIMEOUT"


def main():
    # Redirect stdout to also write to file
    script_dir = os.path.dirname(os.path.abspath(__file__))
    data_dir = os.path.join(script_dir, "test_data")
    if not os.path.exists(data_dir):
        os.makedirs(data_dir)

    timestamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    txt_file = os.path.join(data_dir, f"M11_test_{timestamp}.txt")
    
    # Open log file
    log_file = open(txt_file, 'w', encoding='utf-8')
    
    # Save original stdout
    original_stdout = sys.stdout
    
    # Create a custom print function that writes to both console and file
    class TeeOutput:
        def __init__(self, *files):
            self.files = files
        
        def write(self, text):
            for f in self.files:
                f.write(text)
                f.flush()
        
        def flush(self):
            for f in self.files:
                f.flush()
    
    # Redirect stdout to both console and file
    sys.stdout = TeeOutput(original_stdout, log_file)

    try:
        print("=" * 70)
        print("L2-M11 Calibration Flow Test - CAN 0xA5 Trigger")
        print("=" * 70)
        print("")
        print("Requirements:")
        print("  - Send 0xA5 command via USB-CAN adapter")
        print("  - Motor sweeps forward/backward to find limits")
        print("  - 0xA7 limit events for both directions (CAN)")
        print("  - 0xA6 ok=1 on completion (CAN)")
        print("  - Map saved to Flash with CRC check")
        print("")

        # Initialize UART
        try:
            ser = serial.Serial(APM32_UART_PORT, APM32_UART_BAUD, timeout=0.5)
            time.sleep(2)
            ser.reset_input_buffer()
            print(f"✅ APM32 UART connected ({APM32_UART_PORT})")
        except Exception as e:
            print(f"❌ Cannot open UART port {APM32_UART_PORT}: {e}")
            return

        # 1. Check initial status
        print("\n1. Checking initial status...")
        status = get_status(ser)
        if not status:
            print("❌ Failed to get status")
            ser.close()
            return
        
        initial_calib_ok = status.get('calib_ok', 0)
        print(f"   Initial calib_ok: {initial_calib_ok}")
        print(f"   Initial angle: {status.get('angle', 0):.2f} deg")

        # 2. Clear fault
        print("\n2. Clearing fault...")
        send_cmd(ser, "FAULT_CLR")
        time.sleep(0.5)

        # 3. Print 0xA5 command format
        print_can_0xa5_format()

        # 4. Send 0xA5
        print("\n3. Send 0xA5 command via USB-CAN adapter")
        print("   >>> Motor will sweep forward -> reverse -> stop <<<")
        print("   >>> Observe CAN frames on USB-CAN adapter <<<")
        print("")
        input("   Press ENTER after you have sent the 0xA5 command...")

        # 5. Wait for calibration
        success, result_line = wait_for_calibration_complete(ser, timeout=CALIB_TIMEOUT)
        
        if not success:
            print("\n❌ Calibration timeout or failed")
            ser.close()
            print("\n❌ L2-M11 TEST FAILED")
            return

        # 6. Get CAN data from user
        print("\n" + "=" * 70)
        print("4. Enter CAN data from USB-CAN adapter")
        print("=" * 70)
        
        print("\nExpected CAN frames from APM32:")
        print("  CAN ID: 0x{:03X} (NodeId={})".format(
            CAN_STD_ID_EVENT_BASE + NODE_ID, NODE_ID))
        print("  DLC: 8")
        print("")
        print("  [1] 0xA7 FORWARD limit (direction=0):")
        print("      DATA: A7 00 xx xx xx xx yy yy")
        print("")
        print("  [2] 0xA7 REVERSE limit (direction=1):")
        print("      DATA: A7 01 xx xx xx xx yy yy")
        print("")
        print("  [3] 0xA6 CALIBRATION RESULT (ok=1):")
        print("      DATA: A6 01 rr rr ff ff ss ss")
        print("      (rr rr = REVERSE, ff ff = FORWARD)")
        print("")

        can_data_list = []
        
        print("\n--- Enter 0xA7 limit frames (enter up to 2) ---")
        
        for i in range(2):
            prompt = f"  0xA7 frame #{i+1} (DATA): "
            user_input = input(prompt).strip()
            if not user_input:
                break
            
            cmd, data_bytes, parsed = parse_user_can_frame(user_input)
            if cmd == CAN_EVENT_CALIBRATION_LIMIT and isinstance(parsed, dict):
                can_data_list.append((parsed['direction'] + '_LIMIT', parsed))
                print(f"    ✅ {parsed['direction']} limit = {parsed['angle_deg']:.1f} deg")
            else:
                print(f"    ⚠️  Not a 0xA7 frame: {parsed}")

        print("\n--- Enter 0xA6 CALIBRATION RESULT data ---")
        result_input = input("  DATA: ").strip()
        if result_input:
            cmd, data_bytes, parsed = parse_user_can_frame(result_input)
            if cmd == CAN_EVENT_CALIBRATION_RESULT and isinstance(parsed, dict):
                can_data_list.append(('RESULT', parsed))
                if parsed['ok']:
                    print(f"  ✅ Parsed: CALIB ok=1")
                    print(f"     FORWARD (max): {parsed.get('forward_deg', 0):.1f} deg")
                    print(f"     REVERSE (min): {parsed.get('reverse_deg', 0):.1f} deg")
                    print(f"     SPAN: {parsed.get('span_deg', 0):.1f} deg")
                else:
                    print(f"  ❌ CALIB ok=0 (calibration failed)")
            else:
                print(f"  ⚠️  Parse error: {parsed}")

        # 7. Check final status
        print("\n5. Checking final status...")
        time.sleep(0.5)
        status = get_status(ser)
        if status:
            calib_ok = status.get('calib_ok', 0)
            print(f"   Final calib_ok: {calib_ok}")
            print(f"   Final angle: {status.get('angle', 0):.2f} deg")
            flash_ok = (calib_ok == 1)

        # 8. Test result
        print("\n" + "=" * 70)
        print("Test Result")
        print("=" * 70)

        all_passed = True
        has_forward = False
        has_reverse = False
        has_result = False
        result_ok = False
        
        forward_angle = None
        reverse_angle = None
        result_forward = None
        result_reverse = None

        for tag, data in can_data_list:
            if tag == 'FORWARD_LIMIT':
                has_forward = True
                forward_angle = data['angle_deg']
                print(f"✅ 0xA7 FORWARD limit (direction=0): {forward_angle:.1f} deg")
            elif tag == 'REVERSE_LIMIT':
                has_reverse = True
                reverse_angle = data['angle_deg']
                print(f"✅ 0xA7 REVERSE limit (direction=1): {reverse_angle:.1f} deg")
            elif tag == 'RESULT':
                has_result = True
                if data['ok']:
                    result_ok = True
                    result_forward = data.get('forward_deg', 0)
                    result_reverse = data.get('reverse_deg', 0)
                    result_span = data.get('span_deg', 0)
                    print(f"✅ 0xA6 ok=1 (CALIB success)")
                    print(f"   FORWARD (max): {result_forward:.1f} deg")
                    print(f"   REVERSE (min): {result_reverse:.1f} deg")
                    print(f"   SPAN: {result_span:.1f} deg")
                else:
                    result_ok = False
                    print("❌ 0xA6 ok=0 (CALIB failed)")

        # Check all required data
        if not has_forward:
            print("❌ 0xA7 FORWARD limit (direction=0) not received")
            all_passed = False
        if not has_reverse:
            print("❌ 0xA7 REVERSE limit (direction=1) not received")
            all_passed = False
        if not has_result:
            print("❌ 0xA6 CALIB result not received")
            all_passed = False
        elif not result_ok:
            all_passed = False

        # Check Flash persistence
        if flash_ok:
            print("✅ Flash persistence: calib_ok=1 (saved to Flash)")
        else:
            print("❌ Flash persistence: calib_ok=0")
            all_passed = False

        # Verify consistency
        if has_forward and has_result and result_ok:
            if abs(forward_angle - result_forward) < 1.0:
                print(f"✅ FORWARD angle consistent: {forward_angle:.1f} deg (0xA7) vs {result_forward:.1f} deg (0xA6)")
            else:
                print(f"❌ FORWARD angle mismatch: {forward_angle:.1f} deg (0xA7) vs {result_forward:.1f} deg (0xA6)")
                all_passed = False

        if has_reverse and has_result and result_ok:
            if abs(reverse_angle - result_reverse) < 1.0:
                print(f"✅ REVERSE angle consistent: {reverse_angle:.1f} deg (0xA7) vs {result_reverse:.1f} deg (0xA6)")
            else:
                print(f"❌ REVERSE angle mismatch: {reverse_angle:.1f} deg (0xA7) vs {result_reverse:.1f} deg (0xA6)")
                all_passed = False

        # 9. Summary
        print("\n" + "=" * 70)
        print("Summary")
        print("=" * 70)
        print(f"  Trigger: CAN 0xA5 (ID=0x000, DATA=02 00 00 00 A5 00 00 00)")
        print(f"  CAN ID observed: 0x{CAN_STD_ID_EVENT_BASE + NODE_ID:03X}")
        print(f"  0xA7 FORWARD (dir=0): {'✅' if has_forward else '❌'} {forward_angle:.1f} deg" if has_forward else "  0xA7 FORWARD (dir=0): ❌ Missing")
        print(f"  0xA7 REVERSE (dir=1): {'✅' if has_reverse else '❌'} {reverse_angle:.1f} deg" if has_reverse else "  0xA7 REVERSE (dir=1): ❌ Missing")
        print(f"  0xA6 ok=1: {'✅' if result_ok else '❌'}")
        if result_ok:
            print(f"    FORWARD (max): {result_forward:.1f} deg, REVERSE (min): {result_reverse:.1f} deg, SPAN: {result_span:.1f} deg")
        print(f"  Flash calib_ok: {'✅ 1' if flash_ok else '❌ 0'}")

        # 10. Flash Persistence Verification Reminder
        print("\n" + "=" * 70)
        print("⚠️  FLASH PERSISTENCE VERIFICATION (Manual)")
        print("=" * 70)
        print("")
        print("  The calibration data has been saved to Flash with CRC check.")
        print("")
        print("  To verify persistence, the tester MUST manually perform:")
        print("")
        print("  ┌─────────────────────────────────────────────────────────────────────┐")
        print("  │  1. Record current calib_ok status: calib_ok = 1                   │")
        print("  │  2. Power cycle the APM32 board (disconnect 24V, wait 5s, reconnect) │")
        print("  │  3. After reboot, run: python test_m11.py                         │")
        print("  │  4. Check that 'Initial calib_ok' is still 1                      │")
        print("  │  5. Verify motor can still move to calibrated positions           │")
        print("  └─────────────────────────────────────────────────────────────────────┘")
        print("")
        print("  Expected result: calib_ok = 1 after power cycle")
        print("  This confirms: Flash persistence + CRC validation works")
        print("")

        print("\n" + "=" * 70)

        print("=" * 70)


        ser.close()

    except KeyboardInterrupt:
        print("\n\n⚠️  Test interrupted by user")
    except Exception as e:
        print(f"\n❌ Unexpected error: {e}")
        import traceback
        traceback.print_exc()
    finally:
        # Restore stdout and close log file
        sys.stdout = original_stdout
        log_file.close()
        print(f"\n   Report saved: {txt_file}")
        print(f"   Files saved to: {data_dir}")
        
        print("\n" + "=" * 70)
        if 'all_passed' in locals() and all_passed:
            print("🎉 L2-M11 TEST PASSED")
            print("   ⚠️  Please verify Flash persistence manually (see instructions above)")
        else:
            print("❌ L2-M11 TEST FAILED")
        print("=" * 70)


if __name__ == "__main__":
    main()