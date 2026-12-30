# ESP32-C3 ESP-NOW 测试例程

本目录保存 MT6735 ESP-NOW 测试中使用的 ESP32-C3 Arduino 例程源码（`.ino`）。二进制固件/编译产物不随仓库上传，请按源码自行编译烧录。

## 目录

```text
esp32/
├── espnow_c3_node/espnow_c3_node.ino   # 基础测试节点（raw frame / peer / 收发命令）
├── espnow_c3_enc6/espnow_c3_enc6.ino   # 当前加密 ESP-NOW v2 测试例程
└── archive/                            # 早期加密测试迭代版本
    ├── espnow_c3_enc.ino
    ├── espnow_c3_enc2.ino
    ├── espnow_c3_enc3.ino
    ├── espnow_c3_enc4.ino
    └── espnow_c3_enc5.ino
```

## 编译环境 / 测试硬件（实测配置）

> 注意：测试板是**合宙（AirM2M）ESP32-C3 核心板**，Arduino 板型是 **`AirM2M_CORE_ESP32C3`**，不是通用的 `ESP32C3 Dev Module`。本机测试使用的 `esp32:esp32` core（`2.0.10-cn` 与 `3.3.2-cn`）的 `boards.txt` 已经包含 `AirM2M_CORE_ESP32C3` 板型定义；仓库本身不包含 `boards.txt`/`variants/` 或 bootloader 二进制。

- 开发板：合宙（AirM2M）ESP32-C3 核心板（4MB Flash）
- **正确 Arduino 板型：`AirM2M_CORE_ESP32C3`**（不要选成通用 `ESP32C3 Dev Module`）
  - **板载 USB Type-C 串口必须使用的 FQBN**：`esp32:esp32:AirM2M_CORE_ESP32C3:CDCOnBoot=cdc`
  - 板载 USB Type-C 接的是 ESP32-C3 原生 USB Serial/JTAG（不是 CH340/CP2102 串口桥），测试主机的 `COM135` 就是它；实测 `espnow_c3_enc6` 构建产物中也能看到构建 FQBN 字符串 `esp32:esp32:esp32c3:CDCOnBoot=cdc` 以及 `usb_serial_jtag`/`USB_DM`/`USB_DP` 符号，说明当时烧录的测试固件确实启用了 USB CDC。
  - 注意区分：即使 `CDCOnBoot=Disabled`，ROM/bootloader 的 USB Serial/JTAG 仍会让 Type-C 枚举出 COM 口（可烧录/进入 bootloader）；但此时 `ARDUINO_USB_CDC_ON_BOOT=0`，Arduino 的 `Serial` 实际映射到 **UART0**，应用启动后的 `Serial` 日志不会从 Type-C 输出。必须把 `CDC On Boot` 设为 `Enabled`（FQBN 加 `:CDCOnBoot=cdc`），此时 `Serial` 才映射到 `HWCDCSerial`，走板载 Type-C USB CDC。
  - ESP32-C3 在 `platform.txt` 中固定 `-DARDUINO_USB_MODE=1`（Hardware CDC and JTAG），所以不需要额外选 USB Mode；`Serial.begin(115200)` 中的波特率对 USB CDC 只是兼容参数，实际速率由 USB 决定，主机终端按 115200 打开即可。
  - 当前 `espnow_c3_enc6.ino` / `espnow_c3_node.ino` 顶部已加入编译期检查：`#if !ARDUINO_USB_CDC_ON_BOOT` 直接 `#error`，如果用默认 FQBN（不带 `CDCOnBoot=cdc`）编译会报错，避免刷出 Type-C 串口无输出的固件。
  - 之前测试记录中曾误用了通用板型 `esp32:esp32:esp32c3:CDCOnBoot=cdc`（`ESP32C3 Dev Module`），这不是合宙核心板的正确板型；板型选错会导致 bootloader/Flash/分区参数不匹配，之前遇到的启动复位循环很可能就是选错板型造成的
- 板型默认参数（来自 `esp32/3.3.2-cn/boards.txt` 的 `AirM2M_CORE_ESP32C3` 条目）：
  - Flash：4MB、`dio`、80MHz
  - PartitionScheme：`default`（Default 4MB with spiffs，1.2MB APP / 1.5MB SPIFFS，最大 app 1,310,720 B）
  - bootloader 地址：`0x0`
  - CPU：160MHz
- USB串口：板载 Type-C 枚举出的 USB CDC 端口在测试主机当时为 `COM135`，115200；不同主机/线缆按实际端口修改
- 代码本身没有 GPIO/外设依赖，只用 `Serial`（USB CDC）+ WiFi/ESP-NOW，**串口是否走 Type-C 取决于 `CDCOnBoot=cdc` 编译选项，不能只用板型默认配置**
- Arduino-ESP32 core（历史测试记录）：
  - `espnow_c3_enc6`：`3.3.2-cn`（ESP-IDF 5.5）
  - 早期 `espnow_c3_node` / `enc4`：`2.0.10-cn`（ESP-IDF 4.4）
  - `archive/` 中 `enc5` 起适配 core 3.x 回调签名
  - 注意 core 2.x/3.x 的 ESP-NOW 回调签名和 v2 长包支持差异
- 实测固定信道：`3`（2422 MHz）（可通过串口命令 `c <ch>` 或修改 peer channel 调整）

正确板型 `AirM2M_CORE_ESP32C3` 下应使用该板型自己的 Flash/bootloader/分区配置；换用其他 ESP32-C3 板时再按对应板型修改，不能混用不同板型的参数。

## 主要串口命令

### `espnow_c3_node.ino`

- `b <text>`：广播发送
- `n <text>`：NULL peer 发送
- `m <text>`：广播 ch0 发送
- `r`：恢复广播 peer
- `u <text>` / `w <text>`：向指定 peer 发送
- `c <ch>`：切换信道
- `x` / `z` / `q`：raw D0 帧发送
- `p <ssid>`：raw probe request
- `y <text>`：raw Action No Ack (`0xE0`) 广播

### `espnow_c3_enc6.ino`

- `e <text>` / `f <text>`：配置加密 peer 后发送（会删加 peer，PN 回到 1）
- `E <text>` / `F <text>`：peer 未加密时配置一次，复用 peer 使 PN 正常递增
- `k a|b|<16chars>`：切换 LMK
- `s a|b`：切换 PMK
- `i`：查询 peer 状态
- `L <len>`：通过 `esp_now_send()` 发送最长 1470B 加密 v2 payload

> 说明：`espnow_c3_enc6.ino` 中硬编码的 `pmk...` / `lmk...` 仅为测试向量，不是生产密钥；实际使用请替换为自己的密钥。

## 烧录注意事项（合宙 ESP32-C3 核心板）

- **优先在 Arduino IDE / arduino-cli 里选择正确的 `AirM2M_CORE_ESP32C3` 板型，并把 `CDC On Boot` 设为 `Enabled`**（对应 FQBN `esp32:esp32:AirM2M_CORE_ESP32C3:CDCOnBoot=cdc`），由板型自带的 bootloader/Flash/分区配置生成并烧录（默认 4MB、`dio`、`default` 分区）。
- 之前使用通用 `ESP32C3 Dev Module` 板型时，曾遇到 arduino-cli 新生成 bootloader 启动后复位循环，并临时改用旧 bootloader + 旧 4MB 分区表 + `boot_app0.bin`、app 偏移 `0x10000` 绕过；该问题很可能来自板型选错。使用正确的 `AirM2M_CORE_ESP32C3` 板型后应重新用板型默认配置验证，不必直接套用旧 Dev Module 的参数。
- 如果仍需手动 esptool 烧录，请按 `AirM2M_CORE_ESP32C3` 板型生成的 bootloader/分区偏移和 Flash 参数操作（默认 4MB/dio/80MHz、app 偏移 `0x10000`；串口按实际修改）：

```bash
python -m esptool --chip esp32c3 --port COM3 --baud 115200 \
  --before default-reset --after no-reset chip-id
python -m esptool --chip esp32c3 --port COM3 --baud 921600 \
  --before no-reset --after hard-reset write_flash -z --flash_mode dio \
  --flash_freq 80m --flash_size 4MB \
  0x0     <bootloader.bin> \
  0x8000  <partitions.bin> \
  0xe000  <boot_app0.bin> \
  0x10000 <sketch.ino.bin>
```

## 已知 ESP32 限制（测试记录）

- core 2.0.10 只支持 v1 加密发送和 v2 首片 250B 接收；core 3.3.2 修复了 v2 长包接收/发送。
- `esp_wifi_80211_tx()` 发送 Protected Action raw 帧返回 `rc=258`（unsupported crypto frame），因此加密帧需要使用标准 `esp_now_send()` 发送。
- 接收端 ESP-NOW 栈不做重放拦截（同一帧重放会再次触发 `onRecv`）。
