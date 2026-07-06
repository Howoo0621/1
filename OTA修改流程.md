# OTA 修改流程

本文记录本轮 OTA 调试和代码修改过程，覆盖广播 App OTA、顺序 Bootloader OTA、APM32 枚举 ID 漂移、HIL 脚本防误刷、OpenOCD dump 路径问题，以及后续验证命令。

## 1. 初始现象

最开始跑 App OTA 压测时，脚本表现为某些节点经常失败，早期现象看起来像“第一个节点总是失败”：

```text
=== summary ===
iterations          : 10
ota_failures        : 2
verify_failures     : 2
iteration_failures  : 4
per_node_failures   : {1: 2}
```

后续用自动发现 6 个节点继续跑：

```powershell
python ble_esp32/tools/ota_app_broadcast_stress.py --port COM12 --iterations 10 --nodes auto --start-version 1.0.0
```

结果仍出现第一个节点相关失败：

```text
=== summary ===
iterations          : 10
ota_failures        : 2
verify_failures     : 4
iteration_failures  : 6
per_node_failures   : {1: 2}
```

指定 6 个节点后，出现 OTA 失败和多个节点版本查询缺失：

```powershell
python ble_esp32/tools/ota_app_broadcast_stress.py --port COM12 --iterations 10 --nodes 1,2,3,4,5,6 --start-version 1.0.0
```

典型日志：

```text
VERIFY FAIL: node 2: expected 1.0.9, got missing
VERIFY FAIL: node 3: expected 1.0.9, got missing
VERIFY FAIL: node 4: expected 1.0.9, got missing
VERIFY FAIL: node 5: expected 1.0.9, got missing
VERIFY FAIL: node 6: expected 1.0.9, got missing

=== summary ===
iterations          : 10
ota_failures        : 2
verify_failures     : 5
iteration_failures  : 7
per_node_failures   : {2: 5, 3: 5, 4: 5, 5: 5, 6: 5, 1: 2}
```

同时 ESP32 诊断里可以看到枚举表：

```text
ENUM assigned=6 offer=0 holders:
1=6e105236/411ms
2=6e105267/411ms
3=6e17523d/411ms
4=6e665271/411ms
5=6e6a520c/411ms
6=6e145267/407ms
```

## 2. App OTA 与 Bootloader OTA 策略确认

目标策略确认如下：

- App OTA 使用广播：`OTA,255,<size>,<crc32>`
- Bootloader OTA 使用顺序单节点：`OTABL,<id>,<size>,<crc32>`

原因：

- App 区可以广播更新，目标是 6 个 APM32 一起进入 bootloader 并接收同一个 app image。
- Bootloader 区不能广播乱刷，必须用顺序单节点 OTA，降低风险。

用户提出怀疑：

> 是否因为 ACK 退避不够，老是碰撞？

后续修改围绕广播 OTA ACK leader、GO 重发、枚举恢复和验证等待展开。

## 3. 已完成的广播 App OTA 修复

关键改动：

- ESP32 广播 OTA 保持 `OTA,255`。
- Bootloader OTA 保持 `OTABL,<id>`。
- 广播 START/DATA/END 使用 v2 bootloader ACK leader，避免所有节点同时 ACK 撞车。
- 广播 OTA 的 `GO` 改为可靠发送，多次短间隔重复发送。
- OTA done 日志增强，输出 expected/done/go 状态。
- HIL 脚本在 OTA 前后等待节点 mask 稳定，并循环查询 `APMVER,<id>`，避免过早验证误报。

用户验证结果：

```text
VERIFY OK: nodes [1, 2, 3, 4, 5, 6] all report 1.0.9

=== summary ===
iterations          : 10
ota_failures        : 0
verify_failures     : 0
iteration_failures  : 0
per_node_failures   : {}
```

继续跑 50 轮：

```text
VERIFY OK: nodes [1, 2, 3, 4, 5, 6] all report 1.0.49

=== summary ===
iterations          : 50
ota_failures        : 0
verify_failures     : 0
iteration_failures  : 0
per_node_failures   : {}
```

结论：广播 App OTA 传输链路已经稳定。

## 4. Bootloader OTA 命令

顺序更新 6 个 APM32 bootloader 的命令形式：

```powershell
python motor_control_apm32/tools/ota_flash.py --port COM12 --node 1 --bootloader motor_control_apm32/bootloader/build/dc_motor_bootloader.bin
python motor_control_apm32/tools/ota_flash.py --port COM12 --node 2 --bootloader motor_control_apm32/bootloader/build/dc_motor_bootloader.bin
python motor_control_apm32/tools/ota_flash.py --port COM12 --node 3 --bootloader motor_control_apm32/bootloader/build/dc_motor_bootloader.bin
python motor_control_apm32/tools/ota_flash.py --port COM12 --node 4 --bootloader motor_control_apm32/bootloader/build/dc_motor_bootloader.bin
python motor_control_apm32/tools/ota_flash.py --port COM12 --node 5 --bootloader motor_control_apm32/bootloader/build/dc_motor_bootloader.bin
python motor_control_apm32/tools/ota_flash.py --port COM12 --node 6 --bootloader motor_control_apm32/bootloader/build/dc_motor_bootloader.bin
```

曾出现失败：

```text
TRANSFER FAILED (bootloader ...): master never sent 'C' (XMODEM start)
```

后来修复了 `ota_flash.py`，避免把 JSON 里的 `"DC"` 错识别为 XMODEM 的 `C`。

## 5. OpenOCD Dump 路径问题

运行校准保护脚本：

```powershell
python ble_esp32/tools/ota_app_overwrite_calib_check.py --port COM12 --node 1 --iterations 5
```

曾出现 Windows 路径被 OpenOCD/Tcl 吃掉反斜杠的问题：

```text
Error: couldn't open C:UsersMINISF~1AppDataLocalTemppm32_ota_dump_...efore_app.bin
```

修复方式：

- `dump_flash()` 中使用 `path.resolve().as_posix()`
- 给 dump 路径加双引号

修复后命令变为：

```text
dump_image "C:/Users/MINIS FORUM/AppData/Local/Temp/.../before_app.bin" 0x08004000 0x1bc00
```

之后 dump 可以成功，但遇到校准页 CRC 无效：

```text
calibration page CRC is not valid before test; calibrate first or pass --allow-empty-calib
```

含义：

- 不是 OTA 问题。
- 是测试前校准页没有有效 CRC。
- 可以先校准，或临时使用 `--allow-empty-calib` 放宽该检查。

## 6. APM32 ID 漂移问题

后来发现更深层问题：APM32 每次重启都会重新计算 `wait_tick`，导致 ESP32 枚举表按新的时间排序，`UID -> node id` 会漂移。

现象：

- 脚本 1 和脚本 2 因为只看版本，可能看起来通过。
- 脚本 3 和脚本 4 是单节点 OTA/故障注入，ID 一漂移就可能刷错物理板。

典型漂移：

```text
原始 roster:
1=6e665271/1052ms
2=6e145267/967ms
3=6e105267/907ms
4=6e105236/849ms
5=6e17523d/762ms
6=6e6a520c/733ms

漂移后 roster:
1=6e105267/907ms
2=6e105236/849ms
3=6e145267/812ms
4=6e665271/805ms
5=6e17523d/762ms
6=6e6a520c/733ms
```

脚本检测到：

```text
VERIFY FAIL: node 1: expected uid 6e665271, got 6e105267
```

风险：

- 如果继续执行 `--node 1` OTA，实际刷到的可能是另一个物理 APM32。
- partial write recovery 场景尤其危险，因为目标 app 可能已经半坏。

## 7. 固定 UID Slot 枚举方案

最终采用的策略：

- ESP32 一旦认识过某个 UID，就固定到原 slot/id。
- `holder_uid[id]` 表示这个 ID 绑定的物理 UID。
- 节点短暂离线、app 损坏、bootloader 恢复、`id=0` 回来，都必须回到原 ID。
- `miss[id]` 只影响在线状态，不再导致其他节点前移或压缩 ID。
- 已知 UID 无论报 `id=0`、旧 id、还是错误 id，都使用 `ENUM_ASSIGN` 拉回原 ID。
- 新 UID 只进入空 slot，不覆盖已有 UID。
- `wait_tick` 只用于第一次建立物理顺序；之后不参与重排。

主要修改文件：

- `ble_esp32/main/app/enum_logic.c`
- `ble_esp32/main/app/enum_logic.h`
- `ble_esp32/main/app/enum_manager.c`
- `ble_esp32/main/app/enum_manager.h`

关键语义变化：

- `enum_manager_assigned_count()`：表示已绑定/认识过的 UID 数。
- `enum_manager_present_mask()`：表示当前在线、未 miss 超时的节点。
- DIAG 的 `holders` 继续打印固定 UID 映射，并增加 miss 计数：

```text
holders: 1=6e665271/1052ms/m0 ...
```

含义：

- `assigned=6` 表示 ESP32 认识 6 个固定 UID。
- `present_mask=63` 才表示当前 6 个都在线。
- `/mN` 可用于看某个固定 slot 连续几轮没听到 ACK。

## 8. HIL 脚本防误刷

新增严格身份锁：

- `APMVER,<id>` 回包继续带 `uid`。
- 单节点脚本启动时锁定目标 UID。
- 如果启动时拿不到 UID，立即退出。
- 单节点 OTA 前后都检查 UID。
- 一旦目标 UID 不在指定 node 上，立即停止，避免继续刷错物理板。

主要修改文件：

- `ble_esp32/tools/apm_ota_hil_common.py`
- `ble_esp32/tools/ota_fault_injection.py`
- `ble_esp32/tools/ota_app_overwrite_calib_check.py`

关键 helper：

```python
require_node_identity(...)
```

错误时会停止：

```text
target identity changed; aborting to avoid flashing the wrong board
```

`ota_fault_injection.py` 增强点：

- bad CRC OTA 前后检查 UID。
- clean recovery OTA 前检查 UID，验证时也检查 UID。
- drop DATA / drop ACK 注入前检查 UID。
- drop DATA / drop ACK OTA 前检查 UID。
- partial write 前检查 UID。
- partial write reset 后、recovery OTA 前再次检查 UID。
- verify 阶段如果发现 UID 漂移，直接 `SystemExit`。

`ota_app_overwrite_calib_check.py` 增强点：

- 启动时锁定 UID。
- 每轮 OTA 前检查 UID。
- 每轮 OTA 后检查 UID。
- 发现 UID 缺失或漂移立即退出。

## 9. Host Enum 单测

为固定 slot 行为新增/修改测试：

- 已知 UID 离线超过 miss threshold 后回来，仍回原 ID。
- 一个节点离线时，其余节点不前移、不重排。
- 已知 UID 以 `id=0` 回来且新 `wait_tick` 不同，仍 assign 回原 ID。
- 新 UID 只进入空 slot，不覆盖旧 UID。
- 已知 UID 报错 id，会被拉回原 slot。

主要文件：

```text
tests/host/ble/test_enum_logic.c
```

注意：

- 本机未找到 `make/gcc/clang/cc/cl`，所以 host C 单测没有在本机实际运行。
- ESP-IDF build 已经覆盖 ESP32 侧 C 编译。

## 10. 构建和验证

已执行：

```powershell
python -m py_compile tools/apm_ota_hil_common.py tools/ota_fault_injection.py tools/ota_app_overwrite_calib_check.py tools/ota_app_broadcast_stress.py tools/ota_full_fw_cycle_stress.py
```

结果：通过。

已执行：

```powershell
cmake --build build
```

结果：通过，生成：

```text
ble_esp32/build/BLE_MAIN_CONTROLLER.bin
```

ESP32 build 输出摘要：

```text
Successfully created ESP32-C3 image.
Generated .../ble_esp32/build/BLE_MAIN_CONTROLLER.bin
BLE_MAIN_CONTROLLER.bin binary size 0x92e40 bytes.
Smallest app partition is 0x1e0000 bytes.
```

已执行：

```powershell
git diff --check
```

结果：通过。

## 11. 需要重烧什么

这次固定 UID slot 的修复点主要在 ESP32 端。

需要：

- 重新烧录 ESP32。

通常不需要：

- 不需要因为这次枚举修复重刷 APM32 bootloader。
- 不需要因为这次枚举修复重刷 APM32 app。

例外：

- 如果某个 APM32 app 已经在 partial write 或故障注入中损坏，需要在新 ESP32 固定 UID 后，再按正确 node 做单节点 OTA 恢复。

## 12. 推荐验证流程

### 12.1 烧录 ESP32 后确认 UID 映射

在串口助手或脚本中查询：

```text
APMVER,1
APMVER,2
APMVER,3
APMVER,4
APMVER,5
APMVER,6
```

确认每个回包有：

```json
{"motor":"DC", "status":"apm_version_query", "target":1, "present_mask":63, "uid":"6e665271", "ok":true}
```

记录 `node -> uid`。

### 12.2 广播 App OTA 压测

```powershell
python ble_esp32/tools/ota_app_broadcast_stress.py --port COM12 --iterations 50 --nodes 1,2,3,4,5,6 --start-version 1.0.0
```

通过标准：

```text
ota_failures        : 0
verify_failures     : 0
iteration_failures  : 0
per_node_failures   : {}
```

并且最终：

```text
present_mask=63
```

### 12.3 App overwrite/calib 检查

如果已有有效校准页：

```powershell
python ble_esp32/tools/ota_app_overwrite_calib_check.py --port COM12 --node 1 --iterations 5
```

如果校准页 CRC 暂时无效，只想先验证 OTA 覆盖行为：

```powershell
python ble_esp32/tools/ota_app_overwrite_calib_check.py --port COM12 --node 1 --iterations 5 --allow-empty-calib
```

通过标准：

```text
failures: 0
```

并且脚本不会打印 identity changed。

### 12.4 OTA fault injection

```powershell
python ble_esp32/tools/ota_fault_injection.py --port COM12 --node 1
```

该脚本会覆盖：

- bad END CRC
- clean recovery OTA
- drop DATA
- drop ACK
- partial app write
- reset 后 recovery OTA

现在脚本会在每个危险 OTA 前检查目标 UID，防止误刷。

## 13. 当前最新问题：OpenOCD 无法连接目标

最新运行：

```powershell
python ble_esp32/tools/ota_app_overwrite_calib_check.py --port COM12 --node 1 --iterations 5
```

前半段正常：

```text
{"motor":"DC", "status":"apm_version_query", "target":1, "present_mask":63, "uid":"6e665271", "ok":true}
{"motor":"DC", "id":1, "status":"apm_version", "fw":"1.0.203", "major":1, "minor":0, "patch":203, "with_bootloader":1, "test_build":1}
locked node 1 identity uid=6e665271
```

说明：

- ESP32 固定 UID 映射生效。
- node 1 当前是 UID `6e665271`。
- APM32 app 能响应版本 `1.0.203`。

失败点在 OpenOCD 连接：

```text
Info : STLINK V2J46S7 (API v2) VID:PID 0483:3748
Info : Target voltage: 3.305630
Error: init mode failed (unable to connect to the target)
```

这不是 ESP32 枚举或 OTA 脚本身份检查失败，而是 ST-LINK/SWD 没连上目标 APM32。

优先检查：

- ST-LINK 是否接到要 dump 的那块 APM32。
- SWDIO/SWCLK/GND/3V3 是否稳定。
- 目标板是否正在复位或低功耗。
- NRST 是否接线异常。
- 是否有另一个 OpenOCD/GDB 会话占用 ST-LINK。
- 如果多个 APM32 共用电源/总线，确认 SWD 线只连目标板。
- 可尝试重新插拔 ST-LINK 和目标板电源。

可单独测试 OpenOCD：

```powershell
C:\Espressif\tools\openocd-esp32\v0.12.0-esp32-20260304\openocd-esp32\bin\openocd.EXE -f motor_control_apm32/openocd/apm32f103cb.cfg -c "reset_config none" -c "adapter speed 480" -c "init" -c "halt" -c "shutdown"
```

如果仍然：

```text
unable to connect to the target
```

优先处理硬件/SWD 连接。

## 14. 常用命令汇总

### 广播 App OTA 压测

```powershell
python ble_esp32/tools/ota_app_broadcast_stress.py --port COM12 --iterations 50 --nodes 1,2,3,4,5,6 --start-version 1.0.0
```

### Full firmware cycle stress

```powershell
python ble_esp32/tools/ota_full_fw_cycle_stress.py --port COM12 --iterations 10 --nodes 1,2,3,4,5,6 --start-version 1.0.0
```

### 单节点 app overwrite + calib check

```powershell
python ble_esp32/tools/ota_app_overwrite_calib_check.py --port COM12 --node 1 --iterations 5
```

临时允许空校准页：

```powershell
python ble_esp32/tools/ota_app_overwrite_calib_check.py --port COM12 --node 1 --iterations 5 --allow-empty-calib
```

### OTA fault injection

```powershell
python ble_esp32/tools/ota_fault_injection.py --port COM12 --node 1
```

### 顺序更新 bootloader

```powershell
python motor_control_apm32/tools/ota_flash.py --port COM12 --node 1 --bootloader motor_control_apm32/bootloader/build/dc_motor_bootloader.bin
python motor_control_apm32/tools/ota_flash.py --port COM12 --node 2 --bootloader motor_control_apm32/bootloader/build/dc_motor_bootloader.bin
python motor_control_apm32/tools/ota_flash.py --port COM12 --node 3 --bootloader motor_control_apm32/bootloader/build/dc_motor_bootloader.bin
python motor_control_apm32/tools/ota_flash.py --port COM12 --node 4 --bootloader motor_control_apm32/bootloader/build/dc_motor_bootloader.bin
python motor_control_apm32/tools/ota_flash.py --port COM12 --node 5 --bootloader motor_control_apm32/bootloader/build/dc_motor_bootloader.bin
python motor_control_apm32/tools/ota_flash.py --port COM12 --node 6 --bootloader motor_control_apm32/bootloader/build/dc_motor_bootloader.bin
```

## 15. 当前结论

- 广播 App OTA 传输问题已修复，并通过 10 轮和 50 轮硬件压测。
- ID 漂移根因已定位为 ESP32 枚举 roster 会按新 `wait_tick` 重排。
- 已改为固定 `UID -> node id` slot。
- 单节点 HIL 脚本已加身份锁，后续不应继续误刷物理板。
- 当前最新失败点是 OpenOCD/SWD 连接不上目标 APM32，不是 OTA 传输或 UID 固定逻辑问题。

## 16. Fault Injection 自动复位改为 SWD/OpenOCD

本轮确认：`ota_fault_injection.py` 的 partial write 场景需要模拟“传输中断后目标重启”，但测试时 ESP32 串口正被 OTA/XMODEM 链路占用，不应再新增 ESP32 串口 reset 命令。

实现选择：

- 复位控制走连接到目标 APM32 的 SWD/OpenOCD。
- 串口仍只负责 OTA 数据链路。
- `--reset-mode` 默认值从 `manual` 改为 `openocd`。
- 保留 `manual` 和 `none` 作为 fallback。
- 如果 OpenOCD 找不到、无法执行或 SWD reset 失败，脚本立即停止，不继续 recovery OTA。
- OpenOCD reset 后脚本会通过 `APMVER,<node>` 查询 ESP32 固定 roster 中的 UID，确认目标身份恢复后再做 recovery OTA。

推荐命令：

```powershell
python ble_esp32/tools/ota_fault_injection.py --port COM12 --node 1 --reset-mode openocd
```

如果需要指定 OpenOCD：

```powershell
python ble_esp32/tools/ota_fault_injection.py --port COM12 --node 1 --reset-mode openocd --openocd C:\path\to\openocd.exe
```

也可以用环境变量：

```powershell
$env:OPENOCD="C:\path\to\openocd.exe"
python ble_esp32/tools/ota_fault_injection.py --port COM12 --node 1
```

通过标准：

- partial write 后无需人工按键或拔线。
- SWD reset 成功。
- recovery OTA 成功。
- 最终 summary 为 `failures: 0`。

如果 OpenOCD 仍报：

```text
unable to connect to the target
```

优先检查目标 APM32 的 SWDIO/SWCLK/GND/3V3、ST-LINK 占用、目标供电和接线，而不是修改 OTA 逻辑。

## 17. ESP32 单节点 CALIB 测试串口命令

本轮新增 ESP32 gateway 测试命令：

```text
CALIB,<id>
```

用途：

- 通过 ESP32 串口向指定 APM32 节点发送单节点 `CAN_CMD_CONFIG + CAN_CONFIG_CMD_CALIBRATE`。
- `<id>` 范围为 `1..6`。
- 只发送指定节点的 CALIB 标定信号，不启动全总线 `CALIB` 广播流程。
- 原有 `CALIB` 不带参数时仍保持全总线广播标定。

示例：

```text
CALIB,1
```

ESP32 会返回：

```json
{"motor":"DC", "status":"calibration_single_sent", "id":1, "ok":true}
```

后续 APM32 的 `calibration_limit` / `calibrated` / `calibration_failed` 事件仍按现有 CAN 事件上报路径输出。
