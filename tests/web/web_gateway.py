# -*- coding: utf-8 -*-
# 2026/04/15: 第二版本，增加了硬件级安全配置功能（相邻限幅和启动延时）。
# 2024: 增加模拟模式和更好的错误处理
import serial
import serial.tools.list_ports
import json
import math
import time
import threading
import asyncio
import websockets
import sys
import os

# 强制禁用输出缓冲，实现实时日志输出
os.environ['PYTHONUNBUFFERED'] = '1'

BAUDRATE = 115200
ANGLE_MAX_DEG = 75.0
HEIGHT_MAX = 254

def format_height_display(height):
    """高度值 0~254 映射为 0~100% 显示，括号内为具体高度值。"""
    h = int(round(float(height)))
    if h < 0:
        return "--"
    pct = h / HEIGHT_MAX * 100.0
    return f"{pct:.1f}% ({h})"

def height_from_angle(angle_deg):
    """与固件 height_map.c 一致：机械角度 0~75° → 高度值 0~254。"""
    angle_deg = max(0.0, min(ANGLE_MAX_DEG, float(angle_deg)))
    sin_max = math.sin(math.radians(ANGLE_MAX_DEG))
    if sin_max <= 0:
        return 0
    ratio = math.sin(math.radians(angle_deg)) / sin_max
    return int(round(HEIGHT_MAX * max(0.0, min(1.0, ratio))))

def normalize_report_payload(payload):
    """将旧版 pos/angle 字段统一为 height，便于网页只处理高度值。"""
    if not isinstance(payload, dict):
        return payload
    out = dict(payload)
    if 'height' in out:
        try:
            out['height'] = int(round(float(out['height'])))
        except (TypeError, ValueError):
            pass
        out.pop('pos', None)
        out.pop('angle', None)
        return out
    legacy = None
    if 'pos' in out:
        legacy = out.pop('pos')
    elif 'angle' in out:
        legacy = out.pop('angle')
    if legacy is not None:
        try:
            v = float(legacy)
            out['height'] = height_from_angle(v) if v <= 90.0 else int(round(v))
        except (TypeError, ValueError):
            pass
    if 'target' in out and isinstance(out.get('target'), (int, float)):
        try:
            t = float(out['target'])
            if t <= 90.0:
                out['target_height'] = height_from_angle(t)
                del out['target']
        except (TypeError, ValueError):
            pass
    return out

class WebGatewayController:
    def __init__(self, port=None, baudrate=BAUDRATE, simulation_mode=False):
        self.simulation_mode = simulation_mode
        self.ser = None
        
        if not simulation_mode:
            try:
                self.ser = serial.Serial(port, baudrate, timeout=0.1)
                print(f"[OK] 串口 {port} 连接成功，波特率: {baudrate}", flush=True)
                time.sleep(2)
                self.ser.reset_input_buffer()
            except Exception as e:
                print(f"[ERROR] 串口打开失败: {e}", flush=True)
                print("[INFO] 切换到模拟模式...", flush=True)
                self.simulation_mode = True
        
        if self.simulation_mode:
            print("[INFO] 运行在模拟模式（无硬件连接）", flush=True)
        
        self.calibration_results = {}
        
        # 存储所有连接的 WebSocket 客户端网页
        self.clients = set()
        
        # 开启独立线程，专门负责死循环读取串口下发的数据
        if not self.simulation_mode:
            self.rx_thread = threading.Thread(target=self._serial_receive_loop, daemon=True)
            self.rx_thread.start()
        else:
            # 模拟模式：启动模拟数据线程
            self.rx_thread = threading.Thread(target=self._simulation_loop, daemon=True)
            self.rx_thread.start()

    def _serial_receive_loop(self):
        """持续读取串口，并将下位机上报的 JSON 状态推送到所有打开的 Web 页面"""
        while True:
            try:
                if self.ser and self.ser.in_waiting:
                    line = self.ser.readline().decode('utf-8', errors='ignore').strip()
                    if line.startswith('{') and line.endswith('}'):
                        try:
                            payload = json.loads(line)
                            payload = normalize_report_payload(payload)
                            line = json.dumps(payload, ensure_ascii=False)
                            status = payload.get("status")
                            motor_id = payload.get("id")
                            if status in ("calibrated", "calibration_failed") and motor_id is not None:
                                self.calibration_results[int(motor_id)] = status
                        except Exception:
                            pass

                        # 转换 set 为 list 防止在迭代时网页刚好断开引发集合改变的 RuntimeError
                        for client in list(self.clients):
                            # 将发送任务安全地抛给主协程的事件循环
                            asyncio.run_coroutine_threadsafe(client.send(line), client.loop)
                        # 只记录重要事件，避免心跳刷屏
                        _log_events = ('"status":"arrived"', '"status":"calibrated"',
                                       '"status":"error"', '"status":"stalled"',
                                       '"status":"calibration_complete"', '"status":"calibration_timeout"',
                                       '"status":"sensor_error"', '"status":"sensor_recovered"',
                                       '"status":"queue_skip"')
                        if any(ev in line for ev in _log_events):
                            print(f"[UART→WEB] {line[:100]}{'...' if len(line) > 100 else ''}", flush=True)
            except Exception:
                pass
            time.sleep(0.01)
    
    def _simulation_loop(self):
        """模拟模式：定期发送模拟数据"""
        motor_heights = [127, 127, 127, 127, 127, 127]
        while True:
            try:
                for i in range(1, 7):
                    data = {
                        "motor": "DC",
                        "id": i,
                        "height": motor_heights[i-1],
                        "status": "standby"
                    }
                    msg = json.dumps(data, ensure_ascii=False)
                    for client in list(self.clients):
                        asyncio.run_coroutine_threadsafe(client.send(msg), client.loop)
                time.sleep(1)
            except Exception:
                pass

    async def handle_ws_client(self, websocket):
        """处理来自 Web 页面按钮点击发来的指令"""
        self.clients.add(websocket)
        websocket.loop = asyncio.get_running_loop()
        client_count = len(self.clients)
        print(f"[INFO] 网页前端已连接 (当前连接数: {client_count})", flush=True)
        
        try:
            async for message in websocket:
                data = json.loads(message)
                action = data.get("action")
                
                # 1. 处理全局急停和全组查询
                if action == "estop":
                    print("[CMD] 🛑 收到网页急停指令", flush=True)
                    if not self.simulation_mode and self.ser:
                        self.ser.write('{"action":"estop"}\n'.encode('utf-8'))
                        print("[UART] 已发送急停命令到串口", flush=True)
                    else:
                        print("[SIM] 模拟急停命令", flush=True)
                        
                elif action == "query":
                    print("[CMD] 🔄 收到查询指令", flush=True)
                    if not self.simulation_mode and self.ser:
                        self.ser.write('{"action":"query"}\n'.encode('utf-8'))
                        print("[UART] 已发送查询命令到串口", flush=True)
                    else:
                        print("[SIM] 模拟查询命令", flush=True)
                        
                elif action == "calibrate":
                    print("[CMD] 🎯 收到标定指令", flush=True)
                    self.calibration_results.clear()
                    if not self.simulation_mode and self.ser:
                        await websocket.send(json.dumps({"motor": "DC", "status": "calibration_started", "msg": "Calibration command sent"}, ensure_ascii=False))
                        self.ser.write('{"action":"calibrate"}\n'.encode('utf-8'))
                        print("[UART] 已发送标定命令到串口", flush=True)
                    else:
                        print("[SIM] 模拟标定命令", flush=True)
                        await websocket.send(json.dumps({"motor": "DC", "status": "calibration_started"}, ensure_ascii=False))
                        for motor_id in range(1, 7):
                            await asyncio.sleep(0.2)
                            self.calibration_results[motor_id] = "calibrated"
                            await websocket.send(json.dumps({
                                "motor": "DC",
                                "id": motor_id,
                                "status": "calibrated",
                                "height": 127
                            }, ensure_ascii=False))
                
                elif action == "calibration_status":
                    await websocket.send(json.dumps({
                        "motor": "DC",
                        "status": "calibration_status",
                        "results": self.calibration_results
                    }, ensure_ascii=False))

                # 2. 处理 ROM 参数配置指令
                elif action == "config":
                    max_diff = data.get("max_diff", 20.0)
                    delay_ms = data.get("delay_ms", 500)
                    min_pwm_percent = data.get("min_pwm_percent", 45.0)
                    timeout_s = data.get("timeout_s", 6)
                    report_s = data.get("report_s", 1)
                    start_delay_ms = data.get("start_delay_ms", 1500)

                    print(f"[CMD] ⚙️ 配置: 高度限幅={max_diff}, 延时={delay_ms}ms, PWM={min_pwm_percent}%, 启动间隔={start_delay_ms}ms", flush=True)

                    if not self.simulation_mode and self.ser:
                        raw_min_pwm = int(min_pwm_percent * 100)
                        raw_min_pwm = max(0, min(raw_min_pwm, 10000))
                        # 当前固件 CFG 需要 6 个字段：相邻限幅,延时,最小PWM,超时,上报,启动间隔
                        cfg_str = f"CFG,{max_diff},{delay_ms},{raw_min_pwm},{timeout_s},{report_s},{start_delay_ms}\n"
                        self.ser.write(cfg_str.encode('utf-8'))
                        print(f"[UART] 已发送配置到串口: {cfg_str.strip()}", flush=True)
                    else:
                        print("[SIM] 模拟配置命令", flush=True)
                        # 发送模拟的配置响应
                        await websocket.send(json.dumps({
                            "status": "config_updated",
                            "max_diff": max_diff,
                            "delay": delay_ms,
                            "min_pwm": int(min_pwm_percent * 100),
                            "timeout": timeout_s,
                            "report_rate": report_s,
                            "motor_start_delay": start_delay_ms
                        }))
                
                # 3. 处理运动控制
                elif action == "move":
                    ts = data.get("ts")
                    raw_heights = data.get("heights")
                    if raw_heights is None and data.get("angles") is not None:
                        raw_heights = [
                            height_from_angle(v) if v != -1 else -1
                            for v in data["angles"]
                        ]
                    heights = raw_heights
                    dyn_limit = data.get("dynamic_limit")
                    
                    heights_display = [format_height_display(h) if h != -1 else "忽略" for h in (heights or [])]
                    print(f"[CMD] 🚀 运动指令: {heights_display}", flush=True)
                    
                    if not self.simulation_mode and self.ser:
                        if dyn_limit is not None and str(dyn_limit).strip() != "":
                            cmd_str = f"{ts},{heights[0]},{heights[1]},{heights[2]},{heights[3]},{heights[4]},{heights[5]},{dyn_limit}\n"
                        else:
                            cmd_str = f"{ts},{heights[0]},{heights[1]},{heights[2]},{heights[3]},{heights[4]},{heights[5]}\n"
                        self.ser.write(cmd_str.encode('utf-8'))
                        print(f"[UART] 已发送运动命令到串口", flush=True)
                    else:
                        print("[SIM] 模拟运动命令", flush=True)
                        for i, h in enumerate(heights):
                            if h != -1:
                                await websocket.send(json.dumps({
                                    "motor": "DC",
                                    "id": i + 1,
                                    "height": int(h),
                                    "status": "arrived"
                                }))
                    
        except websockets.exceptions.ConnectionClosed:
            pass
        except Exception as e:
            print(f"[ERROR] WebSocket error: {e}", flush=True)
        finally:
            self.clients.discard(websocket)
            client_count = len(self.clients)
            print(f"[INFO] 网页前端已断开 (剩余连接数: {client_count})", flush=True)

def list_available_ports():
    """列出所有可用的串口"""
    ports = serial.tools.list_ports.comports()
    if ports:
        print("\n[INFO] 可用的串口:", flush=True)
        for i, port in enumerate(ports, 1):
            print(f"  {i}. {port.device} - {port.description}", flush=True)
        return [p.device for p in ports]
    else:
        print("\n[WARN] 未找到可用的串口", flush=True)
        return []

async def main():
    print("=" * 60, flush=True)
    print("DC Motor Web Gateway Server", flush=True)
    print("=" * 60, flush=True)
    
    # 列出可用串口
    available_ports = list_available_ports()
    
    # 选择串口或模拟模式
    ctrl = None
    if available_ports:
        print(f"\n[INFO] 默认使用: {available_ports[0]}", flush=True)
        print("[INFO] 如需更改，请修改代码中的 port 参数", flush=True)
        try:
            ctrl = WebGatewayController(port=available_ports[0], simulation_mode=False)
        except Exception as e:
            print(f"[ERROR] 初始化失败: {e}", flush=True)
            print("[INFO] 切换到模拟模式", flush=True)
            ctrl = WebGatewayController(simulation_mode=True)
    else:
        print("\n[INFO] 未找到硬件，使用模拟模式", flush=True)
        ctrl = WebGatewayController(simulation_mode=True)
    
    if not ctrl:
        print("[ERROR] 无法启动控制器", flush=True)
        return

    print("\n" + "=" * 60, flush=True)
    print("[OK] 正在启动 WebSocket 服务器 (ws://localhost:8765)", flush=True)
    print("[INFO] 现在可以打开 index.html 网页了", flush=True)
    print("[INFO] 按 Ctrl+C 退出", flush=True)
    print("=" * 60 + "\n", flush=True)
    
    # 使用新版 websockets 推荐的上下文管理器启动服务
    try:
        async with websockets.serve(ctrl.handle_ws_client, "localhost", 8765):
            # 挂起主协程，让服务器永远运行
            await asyncio.Future()
    except Exception as e:
        print(f"\n[ERROR] 服务器错误: {e}", flush=True)

if __name__ == "__main__":
    # 设置控制台编码为UTF-8（Windows）
    if sys.platform == 'win32':
        try:
            import codecs
            sys.stdout = codecs.getwriter('utf-8')(sys.stdout.buffer, 'strict')
            sys.stderr = codecs.getwriter('utf-8')(sys.stderr.buffer, 'strict')
        except:
            pass
    
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        print("\n\n[INFO] 网关程序已安全退出", flush=True)
