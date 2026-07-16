# DC Motor Control System - Host Reporting Protocol

## Overview

This system reports system status, motor operating information, error alarms, and other data to the host in real time over a **dual UART + BLE channel**. All messages use the **JSON format** for easy parsing and handling on the host.

---

## 1. Periodic Status Reporting

### Trigger
Reported automatically every `report_s` seconds (default 1 second, configurable via the CFG command).

### Message Format
```json
{"motor":"DC", "id":1, "status":"running", "pos":123.45}
```

### Field Descriptions
| Field | Type | Description |
|-------|------|-------------|
| motor | string | Fixed value "DC", indicating a DC motor |
| id | int | Motor ID (1-6) |
| status | string | Current status: `running`/`arrived`/`stalled`/`standby` |
| pos | float | Current angular position (degrees) |

### Status Value Descriptions
- `standby`: standby state, motor not driven
- `running`: running state, moving toward the target angle
- `arrived`: arrived state, reached the target position
- `stalled`: stalled state, protection mechanism triggered

### Examples
```json
{"motor":"DC", "id":1, "status":"running", "pos":215.30}
{"motor":"DC", "id":1, "status":"arrived", "pos":220.00}
```

---

## 2. Motor Control Status Notifications

### 2.1 Arrival Notification

#### Trigger Conditions
- Angle error ≤ 1.5°
- Angle rate of change < 0.1°/cycle
- Velocity near zero

#### Message Format
```json
{"motor":"DC", "id":1, "status":"arrived", "pos":220.50}
```

#### Example
```json
{"motor":"DC", "id":1, "status":"arrived", "pos":220.50}
```

---

### 2.2 Stall Protection Triggered

#### Trigger Conditions
- Angle change < 0.2°/cycle, sustained for 200 control cycles (2 seconds)
- Or in the startup phase: angle change < 0.1°/cycle, sustained for 300 control cycles (3 seconds)

#### Message Format
```json
{"motor":"DC", "id":1, "status":"stalled", "pos":215.30, "target":220.00, "pwm":5000, "count":205, "msg":"Motor stalled! Protection triggered."}
```

#### Field Descriptions
| Field | Type | Description |
|-------|------|-------------|
| pos | float | Actual position at the time of the stall |
| target | float | Target position |
| pwm | int | PWM output value at the time of the stall |
| count | int | Stall detection count (how many consecutive cycles) |
| msg | string | Error description |

#### Example
```json
{"motor":"DC", "id":1, "status":"stalled", "pos":215.30, "target":220.00, "pwm":5000, "count":205, "msg":"Motor stalled! Protection triggered."}
```

---

### 2.3 Timeout Protection Triggered

#### Trigger Condition
Motion time exceeds `timeout_s` seconds (default 6 seconds, configurable via the CFG command).

#### Message Format
```json
{"motor":"DC", "id":1, "status":"stalled", "pos":215.30, "target":220.00, "msg":"Motor timeout! Protection triggered."}
```

#### Field Descriptions
| Field | Type | Description |
|-------|------|-------------|
| pos | float | Actual position at the time of the timeout |
| target | float | Target position |
| msg | string | Error description |

#### Example
```json
{"motor":"DC", "id":1, "status":"stalled", "pos":215.30, "target":220.00, "msg":"Motor timeout! Protection triggered."}
```

---

### 2.4 Sensor Failure Protection

#### Trigger Condition
The ADC angle sensor fails to read.

#### Message Format
```json
{"motor":"DC", "id":1, "status":"stalled", "pos":215.30, "msg":"Angle sensor read failed. Protection triggered."}
```

#### Example
```json
{"motor":"DC", "id":1, "status":"stalled", "pos":215.30, "msg":"Angle sensor read failed. Protection triggered."}
```

---

## 3. Queue Scheduling Status

The system uses sequential execution, running only one motor at a time. The following are the status notifications during queue scheduling.

### 3.1 Queue Created

#### Trigger
After a valid multi-motor motion command is received.

#### Message Format
```json
{"motor":"DC", "status":"queue_created", "count":4, "msg":"Motors will run sequentially"}
```

#### Field Descriptions
| Field | Type | Description |
|-------|------|-------------|
| count | int | Number of motor tasks in the queue |
| msg | string | Description |

#### Example
```json
{"motor":"DC", "status":"queue_created", "count":4, "msg":"Motors will run sequentially"}
```

---

### 3.2 Motor Start

#### Trigger
When a motor in the queue starts moving.

#### Message Format
```json
{"motor":"DC", "status":"queue_start", "id":2, "target":230.00}
```

#### Field Descriptions
| Field | Type | Description |
|-------|------|-------------|
| id | int | ID of the motor being started |
| target | float | Target angle |

#### Example
```json
{"motor":"DC", "status":"queue_start", "id":2, "target":230.00}
```

---

### 3.3 Motor Done

#### Trigger
When a motor reaches its target position.

#### Message Format
```json
{"motor":"DC", "status":"queue_done", "id":2}
```

#### Example
```json
{"motor":"DC", "status":"queue_done", "id":2}
```

---

### 3.4 Motor Skipped (Stalled)

#### Trigger
A motor stalls and the system skips that task and continues with the next one.

#### Message Format
```json
{"motor":"DC", "status":"queue_skip", "id":3, "msg":"Motor stalled"}
```

#### Example
```json
{"motor":"DC", "status":"queue_skip", "id":3, "msg":"Motor stalled"}
```

---

### 3.5 Motor Skipped on Timeout

#### Trigger
Waiting for a motor to arrive exceeds 10 seconds (queue wait timeout).

#### Message Format
```json
{"motor":"DC", "status":"queue_timeout", "id":4, "msg":"Motor timeout, skipping"}
```

#### Example
```json
{"motor":"DC", "status":"queue_timeout", "id":4, "msg":"Motor timeout, skipping"}
```

---

### 3.6 Entire Queue Complete

#### Trigger
All motor tasks have finished executing.

#### Message Format
```json
{"motor":"DC", "status":"queue_complete", "msg":"All motors completed"}
```

#### Example
```json
{"motor":"DC", "status":"queue_complete", "msg":"All motors completed"}
```

---

## 4. Command Responses

### 4.1 Emergency-Stop Acknowledgement

#### Trigger Command
```json
{"action":"estop"}
```

#### Response Message
```json
{"motor":"DC", "status":"estop_triggered"}
```

#### Description
- The local motor stops immediately
- The emergency-stop command is broadcast over the CAN bus to all slaves
- The current queue is cleared

#### Example
```json
{"motor":"DC", "status":"estop_triggered"}
```

---

### 4.2 Query Response

#### Trigger Command
```json
{"action":"query"}
```

#### Response Message
```json
{"motor":"DC", "id":1, "status":"queried", "pos":225.50}
```

#### Description
- Reports the local current position
- Triggers slaves to report their status over the CAN bus

#### Example
```json
{"motor":"DC", "id":1, "status":"queried", "pos":225.50}
```

---

### 4.3 Configuration Update Acknowledgement

#### Trigger Command
```
CFG,max_diff,async_delay,min_pwm,timeout_s,report_s,motor_start_delay
```

#### Response Message
```json
{"motor":"DC", "status":"config_updated", "max_diff":20.0, "delay":50, "min_pwm":4500, "timeout":6, "report_rate":1, "motor_start_delay":800}
```

#### Field Descriptions
| Field | Type | Description |
|-------|------|-------------|
| max_diff | float | Maximum adjacent-motor angle difference (degrees) |
| delay | int | Asynchronous dispatch delay (milliseconds) |
| min_pwm | int | Minimum effective PWM value |
| timeout | int | Motion timeout (seconds) |
| report_rate | int | Status reporting period (seconds) |
| motor_start_delay | int | Motor start interval (milliseconds) |

#### Example
```json
{"motor":"DC", "status":"config_updated", "max_diff":20.0, "delay":50, "min_pwm":4500, "timeout":6, "report_rate":1, "motor_start_delay":800}
```

---

### 4.4 Hall-Sensor Recalibration

#### Trigger Command
```json
{"action":"calibrate"}
```
The bare line `CALIB` and `{"action":"calibration"}` are accepted as aliases.

#### Behavior
- The gateway first broadcasts an emergency stop and clears the motor queue.
- It then broadcasts a CAN **CONFIG** frame to all nodes (id `0x000`,
  `data[0]=0x02`, `data[1]=0x00`, `data[4]=0xA5` = `CAN_CONFIG_CMD_CALIBRATE`).
- Every slave runs its end-stop limit sweep, remaps the MT6701 raw angle to the
  operating window, persists the map to flash, and streams progress back over CAN.
- The gateway forwards each node's progress as the JSON messages below.

#### Response Messages
```json
{"motor":"DC", "status":"calibration_started", "msg":"Calibration started for all nodes"}
{"motor":"DC", "id":2, "status":"calibration_limit", "direction":"forward", "raw_angle":211.55, "raw_count":13011}
{"motor":"DC", "id":2, "status":"calibration_limit", "direction":"reverse", "raw_angle":120.30, "raw_count":9335}
{"motor":"DC", "id":2, "status":"calibrated", "msg":"Calibration succeeded", "reverse_raw":120.30, "forward_raw":211.55, "raw_span":91.25}
{"motor":"DC", "status":"calibration_complete", "msg":"All calibration reports received"}
```

#### Failure / Timeout
```json
{"motor":"DC", "id":2, "status":"calibration_failed", "msg":"Calibration failed"}
{"motor":"DC", "status":"calibration_timeout", "msg":"Calibration timed out"}
```

#### Notes
- `calibration_complete` is emitted only after **all `MOTOR_TOTAL_COUNT` (6)** nodes
  report a result; with fewer nodes on the bus it ends with `calibration_timeout`
  after 30 s even though each present node calibrated successfully.
- Calibration persists across power cycles; nodes also self-calibrate at boot if no
  valid map is stored.

---

### 4.5 Firmware-over-CAN Update

#### Trigger Command
```
OTA,<node>,<size>,<crc32hex>
```
…immediately followed by an **XMODEM-1K** transfer of the raw application `.bin`
(built for the bootloader layout, linked at `0x08004000`). Example header:
`OTA,2,21760,1a2b3c4d`.

`<node>` may be `1..6`, or `255` for application broadcast OTA. Bootloader
updates use `OTABL` and are intentionally single-node only.

#### Behavior
- The master reboots node `<node>` into its CAN bootloader (CONFIG `ext_cmd=0xB0`),
  pings until it answers, then relays the image to it over CAN. See
  `docs/FIRMWARE_OVER_CAN.md` and `motor_control_apm32/tools/ota_flash.py`.
  Step-by-step operator runbook (one board or the whole bus):
  `docs/FLASHING_ALL_BOARDS_OVER_CAN.md`.
- During the XMODEM transfer the host UART carries the **binary** stream, so the
  master emits `progress` only over BLE; `start` / `done` / `error` go to both.

#### Response Messages
```json
{"motor":"DC", "ota":"start", "id":2, "size":21760}
{"ota":"progress", "sent":8192}
{"motor":"DC", "ota":"done", "id":2}
```

#### Error Messages
```json
{"motor":"DC", "ota":"error", "msg":"target did not enter bootloader"}
{"motor":"DC", "ota":"error", "msg":"image CRC/size rejected by node"}
{"motor":"DC", "ota":"error", "msg":"xmodem/transfer failed"}
```

---

## 5. CAN Bus Feedback Forwarding

### Trigger
A status feedback is received from a slave over the CAN bus.

### Message Format
```json
{"motor":"DC", "id":2, "status":"running", "pos":230.50}
```

### Field Descriptions
| Field | Type | Description |
|-------|------|-------------|
| id | int | Slave motor ID (2-6) |
| status | string | Slave status: `running`/`arrived`/`standby`/`stalled` |
| pos | float | Slave current angle |

### Examples
```json
{"motor":"DC", "id":2, "status":"running", "pos":230.50}
{"motor":"DC", "id":3, "status":"arrived", "pos":240.00}
{"motor":"DC", "id":4, "status":"stalled", "pos":235.20}
```

---

## 6. Error Messages

### 6.1 Stale Timestamp

#### Trigger Condition
The timestamp of the received command ≤ the timestamp of the last valid command.

#### Message Format
```json
{"motor":"DC", "status":"error", "msg":"Timestamp expired"}
```

#### Example
```json
{"motor":"DC", "status":"error", "msg":"Timestamp expired"}
```

---

### 6.2 Angle Out of Range

#### Trigger Condition
A commanded angle is < 180° or > 270°.

#### Message Format
```json
{"motor":"DC", "status":"error", "msg":"Angle out of range"}
```

#### Example
```json
{"motor":"DC", "status":"error", "msg":"Angle out of range"}
```

---

### 6.3 Adjacent Angle Difference Exceeds Limit

#### Trigger Condition
The angle difference between adjacent motors > `max_diff` (default 20°).

#### Message Format
```json
{"motor":"DC", "status":"error", "msg":"Adjacent limit exceeded! Max diff is 20.0"}
```

#### Example
```json
{"motor":"DC", "status":"error", "msg":"Adjacent limit exceeded! Max diff is 20.0"}
```

---

### 6.4 CAN Transmit Failure

#### Trigger Condition
A CAN bus transmission times out or fails.

#### Message Format
```json
{"motor":"DC", "status":"error", "msg":"CAN transmit failed: broadcast_or_command, id=0x000"}
```

#### Field Descriptions
- `broadcast_or_command`: the type of operation that failed to send
- `id=0x000`: the CAN frame ID that failed to send

#### Examples
```json
{"motor":"DC", "status":"error", "msg":"CAN transmit failed: broadcast_or_command, id=0x000"}
{"motor":"DC", "status":"error", "msg":"CAN transmit failed: local_feedback, id=0x001"}
```

---

### 6.5 Emergency-Stop Transmit Failure

#### Trigger Condition
The emergency-stop command failed to send over CAN (after 3 retries).

#### Message Format
```json
{"motor":"DC", "status":"error", "msg":"ESTOP send failed after 3 retries"}
```

#### Example
```json
{"motor":"DC", "status":"error", "msg":"ESTOP send failed after 3 retries"}
```

---

### 6.6 CAN Bus Error

#### Trigger Condition
The CAN controller enters the bus-off or stopped state.

#### Message Format
```json
{"motor":"DC", "status":"error", "msg":"CAN bus-off, recovering"}
{"motor":"DC", "status":"error", "msg":"CAN stopped, restarting"}
```

#### Description
The system automatically attempts to recover the CAN bus.

#### Example
```json
{"motor":"DC", "status":"error", "msg":"CAN bus-off, recovering"}
{"motor":"DC", "status":"error", "msg":"CAN stopped, restarting"}
```

---

### 6.7 CAN Error Counter Warning

#### Trigger Condition
The CAN transmit error counter (TEC) or receive error counter (REC) > 96.

#### Message Format
```json
{"motor":"DC", "status":"warning", "msg":"CAN error: TEC=100, REC=98"}
```

#### Field Descriptions
- TEC: Transmit Error Counter
- REC: Receive Error Counter

#### Example
```json
{"motor":"DC", "status":"warning", "msg":"CAN error: TEC=100, REC=98"}
```

---

### 6.8 CAN Frame Format Error

#### Trigger Condition
A received CAN feedback frame is too short.

#### Message Format
```json
{"motor":"DC", "status":"error", "msg":"Invalid short CAN feedback frame from id=0x002"}
```

#### Example
```json
{"motor":"DC", "status":"error", "msg":"Invalid short CAN feedback frame from id=0x002"}
```

---

## 7. Message Statistics Summary

| Category | Message Type | Count | Trigger |
|----------|--------------|-------|---------|
| Periodic report | Timed status report | 1 | Timed, automatic |
| Motor status | Arrived / stalled / timeout / sensor failure | 4 | Event-triggered |
| Queue scheduling | Created / start / done / skip / timeout / all complete | 6 | Event-triggered |
| Command response | Emergency stop / query / config update | 3 | Command-triggered |
| Calibration | started / limit / calibrated / complete / failed / timeout | 6 | Command + CAN event |
| CAN feedback | Slave status forwarding | 1 | CAN receive |
| Error messages | 8 errors/warnings | 8 | Exception-triggered |
| **Total** | | **29 types** | |

---

## 8. Communication Channels

### Dual-Channel Output
All messages are sent over the following two channels simultaneously:

1. **UART Serial**
   - Baud rate: 115200 (default)
   - Format: 8N1
   - Suitable for a wired host connection

2. **BLE Bluetooth**
   - Service: transparent transmission service
   - Suitable for iOS devices and wireless connections
   - Supports real-time command dispatch and status reception

### Implementation Functions
- `ble_message_send(const char *msg)`: send a fixed string
- `ble_message_send_fmt(const char *format, ...)`: send a formatted string

---

## 9. Typical Motion Flow Example

### Scenario: Control 3 motors to move sequentially

#### 1. Host Sends Command
```
1710000000000,220,230,-1,240,-1,-1
```

#### 2. System Response Flow

```json
{"motor":"DC", "status":"queue_created", "count":3, "msg":"Motors will run sequentially"}
{"motor":"DC", "status":"queue_start", "id":1, "target":220.00}
{"motor":"DC", "id":1, "status":"running", "pos":215.30}
{"motor":"DC", "id":1, "status":"running", "pos":218.50}
{"motor":"DC", "id":1, "status":"arrived", "pos":220.00}
{"motor":"DC", "status":"queue_done", "id":1}
{"motor":"DC", "status":"queue_start", "id":2, "target":230.00}
{"motor":"DC", "id":2, "status":"running", "pos":225.30}
{"motor":"DC", "id":2, "status":"arrived", "pos":230.00}
{"motor":"DC", "status":"queue_done", "id":2}
{"motor":"DC", "status":"queue_start", "id":4, "target":240.00}
{"motor":"DC", "id":4, "status":"running", "pos":235.20}
{"motor":"DC", "id":4, "status":"arrived", "pos":240.00}
{"motor":"DC", "status":"queue_done", "id":4}
{"motor":"DC", "status":"queue_complete", "msg":"All motors completed"}
```

---

## 10. Host Parsing Suggestions

### JSON Parsing Key Points

1. **Required fields**
   - `motor`: always "DC"
   - `status`: status type

2. **Optional fields**
   - `id`: motor ID (present in some messages)
   - `pos`: position information
   - `msg`: error or descriptive information

3. **Status categories**
   - Normal states: `running`, `arrived`, `standby`
   - Exception states: `stalled`, `error`, `warning`
   - Queue states: `queue_*`
   - Command responses: `estop_triggered`, `queried`, `config_updated`
   - Calibration: `calibration_started`, `calibration_limit`, `calibrated`, `calibration_complete`, `calibration_failed`, `calibration_timeout`

### Recommended Handling Logic

```python
import json

def parse_motor_message(msg):
    try:
        data = json.loads(msg)
        
        if data.get("motor") != "DC":
            return None
            
        status = data.get("status")
        
        # Handle errors and warnings
        if status in ["error", "warning", "stalled"]:
            handle_error(data)
        
        # Handle queue status
        elif status.startswith("queue_"):
            handle_queue_status(data)
        
        # Handle motor status
        elif status in ["running", "arrived", "standby"]:
            handle_motor_status(data)
        
        # Handle command responses
        elif status in ["estop_triggered", "queried", "config_updated"]:
            handle_command_response(data)

        # Handle calibration progress/results
        elif status in ["calibration_started", "calibration_limit", "calibrated",
                        "calibration_complete", "calibration_failed", "calibration_timeout"]:
            handle_calibration(data)
            
    except json.JSONDecodeError:
        print(f"Invalid JSON: {msg}")
```

---

## 11. Notes

1. **Message frequency**
   - Periodic report: once per second by default, configurable
   - Event messages: triggered in real time
   - In high-frequency scenarios, be mindful of the receive buffer size

2. **Error handling**
   - All error messages contain a `msg` field with a detailed description
   - It is recommended that the host log all error messages for fault analysis

3. **Queue mechanism**
   - The system executes sequentially, running only one motor at a time
   - The motor start interval defaults to 800ms, configurable via CFG

4. **CAN bus**
   - The master forwards status feedback from all slaves
   - The host can distinguish different motors by the id field

5. **Timestamp**
   - Motion commands must include an increasing timestamp
   - This prevents old commands from overriding new ones

---

## 12. Version Information

- Document version: v1.0
- Applicable firmware: ble_esp32
- Last updated: 2026-05-19
- Communication protocol: JSON over UART/BLE

---

## Appendix: Complete Message Type Quick Reference

| Message Type | status field value | Includes id | Includes pos | Trigger |
|--------------|--------------------|-------------|--------------|---------|
| Periodic report | running/arrived/stalled/standby | ✓ | ✓ | Timed |
| Arrival notification | arrived | ✓ | ✓ | Event |
| Stall protection | stalled | ✓ | ✓ | Event |
| Timeout protection | stalled | ✓ | ✓ | Event |
| Sensor failure | stalled | ✓ | ✓ | Event |
| Queue created | queue_created | ✗ | ✗ | Command |
| Motor start | queue_start | ✓ | ✗ | Event |
| Motor done | queue_done | ✓ | ✗ | Event |
| Motor skipped | queue_skip | ✓ | ✗ | Event |
| Motor timeout | queue_timeout | ✓ | ✗ | Event |
| Queue complete | queue_complete | ✗ | ✗ | Event |
| Emergency-stop ack | estop_triggered | ✗ | ✗ | Command |
| Query response | queried | ✓ | ✓ | Command |
| Config update | config_updated | ✗ | ✗ | Command |
| Calibration started | calibration_started | ✗ | ✗ | Command |
| Calibration limit | calibration_limit | ✓ | ✗ | CAN event |
| Calibration succeeded | calibrated | ✓ | ✗ | CAN event |
| Calibration complete | calibration_complete | ✗ | ✗ | Event |
| Calibration failed | calibration_failed | ✓ | ✗ | CAN event |
| Calibration timeout | calibration_timeout | ✗ | ✗ | Event |
| CAN feedback | running/arrived/standby/stalled | ✓ | ✓ | CAN |
| Stale timestamp | error | ✗ | ✗ | Error |
| Angle out of range | error | ✗ | ✗ | Error |
| Angle diff over limit | error | ✗ | ✗ | Error |
| CAN transmit failure | error | ✗ | ✗ | Error |
| Emergency-stop failure | error | ✗ | ✗ | Error |
| CAN bus error | error | ✗ | ✗ | Error |
| CAN error counter | warning | ✗ | ✗ | Warning |
| CAN frame error | error | ✗ | ✗ | Error |
