"""
CAN frame monitor via ESP32 UART
Reads CAN frames from ESP32 serial output and detects fault frames
"""

import serial
import re
import time
import json
from datetime import datetime


class CANMonitor:
    def __init__(self, port="COM8", baud=115200):
        self.port = port
        self.baud = baud
        self.ser = None
        self.running = False
        self.fault_frames = []
        self.all_frames = []
        self._last_line = ""

    def start(self):
        """Start monitoring CAN bus"""
        try:
            self.ser = serial.Serial(self.port, self.baud, timeout=0.1)
            time.sleep(2)
            self.ser.reset_input_buffer()
            self.running = True
            print(f"   ✅ CAN monitor started on {self.port}")
            return True
        except Exception as e:
            print(f"   ❌ CAN monitor failed: {e}")
            return False

    def stop(self):
        """Stop monitoring"""
        self.running = False
        if self.ser and self.ser.is_open:
            self.ser.close()
        print("   CAN monitor stopped")

    def read_frame(self, timeout=0.5):
        """Read one CAN frame from ESP32 serial output"""
        start = time.time()
        while time.time() - start < timeout:
            if self.ser and self.ser.in_waiting:
                line = self.ser.readline().decode(errors='replace').strip()
                if not line:
                    continue
                
                self._last_line = line
                self.all_frames.append(line)
                
                # Detect fault frame from JSON status
                # Format: {"motor":"DC", "id":1, "status":"error", "height":0}
                if '"status":"error"' in line:
                    # Extract ID if present
                    id_match = re.search(r'"id":(\d+)', line)
                    node_id = int(id_match.group(1)) if id_match else None
                    
                    frame = {
                        'is_fault': True,
                        'node_id': node_id,
                        'raw_line': line,
                        'timestamp': datetime.now()
                    }
                    self.fault_frames.append(frame)
                    print(f"\n   📡 CAN FAULT FRAME detected: ID=0x{node_id:03X if node_id else '???'}, data={line[:80]}...")
                    return frame
                
                # Detect normal frames (for debugging)
                if '"status":"running"' in line or '"status":"arrived"' in line:
                    id_match = re.search(r'"id":(\d+)', line)
                    node_id = int(id_match.group(1)) if id_match else None
                    return {
                        'is_fault': False,
                        'node_id': node_id,
                        'raw_line': line,
                        'timestamp': datetime.now()
                    }
            
            time.sleep(0.01)
        
        return None

    def read_frames(self, duration=10.0):
        """Read all frames for a duration"""
        frames = []
        start = time.time()
        while time.time() - start < timeout:
            if self.ser and self.ser.in_waiting:
                line = self.ser.readline().decode(errors='replace').strip()
                if not line:
                    continue
            
            print(f"   [ESP32] {line}")
            frame = self.read_frame(timeout=0.1)
            if frame:
                frames.append(frame)
                if frame.get('is_fault'):
                    print(f"      CAN Fault: ID=0x{frame.get('node_id', 0):03X}")
            else:
                time.sleep(0.01)
        return frames

    def get_fault_frames(self):
        """Return all detected fault frames"""
        return self.fault_frames.copy()

    def clear(self):
        """Clear fault frames"""
        self.fault_frames = []
        self.all_frames = []

    def has_fault(self):
        """Check if any fault frame was detected"""
        return len(self.fault_frames) > 0

    def get_fault_count(self):
        """Get number of fault frames detected"""
        return len(self.fault_frames)


def is_fault_frame(frame):
    """Check if a CAN frame is a fault frame"""
    if not frame:
        return False
    return frame.get('is_fault', False)