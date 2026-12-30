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

> 注意：测试用的是**合宙 ESP32-C3 核心板（LuatOS ESP32-C3 核心板）**，不是通用的 ESP32-C3 DevKit 开发板；下面记录的是该板实测使用的配置。仓库不包含合宙板定制 `boards.txt`/`variants/` 或 bootloader 二进制。

- 开发板：合宙 ESP32-C3 核心板（4MB Flash）
- 串口：板载原生 **USB-Serial/JTAG**（Windows 测试主机枚举为 `COM135`，115200），不是 CH340/CP2102 等外置 USB-UART
- 使用板型与实际 FQBN：`esp32:esp32:esp32c3:CDCOnBoot=cdc`
  - 即 Arduino-ESP32 官方 `ESP32C3 Dev Module` 板型 + `USB CDC On Boot = Enabled`
  - 代码本身没有 GPIO/外设依赖，只有 `Serial` + WiFi/ESP-NOW，因此能够在该合宙板上运行
- Arduino-ESP32 core：
  - `espnow_c3_enc6`：`3.3.2-cn`（ESP-IDF 5.5）
  - 早期 `espnow_c3_node` / `enc4`：`2.0.10-cn`（ESP-IDF 4.4）
  - `archive/` 中 `enc5` 起适配 core 3.x 回调签名
- Flash 参数（实测）：4MB、`dio`、80MHz，app 偏移 `0x10000`
- 实测固定信道：`3`（2422 MHz）（可通过串口命令 `c <ch>` 或修改 peer channel 调整）

如果换成其他 ESP32-C3 开发板或非合宙 USB-UART 板，请按实际板型修改 `CDCOnBoot`、Flash Size/Mode、分区和 bootloader；不能直接照搬合宙板的烧录参数。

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

## 烧录注意事项（合宙 ESP32-C3 核心板实测）

- 该合宙测试板上，arduino-cli 新生成的 ESP32-C3 bootloader 会出现 ROM/bootloader 复位循环；实测必须继续使用旧的 bootloader + 旧 4MB 分区表 + `boot_app0.bin`，再 app-only 写入 `0x10000`（本仓库未包含这些二进制，仅记录参数；请从你本机 Arduino core 包/旧构建中获取）。
- 通用 app-only 烧录流程（串口按实际修改）：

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
