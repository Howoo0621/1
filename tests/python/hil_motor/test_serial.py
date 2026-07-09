import serial
import time

PORT = "COM4"
BAUD = 115200

ser = serial.Serial(PORT, BAUD, timeout=1)
time.sleep(2)
ser.reset_input_buffer()

print("发送 STATUS 命令...")
ser.write(b"STATUS\n")
time.sleep(0.5)

print("读取回复:")
while ser.in_waiting:
    line = ser.readline().decode(errors='replace').strip()
    print(f"  {line}")

ser.close()