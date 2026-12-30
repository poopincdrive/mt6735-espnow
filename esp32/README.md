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

## 编译环境

- 开发板：ESP32-C3（4MB Flash，USB CDC On Boot）
- 当前 `espnow_c3_enc6`：
  - Arduino-ESP32 core `3.3.2-cn`（ESP-IDF 5.5）
  - FQBN：`esp32:esp32:esp32c3:CDCOnBoot=cdc`
- `archive/` 中的早期版本使用过 core `2.0.10` / `3.x`，具体按版本适配情况选择；核心差异是 ESP-IDF 5.x 的 ESP-NOW 回调签名和 v2 长包支持。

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

## 烧录注意事项

- 某些 arduino-cli 新生成的 ESP32-C3 bootloader 会进入启动复位循环；项目测试时使用已验证的旧 bootloader 与 4MB 分区表（本仓库未包含二进制）。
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
