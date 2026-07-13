# BLE 接口文档

面向 iOS App 开发者。本文档根据 Linear `EMBD-30` 的 iOS BLE OTA 上传器任务，以及当前仓库中已经实现的 ESP32-C3 蓝牙 OTA 代码整理。

`EMBD-30` 要求 iOS App 在 `tests/ios/iOS_BLE_App.swift` 增加 OTA UI 和客户端流程：选择 `.bin` 固件、显示版本/大小/CRC/进度/结果，发现 OTA 特征，按协商 MTU 分块写入，处理 ack/nak/进度，失败或断连可重试/中止，完成后自动重连并查询新版本。

重要协议适配说明：Linear 任务中用 `START(size, crc)`、`GO/重启` 描述抽象流程；当前主控固件实际暴露的接口是 `OTA_START:<image_size>:<crc32hex>\n`，达到 `image_size` 后自动做 ESP-IDF 镜像校验并重启，不需要 iOS 发送单独的 `GO`。当前固件没有使用 CRC32 做应用层整包比对，CRC32 参数仍保留给 iOS UI、日志、人工排查和后续协议兼容。

相关代码：

- `ble_esp32/main/hal/hal_ble_esp32.c`：BLE GATT 服务、特征、广播名。
- `ble_esp32/main/app/ble_ota.c`、`ble_esp32/main/app/ble_ota.h`：BLE OTA 状态机和协议。
- `ble_esp32/main/main.c`：BLE OTA 接入主循环、OTA 期间暂停普通控制。
- `ble_esp32/partitions.csv`：ESP32 双 OTA 分区。
- `tests/ios/iOS_BLE_App.swift`：当前 iOS 示例 App，已支持普通 BLE 控制，但尚未接入 OTA 上传 UI。

## 1. 设备发现与连接

### 广播信息

| 项目 | 值 |
| --- | --- |
| 设备名 | `VeryFun BLE` |
| 主服务 UUID | `0xFFE0` |
| BLE 角色 | ESP32 为 Peripheral，iOS 为 Central |
| 最大连接数 | 1 |
| ESP32 首选 ATT MTU | 512 |

iOS 扫描时建议：

- 优先按 Service UUID `FFE0` 过滤。
- 如果需要兼容旧逻辑，也可以按名称包含 `BLE` 或精确匹配 `VeryFun BLE` 过滤。
- OTA 期间不要同时下发普通运动控制命令。

## 2. GATT 服务与特征

当前固件没有单独创建 OTA Service，而是在 `FFE0` 服务下扩展了一个 OTA 数据特征。

| UUID | 方向 | 属性 | 用途 |
| --- | --- | --- | --- |
| `FFE0` | - | Primary Service | BLE 串口/OTA 共用服务 |
| `FFE1` | ESP32 -> iOS | Notify | 文本通知通道：普通 JSON、OTA ACK、OTA 错误、OTA 完成 |
| `FFE2` | iOS -> ESP32 | Write / Write Without Response | 文本命令通道：普通控制命令、`OTA_START`、`ABORT` |
| `FFE3` | iOS -> ESP32 | Write / Write Without Response | OTA 固件二进制分块数据 |

iOS 侧连接后必须：

1. Discover service `FFE0`。
2. Discover characteristics `FFE1`、`FFE2`、`FFE3`。
3. 对 `FFE1` 开启 notify。
4. 普通文本命令写 `FFE2`。
5. OTA 固件二进制 chunk 写 `FFE3`。

当前 `tests/ios/iOS_BLE_App.swift` 只发现了 `FFE1/FFE2`，需要新增 `FFE3`。

## 3. 普通文本通道

普通控制命令仍走 `FFE2` 文本写入，ESP32 通过 `FFE1` notify 返回文本。

建议 iOS 写 `FFE2` 时优先使用 `.withResponse`，避免长文本命令在低 MTU 时被静默截断。现有 iOS 示例已经这样处理普通命令。

常用版本查询：

```text
iOS -> FFE2:
VERSION\n

ESP32 -> FFE1:
{"motor":"DC", "status":"version", "fw":"2.0.6"}\n
```

OTA 完成重连后，iOS 应发送 `VERSION\n` 确认新固件版本。

## 4. ESP32 BLE OTA 流程

当前 BLE OTA 是停等 ACK 协议：iOS 每发送一个固件 chunk 后，必须等待 ESP32 通过 `FFE1` 返回 `ACK`，再发送下一个 chunk。

### 4.1 OTA START

iOS 先读取 `.bin` 固件文件，计算文件大小和 CRC32，然后向 `FFE2` 写入当前固件实际支持的 START 命令：

```text
OTA_START:<image_size>:<crc32hex>\n
```

示例：

```text
OTA_START:843776:8F12A3BC\n
```

字段说明：

| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `image_size` | 十进制整数 | 固件 `.bin` 文件字节数；当前固件实际使用该字段决定接收长度 |
| `crc32hex` | 8 位十六进制字符串 | 保留参数；iOS 必须按整文件 CRC32 填入，用于 UI 展示、日志、人工排查和后续兼容 |

当前固件限制：

- `image_size` 必须大于 0。
- `image_size` 最大为 `1920 * 1024` 字节，也就是 `1,966,080` 字节。
- 分区表中 `ota_0` 和 `ota_1` 均为 `0x1E0000` 字节。
- 当前实现只实际使用 `image_size`，不会把 `crc32hex` 作为成功/失败条件。
- 当前成功/失败的校验依据是 ESP-IDF 镜像校验：收满 `image_size` 后调用 `esp_ota_end()` 校验 app image header/hash/checksum，再调用 `esp_ota_set_boot_partition()` 设置下次启动分区。
- iOS 仍应计算并传入 CRC32，满足 EMBD-30 的 UI/日志要求，并为后续主控固件增加 CRC32 比对保留兼容字段。

ESP32 响应：

```text
OTA_READY\n
```

收到 `OTA_READY` 后，iOS 才能开始向 `FFE3` 写二进制固件数据。

如果失败，ESP32 返回：

```text
OTA_FAIL:<reason>\n
```

常见 reason：

| reason | 含义 |
| --- | --- |
| `busy` | 当前已有 OTA 正在进行 |
| `bad_cmd` | START 命令格式错误 |
| `bad_size` | 固件大小为 0 或超过限制 |
| `no_partition` | 找不到可写入的 OTA 分区 |
| `ota_begin` | `esp_ota_begin()` 失败 |

### 4.2 发送固件数据

iOS 将固件文件按 chunk 切分，逐块写入 `FFE3`。

每个 chunk 的 payload 是纯固件二进制数据，不带 seq、offset、长度头，也不带 chunk CRC：

```text
iOS -> FFE3:
<raw firmware bytes>
```

推荐 chunk 大小：

```swift
let mtuPayload = peripheral.maximumWriteValueLength(for: .withoutResponse)
let chunkSize = min(mtuPayload, 509, remainingBytes)
```

说明：

- ESP32 首选 MTU 为 512，ATT payload 理论最大约 509 字节。
- 如果实际协商 MTU 更小，应以 `maximumWriteValueLength` 为准。
- 固件侧单个队列项最大 1460 字节，但 iOS 不建议超过当前 ATT payload。
- 最后一个 chunk 必须等于剩余字节数，不要发送超过 `image_size` 的额外字节。

每写入成功一个 chunk，ESP32 通过 `FFE1` 返回：

```text
ACK:<seq>:<next_offset>\n
```

示例：

```text
ACK:1:509\n
ACK:2:1018\n
ACK:3:1527\n
```

字段说明：

| 字段 | 含义 |
| --- | --- |
| `seq` | 已成功写入的 chunk 数。初始为 0，首个 chunk 成功后返回 1 |
| `next_offset` | ESP32 已累计写入字节数，也就是 iOS 下一次应发送的文件 offset |

iOS 判断 ACK 时，以 `next_offset` 为准推进进度。只有当 `next_offset == 当前已发送字节数` 时，才发送下一块。

如果写入失败，ESP32 可能先返回：

```text
NAK:<seq>\n
```

随后通常会返回：

```text
OTA_FAIL:write_err\n
```

当前协议没有在二进制 chunk 内携带 offset/seq，因此不支持安全重发单个 chunk。如果 ACK 超时、收到 NAK、或收到 `OTA_FAIL`，iOS 应认为本次 OTA 失败，发送 `ABORT` 或断开重连后从 `OTA_START` 重新开始整个 OTA。

### 4.3 完成、镜像校验与重启

当前协议不需要 iOS 发送 `END` 或 `GO`。Linear EMBD-30 中的 `GO/重启` 在当前固件里由主控自动完成。

当 ESP32 累计收到的字节数 `>= image_size` 时，会自动：

1. 调用 `esp_ota_end()` 做 ESP-IDF app image 校验。
2. 调用 `esp_ota_set_boot_partition()` 设置下次启动分区。
3. 通过 `FFE1` notify：

```text
OTA_DONE\n
```

4. 延迟约 2 秒后重启。

iOS 收到 `OTA_DONE` 后：

1. 显示升级成功，进度置为 100%。
2. 等待 BLE 断开，这是正常现象。
3. 自动扫描 `VeryFun BLE` 并重连。
4. 重连后发送 `VERSION\n`。
5. 根据返回版本判断是否切到新固件；如果重连后版本不是期望版本，或设备因新固件自检失败回滚到旧版本，iOS 应明确报告 OTA 未生效/已回滚。

如果镜像校验失败，ESP32 返回：

```text
OTA_FAIL:verify_fail\n
```

如果设置启动分区失败，ESP32 返回：

```text
OTA_FAIL:set_boot_fail\n
```

### 4.4 中止 OTA

OTA 进行中，iOS 可以向 `FFE2` 写入：

```text
ABORT\n
```

当前实际实现会返回：

```text
OTA_FAIL:host_abort\n
```

iOS 应把 `OTA_FAIL:host_abort` 视为“用户主动取消成功”，清理本地 OTA 状态并允许重新开始。头文件注释中提到过 `ABORT_OK`，但当前 C 实现没有发送该字符串；为了兼容后续固件，iOS 可以同时接受 `ABORT_OK` 和 `OTA_FAIL:host_abort`。

## 5. iOS 客户端状态机建议

建议 iOS 侧实现如下状态：

| 状态 | 说明 |
| --- | --- |
| `idle` | 未 OTA，可正常控制 |
| `selectingFile` | 选择 `.bin` 文件 |
| `ready` | 已选择文件，已计算 size/CRC32；CRC32 用于 UI/日志和 START 保留参数 |
| `starting` | 已发送 `OTA_START`，等待 `OTA_READY` |
| `transferring` | 按 ACK 停等发送 `FFE3` chunk |
| `verifying` | 已发送完最后 chunk，等待 `OTA_DONE` 或 `OTA_FAIL` |
| `rebooting` | 收到 `OTA_DONE`，等待设备断开和重连 |
| `done` | 重连并查询版本成功 |
| `failed` | 超时、断开、NAK、OTA_FAIL 或版本验证失败 |
| `aborting` | 用户主动取消 |

核心流程：

1. 连接 `VeryFun BLE`。
2. 发现 `FFE0/FFE1/FFE2/FFE3`。
3. 订阅 `FFE1` notify。
4. 用户选择 ESP32 app `.bin`。
5. iOS 计算 size 和 CRC32；CRC32 要展示和传参，但当前主控不按 CRC32 校验。
6. 写 `OTA_START:<size>:<crc32hex>\n` 到 `FFE2`。
7. 等 `OTA_READY\n`。
8. 从 offset 0 开始写 chunk 到 `FFE3`。
9. 每收到 `ACK:<seq>:<next_offset>`，校验 offset 后继续下一块。
10. 文件发送完后等待 `OTA_DONE\n` 或 `OTA_FAIL:verify_fail\n`。
11. 设备重启断连后自动重连。
12. 发送 `VERSION\n` 并展示新版本。

## 6. Notify 文本解析

`FFE1` notify 是文本流，iOS 不应假设一次 notify 就是一行完整消息。需要维护一个字符串 buffer，按 `\n` 切行。

需要识别的 OTA 行：

| Notify 文本 | 处理 |
| --- | --- |
| `OTA_READY` | START 成功，进入传输 |
| `ACK:<seq>:<next_offset>` | chunk 写入成功，推进 offset |
| `NAK:<seq>` | 当前 OTA 失败，建议从头重试 |
| `OTA_DONE` | 镜像写入、ESP-IDF 镜像校验、启动分区设置均成功，等待重启 |
| `OTA_FAIL:<reason>` | OTA 失败或用户取消 |
| `ABORT_OK` | 兼容未来固件，视为取消成功 |

普通 JSON 状态行仍按现有逻辑处理。

## 7. CoreBluetooth 实现要点

### 7.1 新增 OTA characteristic

当前 iOS 示例只有：

```swift
private let SVC_UUID = CBUUID(string: "FFE0")
private let TX_UUID = CBUUID(string: "FFE1")
private let RX_UUID = CBUUID(string: "FFE2")
```

需要新增：

```swift
private let OTA_UUID = CBUUID(string: "FFE3")
private var otaData: CBCharacteristic?
```

Discover 时改为：

```swift
peripheral.discoverCharacteristics([TX_UUID, RX_UUID, OTA_UUID], for: service)
```

发现后：

```swift
if ch.uuid == TX_UUID {
    tx = ch
    peripheral.setNotifyValue(true, for: ch)
}
if ch.uuid == RX_UUID {
    rx = ch
}
if ch.uuid == OTA_UUID {
    otaData = ch
}
```

### 7.2 写入策略

文本命令 `FFE2`：

```swift
peripheral.writeValue(data, for: rx, type: .withResponse)
```

OTA 数据 `FFE3`：

```swift
let writeType: CBCharacteristicWriteType =
    otaData.properties.contains(.writeWithoutResponse) ? .withoutResponse : .withResponse

peripheral.writeValue(chunk, for: otaData, type: writeType)
```

即使使用 `.withoutResponse`，也必须等待固件 `ACK` 后再发送下一块。

### 7.3 超时建议

| 阶段 | 建议超时 |
| --- | --- |
| 连接和发现服务 | 10 秒 |
| `OTA_START` 等 `OTA_READY` | 10 秒 |
| 单 chunk 等 ACK | 5 秒 |
| 最后一块后等 `OTA_DONE` | 20 秒 |
| `OTA_DONE` 后等待断开和重连 | 30 秒 |

ACK 超时不要盲目重发同一个 chunk，因为当前固件没有 offset 去重；建议中止并从头开始。

## 8. UI 要求建议

EMBD-30 期望 iOS 端提供最小 OTA 闭环：

- 文件选择：使用系统 Files 选择 `.bin`。
- 展示信息：文件名、大小、CRC32、当前连接设备名、当前 MTU/实际 chunk 大小；CRC32 标注为上传文件校验值/日志值，不提示为当前固件判定依据。
- 操作按钮：Start、Abort。
- 进度：已发送字节、总字节、百分比、速度、预计剩余时间。
- 日志：记录 START、OTA_READY、每隔一定比例记录 ACK 进度、NAK、OTA_FAIL、OTA_DONE、断开、重连、VERSION；日志中保留 size 和 CRC32，便于与 ESP32 UART 日志对齐。
- OTA 中禁用普通运动控制、校准、CFG、急停以外的按钮，避免抢 BLE 链路。

## 9. 分区与固件文件要求

ESP32 当前是双 OTA 分区：

| 分区 | Offset | Size |
| --- | --- | --- |
| `ota_0` | `0x10000` | `0x1E0000` |
| `ota_1` | `0x1F0000` | `0x1E0000` |

iOS 应上传 ESP32 app `.bin`，不是整片 flash 镜像，也不是 APM32 固件。

当前 ESP32 项目版本在 `ble_esp32/CMakeLists.txt` 中定义，例如：

```text
PROJECT_VER = 2.0.6
```

OTA 后用 `VERSION\n` 查询该版本。

## 10. 当前实现限制

这些限制是 iOS 实现时必须知道的：

- 当前 CRC32 是 `OTA_START` 的保留参数和 iOS UI/日志字段，固件没有按该 CRC32 校验整包；真正校验是 `esp_ota_end()` 的 ESP-IDF app image 校验。
- 当前 OTA 数据 chunk 不带 seq/offset，所以不支持断点续传，也不支持 ACK 丢失后的安全单块重发。
- 当前没有独立 OTA notify characteristic，所有 OTA 状态都通过 `FFE1` 文本 notify 返回。
- 当前没有 `END` / `GO` 命令，达到 `image_size` 后固件自动做镜像校验、设置启动分区并重启。
- 当前 `ABORT` 实际返回 `OTA_FAIL:host_abort`，不是 `ABORT_OK`。
- 当前 GATT 特征没有应用层鉴权、签名校验或防降级策略；如果要发布生产版，建议后续补签名校验或安全传输策略。

## 11. 最小测试用例

iOS 侧完成后，至少验证：

1. 能扫描并连接 `VeryFun BLE`。
2. 能发现 `FFE0/FFE1/FFE2/FFE3`。
3. 普通 `VERSION\n` 查询正常。
4. 选择合法 ESP32 app `.bin` 后，发送 `OTA_START` 能收到 `OTA_READY`。
5. 每个 chunk 都按 `ACK:<seq>:<next_offset>` 推进，进度不倒退、不跳字节。
6. 完整发送后收到 `OTA_DONE`，设备约 2 秒后断开重启。
7. 自动重连后 `VERSION\n` 返回新版本；如果返回旧版本或无法重连，应按失败/回滚提示。
8. OTA 中点击 Abort，收到 `OTA_FAIL:host_abort` 后 UI 回到可重试状态。
9. 发送超大文件时收到 `OTA_FAIL:bad_size`。
10. 传输中断开连接时，UI 标记失败，并允许重新从 `OTA_START` 开始。
11. 传入任意 CRC32 但 `.bin` 镜像本身有效时，当前固件仍应完成 OTA；该用例用于确认 iOS 没有把 CRC32 误当成当前固件侧强校验结果。
12. 传入坏镜像时，预期收到 `OTA_FAIL:verify_fail`，或重启后回滚到旧版本并由 iOS 报错。
