"""
L2-M08 Trapezoidal Velocity Profile Test
Fully automatic: move from current angle to 0°, then to 71.5°
Supports both forward and reverse motion
"""

import serial
import time
import os
from datetime import datetime

# ========== Configuration ==========
PORT = "COM3"                    # APM32 COM port
BAUD = 115200
START_ANGLE = 0.0                # Start angle (target after first move)
TARGET_ANGLE = 71.5              # Final target angle
TOLERANCE = 1.5                  # Position tolerance (degrees)
SAMPLE_INTERVAL = 0.02           # Sampling interval 20ms


def send_cmd(ser, cmd):
    """Send command"""
    ser.write((cmd + "\n").encode())
    time.sleep(0.02)


def read_ts_line(ser, timeout=0.5):
    """Read one line starting with [TS]"""
    start = time.time()
    while time.time() - start < timeout:
        if ser.in_waiting:
            line = ser.readline().decode(errors='replace').strip()
            if line.startswith("[TS]"):
                return line
    return None


def get_angle(ser, timeout=1.0):
    """Get current angle from STATUS command"""
    ser.reset_input_buffer()
    send_cmd(ser, "STATUS")
    start = time.time()
    while time.time() - start < timeout:
        if ser.in_waiting:
            line = ser.readline().decode(errors='replace').strip()
            if line.startswith("[TS]") and "angle_x100=" in line:
                parts = line.split("angle_x100=")
                if len(parts) > 1:
                    try:
                        return int(parts[1].split()[0]) / 100.0
                    except:
                        pass
        time.sleep(0.02)
    return None


def get_calibration_status(ser):
    """Check if sensor is calibrated"""
    ser.reset_input_buffer()
    send_cmd(ser, "STATUS")
    start = time.time()
    while time.time() - start < 2.0:
        if ser.in_waiting:
            line = ser.readline().decode(errors='replace').strip()
            if line.startswith("[TS]") and "calib_ok=" in line:
                if "calib_ok=1" in line:
                    return True
                else:
                    return False
        time.sleep(0.05)
    return False


def move_to_angle(ser, target_angle, timeout=10.0):
    cmd = f"MOVE {int(target_angle * 100)} 0"
    print(f"     Sending: {cmd}")
    send_cmd(ser, cmd)
    
    start_time = time.time()
    last_angle = None
    stable_count = 0
    
    while time.time() - start_time < timeout:
        angle = get_angle(ser, timeout=0.5)
        if angle is not None:
            error = abs(angle - target_angle)
            print(f"     angle={angle:.2f}°, error={error:.2f}°")
            
            if error <= TOLERANCE:
                return True, angle
            
            if last_angle is not None and abs(angle - last_angle) < 0.1:
                stable_count += 1
                if stable_count >= 5:
                    print(f"     Angle stable at {angle:.2f}°, continuing...")
                    return True, angle
            else:
                stable_count = 0
            
            last_angle = angle
        time.sleep(0.1)
    
    return False, last_angle


def export_to_csv(data, velocities, accelerations, max_velocity, max_acceleration, 
                  settling_error, total_angle, total_time, avg_velocity, filename):
    import csv
    with open(filename, 'w', newline='', encoding='utf-8') as f:
        writer = csv.writer(f)
        writer.writerow(['Time_s', 'Angle_deg', 'Velocity_dps', 'Acceleration_dps2'])
        
        for i, (t, angle) in enumerate(data):
            v = velocities[i] if i < len(velocities) else 0
            a = accelerations[i] if i < len(accelerations) else 0
            writer.writerow([f"{t:.3f}", f"{angle:.3f}", f"{v:.2f}", f"{a:.2f}"])
        
        writer.writerow([])
        writer.writerow(['Summary', 'Value', 'Requirement', 'Status'])
        writer.writerow(['StartAngle_deg', f"{data[0][1]:.2f}", '-', '-'])
        writer.writerow(['TargetAngle_deg', f"{TARGET_ANGLE:.2f}", '-', '-'])
        writer.writerow(['FinalAngle_deg', f"{data[-1][1]:.2f}", '-', '-'])
        writer.writerow(['TotalAngle_deg', f"{total_angle:.2f}", '-', '-'])
        writer.writerow(['TotalTime_s', f"{total_time:.3f}", '-', '-'])
        writer.writerow(['AvgVelocity_dps', f"{avg_velocity:.2f}", '-', '-'])
        writer.writerow(['PeakVelocity_dps', f"{max_velocity:.2f}", '<= 120', 'PASS' if max_velocity <= 120 else 'FAIL'])
        writer.writerow(['PeakAcceleration_dps2', f"{max_acceleration:.2f}", '<= 360', 'PASS' if max_acceleration <= 360 else 'FAIL'])
        writer.writerow(['SettlingError_deg', f"{settling_error:.2f}", '<= 1.5', 'PASS' if settling_error <= 1.5 else 'FAIL'])
        writer.writerow(['DataPoints', f"{len(data)}", '-', '-'])
    
    print(f"   CSV saved to: {filename}")


def save_log_txt(content, filename):
    with open(filename, 'w', encoding='utf-8') as f:
        f.write(content)
    print(f"   Log saved to: {filename}")


def main():
    print("=" * 60)
    print("L2-M08 Trapezoidal Velocity Profile Test")
    print(f"Current position → 0° → {TARGET_ANGLE}°")
    print("=" * 60)
    
    script_dir = os.path.dirname(os.path.abspath(__file__))
    data_dir = os.path.join(script_dir, "test_data")
    if not os.path.exists(data_dir):
        os.makedirs(data_dir)
        print(f"Created folder: {data_dir}")
    
    timestamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    csv_file = os.path.join(data_dir, f"M08_test_{timestamp}.csv")
    txt_file = os.path.join(data_dir, f"M08_test_{timestamp}.txt")
    
    try:
        ser = serial.Serial(PORT, BAUD, timeout=0.5)
        time.sleep(2)
        ser.reset_input_buffer()
    except Exception as e:
        print(f"❌ Cannot open serial port {PORT}: {e}")
        return
    
    log_lines = []
    log_lines.append("=" * 60)
    log_lines.append("L2-M08 Trapezoidal Velocity Profile Test")
    log_lines.append(f"Target: 0° → {TARGET_ANGLE}°")
    log_lines.append(f"Test time: {datetime.now().strftime('%Y-%m-%d %H:%M:%S')}")
    log_lines.append("=" * 60)
    
    # 1. Clear fault
    print("\n1. Clearing fault...")
    send_cmd(ser, "FAULT_CLR")
    time.sleep(0.5)
    
    # 2. Check calibration
    if not get_calibration_status(ser):
        print("❌ Sensor not calibrated. Please send CALIB in XCOM first")
        ser.close()
        return
    print("   Calibration: OK")
    log_lines.append("Calibration: OK")
    
    # 3. Get current angle
    current_angle = get_angle(ser)
    print(f"\n   Current angle: {current_angle}°")
    log_lines.append(f"Initial angle: {current_angle}°")
    
    # 4. Move to 0° (from current position, can be forward or reverse)
    print(f"\n2. Moving from {current_angle}° to {START_ANGLE}°...")
    success, final_angle = move_to_angle(ser, START_ANGLE, timeout=15.0)
    if not success:
        print(f"❌ Timeout moving to start angle, final angle: {final_angle}°")
        ser.close()
        return
    print(f"   Reached {final_angle:.2f}°")
    log_lines.append(f"Moved to start angle: {final_angle:.2f}°")
    
    time.sleep(0.5)
    
    # 5. Start motion from 0° to 71.5° and record data
    print(f"\n3. Starting motion: {START_ANGLE}° → {TARGET_ANGLE}°")
    send_cmd(ser, f"MOVE {int(TARGET_ANGLE * 100)} 0")
    
    data = []
    start_time = time.time()
    
    print("   Recording data...")
    
    try:
        while True:
            angle = get_angle(ser, timeout=0.2)
            if angle is not None:
                t = time.time() - start_time
                data.append((t, angle))
                print(f"     t={t:.3f}s, angle={angle:.3f}°")
                
                if abs(angle - TARGET_ANGLE) <= TOLERANCE:
                    print(f"\n   Reached target, final angle: {angle:.3f}°")
                    break
            
            time.sleep(SAMPLE_INTERVAL)
    except KeyboardInterrupt:
        print("\n   Recording interrupted by user")
    
    ser.close()
    
    # 6. Analyze data
    if len(data) < 5:
        print("❌ Insufficient data points")
        return
    
    times = [d[0] for d in data]
    angles = [d[1] for d in data]
    
    # Calculate velocities
    velocities = [0]
    for i in range(1, len(times)):
        dt = times[i] - times[i-1]
        if dt > 0:
            v = abs(angles[i] - angles[i-1]) / dt
            velocities.append(v)
        else:
            velocities.append(0)
    
    # Calculate accelerations
    accelerations = [0, 0]
    for i in range(2, len(velocities)):
        dt = times[i] - times[i-1]
        if dt > 0:
            a = abs(velocities[i] - velocities[i-1]) / dt
            accelerations.append(a)
        else:
            accelerations.append(0)
    
    max_velocity = max(velocities) if velocities else 0
    max_acceleration = max(accelerations) if accelerations else 0
    final_angle = angles[-1]
    settling_error = abs(final_angle - TARGET_ANGLE)
    
    total_angle = abs(angles[-1] - angles[0])
    total_time = times[-1] - times[0]
    avg_velocity = total_angle / total_time if total_time > 0 else 0
    
    print("\n" + "=" * 60)
    print("Test Results")
    print("=" * 60)
    print(f"Start angle (actual): {angles[0]:.2f}°")
    print(f"Target angle: {TARGET_ANGLE:.2f}°")
    print(f"Final angle: {final_angle:.2f}°")
    print(f"Total angle traveled: {total_angle:.2f}°")
    print(f"Total time: {total_time:.3f}s")
    print(f"Average velocity: {avg_velocity:.2f} dps")
    print(f"Peak velocity: {max_velocity:.2f} dps (≤ 120 dps)")
    print(f"Peak acceleration: {max_acceleration:.2f} dps² (≤ 360 dps²)")
    print(f"Settling error: {settling_error:.2f}° (≤ 1.5°)")
    print(f"Data points: {len(data)}")
    print("=" * 60)
    
    velocity_ok = max_velocity <= 120
    accel_ok = max_acceleration <= 360
    settling_ok = settling_error <= 1.5
    
    print("\nEvaluation:")
    print(f"  Peak velocity ≤ 120 dps: {'✅ PASS' if velocity_ok else '❌ FAIL'} ({max_velocity:.2f})")
    print(f"  Peak acceleration ≤ 360 dps²: {'✅ PASS' if accel_ok else '❌ FAIL'} ({max_acceleration:.2f})")
    print(f"  Settling stability: {'✅ PASS' if settling_ok else '❌ FAIL'} ({settling_error:.2f}°)")
    
    log_lines.append("")
    log_lines.append("=" * 60)
    log_lines.append("Test Results")
    log_lines.append("=" * 60)
    log_lines.append(f"Start angle: {angles[0]:.2f}°")
    log_lines.append(f"Target angle: {TARGET_ANGLE:.2f}°")
    log_lines.append(f"Final angle: {final_angle:.2f}°")
    log_lines.append(f"Total angle traveled: {total_angle:.2f}°")
    log_lines.append(f"Total time: {total_time:.3f}s")
    log_lines.append(f"Average velocity: {avg_velocity:.2f} dps")
    log_lines.append(f"Peak velocity: {max_velocity:.2f} dps (≤ 120 dps)")
    log_lines.append(f"Peak acceleration: {max_acceleration:.2f} dps² (≤ 360 dps²)")
    log_lines.append(f"Settling error: {settling_error:.2f}° (≤ 1.5°)")
    log_lines.append(f"Data points: {len(data)}")
    log_lines.append("")
    log_lines.append("Evaluation:")
    log_lines.append(f"  Peak velocity ≤ 120 dps: {'PASS' if velocity_ok else 'FAIL'} ({max_velocity:.2f})")
    log_lines.append(f"  Peak acceleration ≤ 360 dps²: {'PASS' if accel_ok else 'FAIL'} ({max_acceleration:.2f})")
    log_lines.append(f"  Settling stability: {'PASS' if settling_ok else 'FAIL'} ({settling_error:.2f}°)")
    
    if velocity_ok and accel_ok and settling_ok:
        log_lines.append("")
        log_lines.append("RESULT: L2-M08 TEST PASSED")
        print("\n🎉 L2-M08 TEST PASSED")
    else:
        log_lines.append("")
        log_lines.append("RESULT: L2-M08 TEST FAILED")
        print("\n❌ L2-M08 TEST FAILED")
    
    export_to_csv(data, velocities, accelerations, max_velocity, max_acceleration,
                  settling_error, total_angle, total_time, avg_velocity, csv_file)
    
    save_log_txt("\n".join(log_lines), txt_file)
    
    print(f"\nFiles saved to: {data_dir}")


if __name__ == "__main__":
    main()