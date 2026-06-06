#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
BLE透传测试工具
用于测试ESP32-S3与iOS设备的BLE通信

依赖安装：
    pip install bleak

使用方法：
    python ble_test.py
"""

import asyncio
import sys
from bleak import BleakClient, BleakScanner

# Nordic UART Service UUIDs
UART_SERVICE_UUID = "0000FFE0-0000-1000-8000-00805F9B34FB"
UART_TX_CHAR_UUID = "0000FFE1-0000-1000-8000-00805F9B34FB"  # 设备->手机
UART_RX_CHAR_UUID = "0000FFE2-0000-1000-8000-00805F9B34FB"  # 手机->设备

class BLEMotorController:
    def __init__(self):
        self.client = None
        self.device_address = None
        
    async def scan_devices(self, timeout=10):
        """扫描附近的BLE设备"""
        print(f"🔍 扫描BLE设备中... (超时{timeout}秒)")
        devices = await BleakScanner.discover(timeout=timeout)
        
        motor_devices = []
        for i, device in enumerate(devices):
            if device.name and "VeryFun" in device.name:
                motor_devices.append(device)
                print(f"  [{len(motor_devices)}] {device.name} ({device.address})")
        
        if not motor_devices:
            print("❌ 未找到VeryFun设备")
            return None
        
        return motor_devices
    
    async def connect(self, address):
        """连接到指定的BLE设备"""
        print(f"📡 正在连接到 {address}...")
        self.client = BleakClient(address)
        await self.client.connect()
        print(f"✅ 已连接到设备")
        
        # 订阅通知
        await self.client.start_notify(UART_TX_CHAR_UUID, self.notification_handler)
        print(f"✅ 已订阅通知")
        
    def notification_handler(self, sender, data):
        """处理从设备接收的数据"""
        try:
            message = data.decode('utf-8')
            print(f"📥 [设备] {message.strip()}")
        except:
            print(f"📥 [设备] {data.hex()}")
    
    async def send_command(self, command):
        """发送命令到设备"""
        if not self.client or not self.client.is_connected:
            print("❌ 设备未连接")
            return False
        
        try:
            data = (command + "\n").encode('utf-8')
            await self.client.write_gatt_char(UART_RX_CHAR_UUID, data, response=False)
            print(f"📤 [发送] {command}")
            return True
        except Exception as e:
            print(f"❌ 发送失败: {e}")
            return False
    
    async def disconnect(self):
        """断开连接"""
        if self.client and self.client.is_connected:
            await self.client.disconnect()
            print("🔌 已断开连接")

async def interactive_mode(controller):
    """交互模式"""
    print("\n" + "="*60)
    print("BLE透传测试工具 - 交互模式")
    print("="*60)
    print("命令示例（运动值为高度 0~254，-1=忽略；并非角度）：")
    print("  1. 查询状态: {\"action\":\"query\"}")
    print("  2. 自动标定: {\"action\":\"calibrate\"}")
    print("  3. 急停:     {\"action\":\"estop\"}")
    print("  4. 运动:     1234567890,225,225,225,225,225,225")
    print("  5. 配置:     CFG,相邻限幅,延时ms,最小PWM,超时s,上报s,启动间隔ms")
    print("              例: CFG,20.0,500,4500,6,1,1500")
    print("  6. 退出:     quit")
    print("="*60 + "\n")
    
    while True:
        try:
            command = input(">>> ")
            if command.lower() in ['quit', 'exit', 'q']:
                break
            
            if command.strip():
                await controller.send_command(command)
                await asyncio.sleep(0.1)  # 等待响应
        except KeyboardInterrupt:
            break
        except Exception as e:
            print(f"错误: {e}")

async def auto_test(controller):
    """自动测试模式"""
    print("\n" + "="*60)
    print("自动测试序列")
    print("="*60 + "\n")
    
    tests = [
        ("查询状态", '{"action":"query"}'),
        ("配置参数", "CFG,20.0,500,4500,6,1,1500"),
        ("运动到高度225 (约88%)", f"{int(asyncio.get_event_loop().time() * 1000)},225,225,225,225,225,225"),
        ("等待3秒", None),
        ("运动到高度240 (约94%)", f"{int(asyncio.get_event_loop().time() * 1000)},240,240,240,240,240,240"),
        ("等待3秒", None),
        ("急停", '{"action":"estop"}'),
    ]
    
    for name, command in tests:
        print(f"\n🧪 测试: {name}")
        if command:
            await controller.send_command(command)
            await asyncio.sleep(2)
        else:
            await asyncio.sleep(3)
    
    print("\n✅ 自动测试完成")

async def main():
    controller = BLEMotorController()
    
    try:
        # 扫描设备
        devices = await controller.scan_devices()
        if not devices:
            return
        
        # 选择设备
        if len(devices) == 1:
            selected = devices[0]
        else:
            choice = input(f"\n请选择设备 [1-{len(devices)}]: ")
            try:
                selected = devices[int(choice) - 1]
            except:
                print("❌ 无效选择")
                return
        
        # 连接设备
        await controller.connect(selected.address)
        
        # 选择模式
        print("\n请选择测试模式：")
        print("  1. 交互模式（手动输入命令）")
        print("  2. 自动测试模式")
        mode = input("选择 [1/2]: ")
        
        if mode == "2":
            await auto_test(controller)
        else:
            await interactive_mode(controller)
        
    except Exception as e:
        print(f"❌ 错误: {e}")
    finally:
        await controller.disconnect()

if __name__ == "__main__":
    print("="*60)
    print("DC电机BLE透传测试工具")
    print("="*60)
    
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        print("\n\n👋 测试结束")
