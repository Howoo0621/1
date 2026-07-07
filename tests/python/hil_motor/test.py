import serial
import time

ser = serial.Serial('COM3', 115200, timeout=1)
time.sleep(2)

# 尝试读取 CAN 状态寄存器
print("=== 检查 CAN 状态 ===")
ser.write(b"CAN_STATUS\n")
time.sleep(0.3)
print(ser.read_all().decode())

# 发送 HELP 确认有哪些命令
print("\n=== 可用命令 ===")
ser.write(b"HELP\n")
time.sleep(0.3)
print(ser.read_all().decode())

ser.close()