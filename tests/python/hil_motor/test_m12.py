"""
L2-M12 Current Sense Qualitative Test
Compare motor current (serial) with system current (DP100)
States: Stop / No-load / Light braking

Data sources:
- Motor current: serial port (CURRENT=xxx mA, 20Hz from firmware) - continuously read
- System current: DP100 CSV (C:\software\POWER\data\*.CSV)
- System voltage: DP100 CSV

Data alignment: All data is timestamped with absolute system time for alignment.
"""

import serial
import time
import re
import os
import glob
import threading
from datetime import datetime
import matplotlib.pyplot as plt
import matplotlib
matplotlib.use('TkAgg')

# ============ CONFIGURATION ============
APM32_PORT = "COM3"
APM32_BAUD = 115200

DP100_DATA_DIR = r"C:\software\POWER\data"

# Motor positions
START_ANGLE = 0.0
TARGET_ANGLE = 65.0

POSITION_TOLERANCE = 3.0

# Data collection duration during movement (seconds)
MOVEMENT_COLLECT_DURATION = 3.0

# Sample interval: 0.01s = 100Hz polling, but actual data rate is 20Hz (50ms)
SAMPLE_INTERVAL = 0.01


def send_cmd(ser, cmd, wait=0.05):
    ser.write((cmd + "\n").encode())
    time.sleep(wait)


def get_status(ser):
    """Get motor status from APM32, including current_mA if available"""
    ser.reset_input_buffer()
    send_cmd(ser, "STATUS")
    start = time.time()
    while time.time() - start < 1.0:
        if ser.in_waiting:
            line = ser.readline().decode(errors='replace').strip()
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
                match = re.search(r'current_mA=(\d+)', line)
                result['current'] = int(match.group(1)) if match else None
                match = re.search(r'calib_ok=(\d+)', line)
                result['calib_ok'] = int(match.group(1)) if match else None
                return result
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
        time.sleep(0.05)
    return None


def get_angle(ser):
    status = get_status(ser)
    if status and status.get('angle') is not None:
        return status['angle']
    return None


def get_current_from_serial(ser, timeout=0.02):
    """
    Read current from serial output.
    Priority: CURRENT=xxx mA (高频, 50ms) > current_mA=xxx (低频, 500ms)
    Returns: current in mA, or None
    """
    start = time.time()
    while time.time() - start < timeout:
        if ser.in_waiting:
            line = ser.readline().decode(errors='replace').strip()
            if line:
                # 优先匹配高频 CURRENT=xxx mA (50ms)
                match = re.search(r'CURRENT=(\d+)', line)
                if match:
                    return int(match.group(1))
                # 备用：current_mA=xxx (500ms)
                match = re.search(r'current_mA=(\d+)', line)
                if match:
                    return int(match.group(1))
        time.sleep(0.001)
    return None


def wait_for_angle(ser, target_angle, timeout=15.0, tolerance=POSITION_TOLERANCE):
    start_time = time.time()
    stable_count = 0
    
    print(f"   Waiting for {target_angle:.1f}° ± {tolerance:.1f}°...")
    
    while time.time() - start_time < timeout:
        angle = get_angle(ser)
        if angle is not None:
            print(f"      angle: {angle:.2f}°")
            if abs(angle - target_angle) <= tolerance:
                stable_count += 1
                if stable_count >= 2:
                    print(f"   ✅ Reached {angle:.2f}°")
                    return True, angle
            else:
                stable_count = 0
        time.sleep(0.2)
    
    final_angle = get_angle(ser)
    if final_angle is not None:
        print(f"   ⚠️  Timeout at {final_angle:.2f}°")
        return False, final_angle
    return False, None


def get_latest_dp100_csv():
    if not os.path.exists(DP100_DATA_DIR):
        print(f"   ⚠️  Directory not found: {DP100_DATA_DIR}")
        return None
    
    csv_files = glob.glob(os.path.join(DP100_DATA_DIR, "*.CSV")) + glob.glob(os.path.join(DP100_DATA_DIR, "*.csv"))
    if not csv_files:
        print(f"   ⚠️  No CSV files found")
        return None
    
    latest_file = max(csv_files, key=os.path.getmtime)
    print(f"   📄 DP100 CSV: {os.path.basename(latest_file)}")
    print(f"      Full path: {latest_file}")
    return latest_file


def read_dp100_data(csv_file):
    """Read DP100 CSV data with absolute timestamps"""
    try:
        encodings = ['utf-8', 'gbk', 'gb2312', 'latin-1', 'cp1252']
        content = None
        
        for encoding in encodings:
            try:
                with open(csv_file, 'r', encoding=encoding) as f:
                    content = f.read()
                break
            except:
                continue
        
        if content is None:
            return [], [], []
        
        lines = content.strip().split('\n')
        if len(lines) < 2:
            return [], [], []
        
        first_line = lines[0]
        if '\t' in first_line:
            delimiter = '\t'
        else:
            delimiter = ','
        
        header_parts = first_line.split(delimiter)
        time_idx = None
        volt_idx = None
        curr_idx = None
        
        for i, col in enumerate(header_parts):
            col_lower = col.lower().strip()
            if '时间' in col_lower or 'time' in col_lower:
                time_idx = i
            elif '电压' in col_lower or 'voltage' in col_lower:
                volt_idx = i
            elif '电流' in col_lower or 'current' in col_lower:
                curr_idx = i
        
        if time_idx is None:
            time_idx = 0
        if volt_idx is None:
            volt_idx = 1
        if curr_idx is None:
            curr_idx = 2
        
        # Get reference time: use file modification time as reference
        ref_time = os.path.getmtime(csv_file)
        # Get the start time from the first sample
        first_line_data = lines[1].split(delimiter)
        first_time_str = first_line_data[time_idx].strip()
        
        # Parse first time to get the absolute start time
        if ':' in first_time_str:
            time_parts = first_time_str.split(':')
            if len(time_parts) == 4:  # HH:MM:SS:mmm
                h = int(time_parts[0])
                m = int(time_parts[1])
                s = int(time_parts[2])
                ms = int(time_parts[3])
                # Use today's date with this time
                now = datetime.now()
                dt = datetime(now.year, now.month, now.day, h, m, s, ms * 1000)
                # If this time is in the future, assume it's from yesterday
                if dt > now:
                    from datetime import timedelta
                    dt = dt - timedelta(days=1)
                start_abs_time = dt.timestamp()
            else:
                start_abs_time = ref_time
        else:
            # Time is seconds from start
            try:
                start_abs_time = ref_time + float(first_time_str)
            except:
                start_abs_time = ref_time
        
        print(f"   Reference time: {datetime.fromtimestamp(start_abs_time).strftime('%H:%M:%S')}")
        
        timestamps = []  # absolute timestamps
        voltages = []
        currents = []
        
        for line in lines[1:]:
            if not line.strip():
                continue
            
            parts = line.split(delimiter)
            if len(parts) <= max(time_idx, volt_idx, curr_idx):
                continue
            
            try:
                time_str = parts[time_idx].strip()
                if ':' in time_str:
                    time_parts = time_str.split(':')
                    if len(time_parts) == 4:  # HH:MM:SS:mmm
                        h = int(time_parts[0])
                        m = int(time_parts[1])
                        s = int(time_parts[2])
                        ms = int(time_parts[3])
                        # Calculate time difference from start
                        dt_start = datetime.fromtimestamp(start_abs_time)
                        dt_sample = datetime(dt_start.year, dt_start.month, dt_start.day, h, m, s, ms * 1000)
                        # Handle day wrap
                        if dt_sample < dt_start:
                            from datetime import timedelta
                            dt_sample = dt_sample + timedelta(days=1)
                        timestamps.append(dt_sample.timestamp())
                    elif len(time_parts) == 3:  # HH:MM:SS
                        h = int(time_parts[0])
                        m = int(time_parts[1])
                        s = int(time_parts[2])
                        dt_start = datetime.fromtimestamp(start_abs_time)
                        dt_sample = datetime(dt_start.year, dt_start.month, dt_start.day, h, m, s)
                        if dt_sample < dt_start:
                            from datetime import timedelta
                            dt_sample = dt_sample + timedelta(days=1)
                        timestamps.append(dt_sample.timestamp())
                    else:
                        continue
                else:
                    # Time is seconds from start
                    try:
                        t = float(time_str)
                        timestamps.append(start_abs_time + t)
                    except:
                        continue
                
                v = float(parts[volt_idx].strip())
                i_a = float(parts[curr_idx].strip())
                
                voltages.append(v)
                currents.append(i_a * 1000.0)
                
            except (ValueError, IndexError) as e:
                continue
        
        if timestamps:
            print(f"   ✅ Loaded {len(timestamps)} DP100 samples")
            print(f"      Time range: {datetime.fromtimestamp(timestamps[0]).strftime('%H:%M:%S.%f')[:-3]} - {datetime.fromtimestamp(timestamps[-1]).strftime('%H:%M:%S.%f')[:-3]}")
            print(f"      Current range: {min(currents):.0f}mA - {max(currents):.0f}mA")
        
        return timestamps, voltages, currents
        
    except Exception as e:
        print(f"   ⚠️  Error reading CSV: {e}")
        return [], [], []


class SerialCurrentReader:
    """
    Continuous serial current reader running in background thread.
    Collects all CURRENT=xxx mA values with timestamps.
    """
    
    def __init__(self, ser):
        self.ser = ser
        self.running = False
        self.samples = []  # list of (timestamp_abs, current_mA, angle)
        self.thread = None
        
    def start(self):
        self.running = True
        self.samples = []
        self.thread = threading.Thread(target=self._collect_loop, daemon=True)
        self.thread.start()
        print("   ✅ Continuous current reader started")
        
    def stop(self):
        self.running = False
        if self.thread:
            self.thread.join(timeout=1.0)
        print(f"   ✅ Continuous current reader stopped, collected {len(self.samples)} samples")
        
    def _collect_loop(self):
        """Continuous collection loop"""
        while self.running:
            if self.ser.in_waiting:
                line = self.ser.readline().decode(errors='replace').strip()
                if line:
                    # Look for CURRENT=xxx mA
                    match = re.search(r'CURRENT=(\d+)', line)
                    if match:
                        current = int(match.group(1))
                        timestamp_abs = time.time()
                        # Try to get angle from the same line or recent status
                        angle = None
                        angle_match = re.search(r'angle=([\d.]+)', line)
                        if angle_match:
                            angle = float(angle_match.group(1))
                        self.samples.append((timestamp_abs, current, angle))
                    # Also look for current_mA as backup
                    match = re.search(r'current_mA=(\d+)', line)
                    if match:
                        current = int(match.group(1))
                        timestamp_abs = time.time()
                        angle = None
                        angle_match = re.search(r'angle=([\d.]+)', line)
                        if angle_match:
                            angle = float(angle_match.group(1))
                        self.samples.append((timestamp_abs, current, angle))
            time.sleep(0.001)
    
    def get_samples(self):
        """Get all collected samples"""
        return self.samples.copy()
    
    def get_samples_since(self, start_time):
        """Get samples collected since start_time"""
        return [(ts, c, a) for ts, c, a in self.samples if ts >= start_time]
    
    def clear(self):
        """Clear collected samples"""
        self.samples = []
    
    def get_stats(self, start_time=None, end_time=None):
        """Get statistics for samples in time range"""
        if start_time is None:
            start_time = 0
        if end_time is None:
            end_time = float('inf')
        
        filtered = [(ts, c) for ts, c, _ in self.samples if start_time <= ts <= end_time and c is not None]
        if not filtered:
            return None, None, None, None
        
        currents = [c for _, c in filtered]
        return len(currents), sum(currents)/len(currents), min(currents), max(currents)


def plot_results(motor_data, dp100_data, state_info, filename, csv_filename, motor_start_abs):
    fig, axes = plt.subplots(2, 2, figsize=(14, 10))
    
    csv_info = f"DP100: {csv_filename}" if csv_filename else "No DP100 data"
    fig.suptitle(f'L2-M12 Current Sense Test - Current & Power Comparison\n{csv_info}', 
                 fontsize=14, fontweight='bold')
    
    # Motor data - use absolute timestamps, align to motor_start
    motor_abs_times = motor_data.get('abs_times', [])
    motor_currents = motor_data.get('currents', [])
    motor_angles = motor_data.get('angles', [])
    
    # Convert to relative time from motor start
    if motor_abs_times and motor_start_abs is not None:
        motor_times = [t - motor_start_abs for t in motor_abs_times]
    else:
        motor_times = []
    
    # DP100 data - use absolute timestamps, align to motor_start
    dp100_abs_times = dp100_data.get('abs_times', [])
    dp100_currents = dp100_data.get('currents', [])
    dp100_voltages = dp100_data.get('voltages', [])
    
    if dp100_abs_times and motor_start_abs is not None:
        dp100_times = [t - motor_start_abs for t in dp100_abs_times]
    else:
        dp100_times = []
    
    motor_voltage = 24.0
    motor_power = [c * motor_voltage / 1000.0 if c is not None else None for c in motor_currents]
    dp100_power = [dp100_currents[i] * dp100_voltages[i] / 1000.0 if dp100_currents[i] is not None else None 
                   for i in range(len(dp100_times))]
    
    state_times = state_info.get('times', [])
    state_labels = state_info.get('labels', [])
    
    # Plot 1: Motor Current
    ax1 = axes[0, 0]
    if motor_times:
        ax1.plot(motor_times, motor_currents, 'b-', linewidth=1.5, marker='o', markersize=2, label='Motor Current (20Hz)')
    else:
        ax1.text(0.5, 0.5, 'No motor data', ha='center', va='center', transform=ax1.transAxes)
    ax1.set_xlabel('Time (s)')
    ax1.set_ylabel('Current (mA)')
    ax1.set_title('Motor Current vs Time')
    ax1.grid(True, alpha=0.3)
    ax1.legend()
    
    for t, label in zip(state_times, state_labels):
        if t <= max(motor_times) if motor_times else 0:
            ax1.axvline(x=t, color='r', linestyle='--', alpha=0.5)
            ax1.text(t, ax1.get_ylim()[1] * 0.9, label, rotation=90, fontsize=8, color='r')
    
    # Plot 2: Motor Power
    ax2 = axes[0, 1]
    if motor_times:
        ax2.plot(motor_times, motor_power, 'g-', linewidth=1.5, marker='s', markersize=2, label='Motor Power')
    else:
        ax2.text(0.5, 0.5, 'No motor data', ha='center', va='center', transform=ax2.transAxes)
    ax2.set_xlabel('Time (s)')
    ax2.set_ylabel('Power (W)')
    ax2.set_title('Motor Power vs Time')
    ax2.grid(True, alpha=0.3)
    ax2.legend()
    
    for t, label in zip(state_times, state_labels):
        if t <= max(motor_times) if motor_times else 0:
            ax2.axvline(x=t, color='r', linestyle='--', alpha=0.5)
    
    # Plot 3: System Current
    ax3 = axes[1, 0]
    if dp100_times:
        ax3.plot(dp100_times, dp100_currents, 'orange', linewidth=1.5, label='System Current (DP100)')
    else:
        ax3.text(0.5, 0.5, 'No DP100 data', ha='center', va='center', transform=ax3.transAxes)
    ax3.set_xlabel('Time (s)')
    ax3.set_ylabel('Current (mA)')
    ax3.set_title('Whole System Current vs Time')
    ax3.grid(True, alpha=0.3)
    ax3.legend()
    
    for t, label in zip(state_times, state_labels):
        if t <= max(dp100_times) if dp100_times else 0:
            ax3.axvline(x=t, color='r', linestyle='--', alpha=0.5)
    
    # Plot 4: System Power
    ax4 = axes[1, 1]
    if dp100_times:
        ax4.plot(dp100_times, dp100_power, 'purple', linewidth=1.5, label='System Power')
    else:
        ax4.text(0.5, 0.5, 'No DP100 data', ha='center', va='center', transform=ax4.transAxes)
    ax4.set_xlabel('Time (s)')
    ax4.set_ylabel('Power (W)')
    ax4.set_title('Whole System Power vs Time')
    ax4.grid(True, alpha=0.3)
    ax4.legend()
    
    for t, label in zip(state_times, state_labels):
        if t <= max(dp100_times) if dp100_times else 0:
            ax4.axvline(x=t, color='r', linestyle='--', alpha=0.5)
    
    plt.tight_layout()
    plt.savefig(filename, dpi=150, bbox_inches='tight')
    print(f"\n📊 Plot saved: {filename}")
    plt.show()
    
    return filename


def main():
    from datetime import timedelta
    
    print("=" * 70)
    print("L2-M12 Current Sense Qualitative Test")
    print("Compare motor current (from serial CURRENT=) with system current (DP100)")
    print("=" * 70)
    print("")
    print("=== TEST PROCEDURE ===")
    print("1. Motor moves to 0° (stop state)")
    print("2. Start continuous current reading (background thread)")
    print("3. Measure STOP current (from continuous reader)")
    print("4. Motor moves 0° → 65° (no-load)")
    print("5. Collect NO-LOAD current for 3 seconds")
    print("6. Motor moves 65° → 0° (apply light brake)")
    print("7. Collect BRAKE current for 3 seconds")
    print("8. Stop motor immediately")
    print("9. Plot current and power comparison (time-aligned)")
    print("")
    print("=== EXPECTED TREND ===")
    print("  Stop:       ~40-80 mA")
    print("  No-load:    ~100-300 mA")
    print("  Braking:    ~300-600 mA")
    print("=" * 70)
    print("")
    print("⚠️  Make sure DP100 data logging is enabled!")
    print(f"   DP100 data directory: {DP100_DATA_DIR}")
    print("")
    print("⚠️  Firmware must support CURRENT=xxx mA printing at 20Hz!")

    script_dir = os.path.dirname(os.path.abspath(__file__))
    data_dir = os.path.join(script_dir, "test_data")
    if not os.path.exists(data_dir):
        os.makedirs(data_dir)

    timestamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    plot_file = os.path.join(data_dir, f"M12_plot_{timestamp}.png")
    report_file = os.path.join(data_dir, f"M12_test_{timestamp}.txt")

    try:
        ser = serial.Serial(APM32_PORT, APM32_BAUD, timeout=0.1)
        time.sleep(2)
        ser.reset_input_buffer()
        print(f"✅ APM32 UART connected ({APM32_PORT})")
    except Exception as e:
        print(f"❌ Cannot open serial port {APM32_PORT}: {e}")
        return

    csv_file = get_latest_dp100_csv()
    if not csv_file:
        print("⚠️  No DP100 CSV found. Data will be incomplete.")
        print("   Press Enter to continue anyway...")
        input()

    report_lines = []
    report_lines.append("=" * 70)
    report_lines.append("L2-M12 Current Sense Qualitative Test Report")
    report_lines.append(f"Test time: {datetime.now().strftime('%Y-%m-%d %H:%M:%S')}")
    report_lines.append("=" * 70)
    report_lines.append("")
    report_lines.append("DP100 CSV: " + (os.path.basename(csv_file) if csv_file else "N/A"))
    report_lines.append("")

    try:
        # 1. Clear fault
        print("\n1. Clearing fault...")
        send_cmd(ser, "FAULT_CLR")
        time.sleep(0.5)

        # 2. Check calibration
        print("\n2. Checking calibration...")
        status = get_status(ser)
        if status and status.get('calib_ok') == 1:
            print(f"   Calibration: OK, angle: {status.get('angle', 0):.2f}°")
        else:
            print("   ⚠️  Calibration not OK, continuing anyway...")

        # 3. Move to 0°
        print(f"\n3. Moving to start position: {START_ANGLE}°...")
        motor_start_abs = time.time()
        print(f"   Motor start absolute time: {datetime.fromtimestamp(motor_start_abs).strftime('%H:%M:%S.%f')[:-3]}")
        send_cmd(ser, f"MOVE {int(START_ANGLE * 100)} 0")
        success, angle = wait_for_angle(ser, START_ANGLE, timeout=15.0)
        if not success:
            print(f"   ⚠️  Could not reach 0°, current angle: {angle:.2f}°")

        # 4. Start continuous current reader
        print("\n4. Starting continuous current reader...")
        reader = SerialCurrentReader(ser)
        reader.start()
        time.sleep(0.5)  # Allow some samples to be collected
        
        # Clear any old samples and record start time
        reader.clear()
        stop_start_time = time.time()
        
        # 5. Measure STOP current (collect for 3 seconds)
        print("\n5. Measuring STOP current (3 seconds)...")
        time.sleep(MOVEMENT_COLLECT_DURATION)
        stop_end_time = time.time()
        stop_samples = reader.get_samples_since(stop_start_time)
        stop_currents = [c for _, c, _ in stop_samples if c is not None]
        if stop_currents:
            stop_avg = sum(stop_currents) / len(stop_currents)
            stop_max = max(stop_currents)
            stop_min = min(stop_currents)
            print(f"   ✅ STOP: {len(stop_samples)} samples, avg={stop_avg:.0f}mA, min={stop_min:.0f}mA, max={stop_max:.0f}mA")
        else:
            stop_avg = 0
            stop_max = 0
            stop_min = 0
            print("   ⚠️  No STOP samples collected")
        
        stop_angle = get_angle(ser)

        # 6. No-load: 0° → 65°
        print(f"\n6. No-load: {START_ANGLE}° → {TARGET_ANGLE}°")
        print("   Press Enter to start...")
        input()

        no_load_start_time = time.time()
        print(f"   No-load start absolute time: {datetime.fromtimestamp(no_load_start_time).strftime('%H:%M:%S.%f')[:-3]}")
        send_cmd(ser, f"MOVE {int(TARGET_ANGLE * 100)} 0")
        
        # Collect during movement (3 seconds)
        time.sleep(MOVEMENT_COLLECT_DURATION)
        no_load_end_time = time.time()
        
        # No-load samples from reader
        no_load_samples = reader.get_samples_since(no_load_start_time)
        no_load_currents = [c for _, c, _ in no_load_samples if c is not None]
        if no_load_currents:
            no_load_avg = sum(no_load_currents) / len(no_load_currents)
            no_load_max = max(no_load_currents)
            print(f"   ✅ NO-LOAD: {len(no_load_samples)} samples, avg={no_load_avg:.0f}mA, max={no_load_max:.0f}mA")
        else:
            no_load_avg = None
            no_load_max = None
            print("   ⚠️  No NO-LOAD samples collected")
        
        time.sleep(0.5)

        # 7. Braking: 65° → 0° (collect 3 seconds, stop immediately)
        print(f"\n7. Braking: {TARGET_ANGLE}° → {START_ANGLE}°")
        print("   🖐️  Apply LIGHT BRAKE to the motor shaft during movement!")
        print(f"   Data will be collected for {MOVEMENT_COLLECT_DURATION:.0f} seconds, then motor stops")
        print("   Press Enter to start and apply brake immediately...")
        input()

        brake_start_time = time.time()
        print(f"   Brake start absolute time: {datetime.fromtimestamp(brake_start_time).strftime('%H:%M:%S.%f')[:-3]}")
        send_cmd(ser, f"MOVE {int(START_ANGLE * 100)} 0")
        
        print("   🖐️  APPLY BRAKE NOW!")
        time.sleep(0.3)
        
        # Collect during braking (3 seconds)
        time.sleep(MOVEMENT_COLLECT_DURATION)
        brake_end_time = time.time()
        
        # Brake samples from reader
        brake_samples = reader.get_samples_since(brake_start_time)
        brake_currents = [c for _, c, _ in brake_samples if c is not None]
        if brake_currents:
            brake_avg = sum(brake_currents) / len(brake_currents)
            brake_max = max(brake_currents)
            print(f"   ✅ BRAKE: {len(brake_samples)} samples, avg={brake_avg:.0f}mA, max={brake_max:.0f}mA")
        else:
            brake_avg = None
            brake_max = None
            print("   ⚠️  No BRAKE samples collected")
        
        # 8. Stop motor immediately
        print("\n   🛑 Stopping motor (brake data collection complete)")
        send_cmd(ser, "STOP")
        time.sleep(0.5)

        # 9. Stop reader
        reader.stop()
        all_samples = reader.get_samples()
        print(f"   Total samples collected: {len(all_samples)}")

        # 10. Read DP100 data
        print("\n8. Reading DP100 data...")
        dp100_abs_times, dp100_voltages, dp100_currents = [], [], []
        if csv_file:
            dp100_abs_times, dp100_voltages, dp100_currents = read_dp100_data(csv_file)
        
        # 11. Organize data for plotting with absolute timestamps
        print("\n9. Generating plots...")
        
        # Motor data with absolute timestamps from continuous reader
        motor_abs_times = []
        motor_currents = []
        motor_angles = []
        
        for ts, c, a in all_samples:
            motor_abs_times.append(ts)
            motor_currents.append(c)
            motor_angles.append(a if a is not None else 0)
        
        motor_data = {
            'abs_times': motor_abs_times,
            'currents': motor_currents,
            'angles': motor_angles
        }
        
        dp100_data = {
            'abs_times': dp100_abs_times,
            'currents': dp100_currents,
            'voltages': dp100_voltages
        }
        
        # State transition times (relative to motor start)
        if motor_start_abs is not None:
            state_times = [
                (0, 'Stop'),
                (no_load_start_time - motor_start_abs if no_load_start_time else 2, 'No-load'),
                (brake_start_time - motor_start_abs if brake_start_time else 6, 'Brake')
            ]
        else:
            state_times = [(0, 'Stop'), (2, 'No-load'), (6, 'Brake')]
        
        state_info = {
            'times': [t for t, _ in state_times],
            'labels': [l for _, l in state_times]
        }
        
        csv_basename = os.path.basename(csv_file) if csv_file else "No_DP100"
        plot_results(motor_data, dp100_data, state_info, plot_file, csv_basename, motor_start_abs)

        # 12. Summary
        print("\n" + "=" * 70)
        print("📊 Test Summary")
        print("=" * 70)
        print(f"   DP100 CSV: {csv_basename if csv_file else 'N/A'}")
        print(f"   Motor start time: {datetime.fromtimestamp(motor_start_abs).strftime('%H:%M:%S')}")
        print(f"   Total samples: {len(all_samples)}")
        print("")
        
        print(f"  Stop:     avg={stop_avg:.0f}mA, max={stop_max:.0f}mA" if stop_avg is not None else "  Stop:     N/A")
        print(f"  No-load:  avg={no_load_avg:.0f}mA, max={no_load_max:.0f}mA" if no_load_avg is not None else "  No-load:  N/A")
        print(f"  Brake:    avg={brake_avg:.0f}mA, max={brake_max:.0f}mA" if brake_avg is not None else "  Brake:    N/A")
        
        print("\n📈 Trend Analysis:")
        all_ok = True
        
        if stop_avg is not None and no_load_avg is not None and brake_avg is not None:
            if stop_avg < no_load_avg < brake_avg:
                print("   ✅ Stop < No-load < Brake (CORRECT)")
                report_lines.append("Trend: Stop < No-load < Brake (PASS)")
            else:
                print(f"   ❌ {stop_avg:.0f} -> {no_load_avg:.0f} -> {brake_avg:.0f} (NOT MONOTONIC)")
                report_lines.append(f"Trend: {stop_avg:.0f} -> {no_load_avg:.0f} -> {brake_avg:.0f} (FAIL)")
                all_ok = False
        else:
            print("   ⚠️  Insufficient data for trend analysis")
            report_lines.append("Trend: Insufficient data (FAIL)")
            all_ok = False

        report_lines.append("")
        report_lines.append("Test Results:")
        report_lines.append("")
        report_lines.append(f"  Stop:     avg={stop_avg:.0f}mA, max={stop_max:.0f}mA" if stop_avg is not None else "  Stop:     N/A")
        report_lines.append(f"  No-load:  avg={no_load_avg:.0f}mA, max={no_load_max:.0f}mA" if no_load_avg is not None else "  No-load:  N/A")
        report_lines.append(f"  Brake:    avg={brake_avg:.0f}mA, max={brake_max:.0f}mA" if brake_avg is not None else "  Brake:    N/A")
        report_lines.append("")
        report_lines.append(f"Total samples: {len(all_samples)}")
        report_lines.append("")
        report_lines.append(f"DP100 CSV used: {csv_basename if csv_file else 'N/A'}")
        report_lines.append(f"Motor start time: {datetime.fromtimestamp(motor_start_abs).strftime('%H:%M:%S')}")
        report_lines.append("")
        report_lines.append("RESULT: " + ("PASS" if all_ok else "FAIL"))

        print("\n" + "=" * 70)
        if all_ok:
            print("🎉 L2-M12 TEST PASSED")
        else:
            print("❌ L2-M12 TEST FAILED")
        print("=" * 70)

    except KeyboardInterrupt:
        print("\n\n⚠️  Test interrupted by user")
    except Exception as e:
        print(f"\n❌ Unexpected error: {e}")
        import traceback
        traceback.print_exc()
    finally:
        ser.close()

    with open(report_file, 'w', encoding='utf-8') as f:
        f.write("\n".join(report_lines))
    print(f"\n📁 Report saved: {report_file}")
    print(f"📁 Plot saved: {plot_file}")
    if csv_file:
        print(f"📁 DP100 CSV used: {os.path.basename(csv_file)}")


if __name__ == "__main__":
    main()