"""
L2-M11 Debug - Monitor Calibration Raw Values
This script monitors the raw encoder values during calibration
to see why CalibrationRawIsStable() is failing.
"""

import serial
import time
import re
import os
from datetime import datetime

# ============ CONFIGURATION ============
APM32_UART_PORT = "COM3"
APM32_UART_BAUD = 115200


def send_cmd(ser, cmd, wait=0.05):
    ser.write((cmd + "\n").encode())
    time.sleep(wait)


def read_serial_line(ser, timeout=0.1):
    if ser.in_waiting:
        return ser.readline().decode(errors='replace').strip()
    return None


def main():
    print("=" * 70)
    print("L2-M11 Debug - Monitor Calibration Raw Values")
    print("=" * 70)
    print("")
    print("This script monitors raw encoder values during calibration")
    print("to see why CalibrationRawIsStable() is failing.")
    print("")

    try:
        ser = serial.Serial(APM32_UART_PORT, APM32_UART_BAUD, timeout=0.1)
        time.sleep(2)
        ser.reset_input_buffer()
        print(f"✅ UART connected ({APM32_UART_PORT})")
    except Exception as e:
        print(f"❌ Cannot open UART port: {e}")
        return

    print("\n" + "=" * 70)
    print("Starting calibration monitor...")
    print("Look for raw= values and stable= count")
    print("=" * 70)
    print("")
    print("Format: cycle | raw | diff | stable | state")
    print("-" * 70)

    # Send CALIB command
    send_cmd(ser, "CALIB")
    time.sleep(0.5)

    last_raw = None
    last_stable = None
    last_state = None
    state_changes = []
    
    start_time = time.time()
    timeout = 30.0

    print(f"\n{'Time(s)':<8} {'Cycle':<8} {'Raw':<8} {'Diff':<8} {'Stable':<10} {'State'}")
    print("-" * 70)

    while time.time() - start_time < timeout:
        line = read_serial_line(ser, 0.05)
        if line:
            elapsed = time.time() - start_time
            
            # Parse CALIB state line
            if "CALIB state=" in line:
                # Extract values
                cycle_match = re.search(r'cycle=(\d+)', line)
                raw_match = re.search(r'raw=(\d+)', line)
                stable_match = re.search(r'stable=(\d+)/(\d+)', line)
                state_match = re.search(r'state=(\w+)', line)
                
                cycle = cycle_match.group(1) if cycle_match else "?"
                raw = int(raw_match.group(1)) if raw_match else None
                stable = stable_match.group(1) if stable_match else "?"
                stable_max = stable_match.group(2) if stable_match else "?"
                state = state_match.group(1) if state_match else "?"
                
                # Calculate diff
                diff = "N/A"
                if raw is not None and last_raw is not None:
                    diff_val = abs(raw - last_raw)
                    diff = str(diff_val)
                
                # Check if stable changed
                stable_changed = False
                if stable != last_stable:
                    stable_changed = True
                    last_stable = stable
                
                # Check if state changed
                if state != last_state:
                    last_state = state
                    state_changes.append((elapsed, state))
                    print(f"--- STATE CHANGE: {state} ---")
                
                # Print with color indicator for stable changes
                indicator = "⚠️" if stable_changed else " "
                print(f"{elapsed:<8.2f} {cycle:<8} {raw:<8} {diff:<8} {stable}/{stable_max:<10} {state} {indicator}")
                
                # Highlight when stable is reset
                if stable == "0" and int(stable_match.group(1)) == 0:
                    print(f"  ⚠️  STABLE RESET TO 0 at cycle {cycle}!")
                
                last_raw = raw
            
            # Check for CALIB done
            if "CALIB done" in line:
                print("\n" + "=" * 70)
                print("✅ CALIBRATION COMPLETE")
                print("=" * 70)
                print(f"  {line}")
                break
            
            # Check for failure
            if "CALIB failed" in line or "Fail" in line:
                print("\n" + "=" * 70)
                print("❌ CALIBRATION FAILED")
                print("=" * 70)
                print(f"  {line}")
                break

        time.sleep(0.01)

    print("\n" + "=" * 70)
    print("Summary")
    print("=" * 70)
    
    if state_changes:
        print("State transitions:")
        for ts, state in state_changes:
            print(f"  {ts:.1f}s -> {state}")
    
    print("\nAnalysis:")
    print("  - If stable keeps resetting to 0, the encoder raw value is changing")
    print("  - This means the motor is not stable at the limit")
    print("  - Possible causes:")
    print("    1. Motor is still moving (PWM too high?)")
    print("    2. Mechanical limit not reached")
    print("    3. Encoder noise")
    print("    4. Motor oscillating at limit")

    ser.close()
    print("\nTest complete")


if __name__ == "__main__":
    main()