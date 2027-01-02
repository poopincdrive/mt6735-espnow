# 运行完整 ESP-NOW 的最低限度补丁说明

目标场景：MT6735 设备（`wlan_gen2` + `WIFI_RAM_CODE_6735`）与 ESP32-C3 之间运行完整的 ESP-NOW：

- v1/v2，支持 250B 以上分片重组；
- 明文 Action / Action No Ack 双向；
- CCMP 加密单播双向（PMK + per-peer LMK）；
- AP 模式 / STA 未连接 ROC 发送；
- 多 peer LMK 轮换、PN 递增与防重放；
- AP 接口直接删除不触发 CONNSYS 复位（可选稳定性补丁）。

下面区分“必须改动”“可选改动”和“不是补丁但必须配套的组件”。

> **驱动补丁说明**：`wlan_gen2` 的 mainline 移植只在 <https://github.com/poopincdrive/mt6735-4gdoogle> 维护；该仓库当前 commit `f6e71854c6f667b9fca3b6ec095dade9c809b7a3` 已经包含下面列出的全部 ESP-NOW/AP 改动以及 clean6，不需要再单独应用补丁。3.18 内核的旧 WiFi 驱动 API/代码结构不同，这些改动也不适用于 3.18 树。本仓库不再单独存放/维护 `patches/kernel/0001~0004` 文件，下面仅说明“为什么需要这些改动”，供审计和理解驱动行为。

## 1. 最低改动集合总表

| 层 | 改动（已在 `mt6735-4gdoogle` 驱动树中） | 是否必须 | 作用 |
|---|---|---|---|
| cfg80211 | `net/wireless/mlme.c` 放行配置（原历史补丁 0001） | **必须** | 允许未连接的 STA/P2P_CLIENT 发送 vendor Action 和 Protected Action（加密 ESP-NOW 帧 offset 24 是 CCMP PN0，不是 category，原 `mlme.c` 会拒绝）；使用 `mt6735-4gdoogle` 构建的 `cfg80211.ko` 已包含 |
| wlan_gen2 驱动 | RX 通路（原历史补丁 0002） | **必须** | 默认 mgmt stype 注册 Action No Ack (`0xE0`)；`nic_rx.c` 分发 `0xE0`、对 Protected Action 跳过明文 category 解析并转交 cfg80211；mgmt filter 映射 |
| wlan_gen2 驱动 | ROC 信道处理（原历史补丁 0003） | **必须**（需要 ROC / 未连接发送时） | 修复 unconnected ESP-NOW TX 的 ROC：已有 ROC 返回 `-EBUSY`、清零请求、`eSco=CHNL_EXT_SCN`、ROC ready/expired 使用事件自带信道并判空 |
| WiFi 固件 | Protected Action RX bypass hook（`f004de80` + `f00670cc` 指针） | **完整加密双向必须** | 绕开原版固件把 Protected Action 帧 offset 24 的 PN0 当 Action category 做白名单过滤的问题；解决 `ESP32 → MT6735` 加密帧大量丢失；已包含在 qosfix18 release 固件 |
| wlan_gen2 驱动 | AP 删除稳定性（原历史补丁 0004） | 可选/建议（已包含） | 串行化 AP stop 与 P2P teardown，修复直接 `iw dev ap0 del` 触发 TX DMA timeout + CONNSYS whole-chip reset；先 `ap stop` 再删可规避，不属于 ESP-NOW 协议本身 |
| 用户态 | `src/espnow_sec.c` | 完整功能必须 | 实现 ESP-NOW CCMP、v1/v2 解析/重组、PMK+LMK、PN 状态、64 位防重放窗口；仅靠 `espnow_tx`/`espnow_exact` 不能完成加密接收 |
| ESP32-C3 | `esp32/espnow_c3_enc6/espnow_c3_enc6.ino` + Arduino-ESP32 core 3.3.2 | 完整 v2/长包必须 | core 2.0.10 对加密 v2 只回传首片；3.3.2 才能完整处理 240/300/800/1470B 长包；板型 `AirM2M_CORE_ESP32C3`；FQBN 带 `:CDCOnBoot=cdc` |

> 使用方式：直接拉取 `mt6735-4gdoogle` commit `f6e71854c6f667b9fca3b6ec095dade9c809b7a3` 构建/部署配套的 `cfg80211.ko` 和 `wlan_gen2.ko` 即可，不需要在本仓库找补丁文件，也不要把这些改动硬套到 3.18 内核。

## 2. 驱动侧改动说明（仅供审计，不需要应用补丁）

### 2.1 cfg80211 放行未连接 Action（原 0001）

修改文件：`net/wireless/mlme.c`。

- 放宽 `cfg80211_mlme_mgmt_tx()` 对未连接 STA/P2P_CLIENT 的检查；
- 允许 category `0x7f` 的 vendor-specific Action；
- 允许 `IEEE80211_FCTL_PROTECTED` 的 Protected Action（加密 ESP-NOW 必需）。

该改动位于 `cfg80211`，所以驱动仓库必须同时提供/构建配套的 `cfg80211.ko`（若内核内置则重编内核），只替换 `wlan_gen2.ko` 不够。

### 2.2 wlan_gen2 RX 通路（原 0002）

修改文件：

- `os/linux/gl_init.c`、`os/linux/gl_p2p.c`：`mgmt_stypes[].rx` 增加 Action No Ack（`BIT(0x00E0 >> 4)`）；
- `os/linux/gl_cfg80211.c`、`os/linux/gl_p2p_cfg80211.c`：`update_mgmt_frame_registrations()` 把 `0xE0` 映射到 `PARAM_PACKET_FILTER_ACTION_FRAME`；
- `nic/nic_rx.c`：RX subtype `1110` → `nicRxProcessActionFrame`；对带 `MASK_FC_PROTECTED_FRAME` 的帧跳过明文 category 解析，按 network index 交给 `aisFuncValidateRxActionFrame()` / `p2pFuncValidateRxActionFrame()`；
- `os/linux/gl_kal.c`：mgmt RX trace 增加 Action No Ack 名称。

### 2.3 未连接 STA 的 ROC 信道处理（原 0003）

修改文件：

- `os/linux/gl_cfg80211.c`：已有 ROC 时返回 `-EBUSY`；`kalMemZero()` 清空请求；`eSco = CHNL_EXT_SCN`；
- `os/linux/gl_p2p_cfg80211.c`：清空 P2P ROC 请求；
- `os/linux/gl_kal.c`：`kalReadyOnChannel()` / `kalRemainOnChannelExpired()` 使用 ROC 事件信道（不再覆盖为 AIS 当前信道），并检查 channel 指针是否为空。

### 2.4 AP 删除稳定性（原 0004，可选）

修改文件：`p2p_fsm.c/.h`、`gl_p2p.c`、`gl_kal.c`、`p2p_func.c`。

- `p2pFsmWaitApStopped()` 等待 stop_ap 完成；
- mgmt frame filter 更新与 `p2pRemove()` 串行化/判空；
- 避免直接删除运行中 `ap0` 触发 `TX DMA Timeout` → `CONNSYS whole-chip reset`、UAF Oops。

不删除运行中的 AP 时可以不依赖这个改动；生产环境建议使用包含它的驱动仓库版本。

## 3. 固件最低补丁：Protected Action bypass hook

### 3.1 为什么需要

原版 `WIFI_RAM_CODE_6735` 在 RX Action 分发路径会把帧偏移 24 当作 Action category 过滤/解析。对加密 ESP-NOW（Protected Action）帧，偏移 24 实际是 CCMP header 的 `PN0`：

- 实测原版固件只放行一部分 PN0（通过集合包含 `1,2,4,5,6,7,8,10,17,127` 等）；
- `ESP32 → MT6735` 加密单播 30 帧只到 9 帧；
- 仅改驱动/用户态无法修复，因为帧在到达 host HIF 前已经被固件丢弃；
- 方向 `MT6735 → ESP32` 不受该过滤影响。

### 3.2 最小 hook 组成

目标固件：stock `WIFI_RAM_CODE_6735`（md5 `f6557145af2103d442ee75d3b359bb3c`）。

1. 在 `FUN_ram_f004db48` 开头仅调试使用的区域 `0xf004de80..0xf004df66` 放入 Protected Action 判断 handler；
2. 在 `0xf004de7c` 放一条跳转，跳过该调试块直接到真实尾部 `0xf004df66`（保护 WTABLE/key 安装尾部 `f004df66..f004dfd5`）；
3. 把 sec3 数据表 `0xf00670cc` 的 Action dispatch 指针从 `0xf002faac`（原 `rxmProcessActionFrame`）改为 `0xf004de80`。

handler 汇编（NDS32，AArch64 无关）：

```asm
handler:
    lwi $r2, [$r0+#0x14]       ; frame buffer / descriptor
    lbi $r3, [$r2+#1]          ; Frame Control byte 1
    andi $r3, $r3, #0x40       ; Protected bit
    beqz $r3, original         ; 非保护帧走原逻辑
    sethi $r0, #0xc0
    ori $r0, $r0, #0x1         ; 返回“不处理”状态，交给 host 侧
    ret5 $lp
original:
    sethi $r15, #0xf002f
    ori $r15, $r15, #0xaac     ; 原始 rxmProcessActionFrame
    jr $r15
```

说明：handler 判断 Protected bit 后直接返回未处理状态，避免原 `rxmProcessActionFrame` 把 `PN0` 当 category 解析/过滤；非保护 Action 帧保持原路径。

### 3.3 当前可用固件与旧实验固件

- **推荐**：直接使用 [Release fw-re-20270103](https://github.com/poopincdrive/mt6735-espnow/releases/tag/fw-re-20270103) 中的 `WIFI_RAM_CODE_6735_dualap_bss2init_qosfix18.bin`（md5 `ecfbf5cebc2bd66f7f415da9b4ab695b`）。该固件已包含上述 relocated handler（`f004de80`）、`f004de7c` 跳转和 `f00670cc` 指针修改，同时包含 BSS2/三 BSS 补丁。
- **不要使用**早期的 `WIFI_RAM_CODE_6735_espnow_fix_aes.bin`（md5 `a7ea0556279d07545e47c1cbaf2704b5`）作为 WPA2/密钥场景的固件：它的 handler 放在 `0xf004df00`，与 `FUN_ram_f004db48` 的真实 key/WTABLE 安装尾部 `f004df66..f004dfd5` 重叠；这是 BSS2 开发中发现的，已在 qosfix4+ 迁移到 `f004de80`。
- ROM patch 路线（`rompatch_1_0_fix_espnow.bin`，把 handler 放 `0x6c200` 并在启动时写 `f00670cc`）只作为早期实验记录，使用当前 qosfix18 时不需要改 `/system/etc/firmware/ROMv2_lm_patch_1_0_hdr.bin`。

### 3.4 验证状态

- 驱动/用户态侧已验证：明文 ESP-NOW v1/v2 双向、`MT6735 → ESP32` CCMP 加密单播、v2 240/300/800/1470B 长包、AP 模式加密收发、多 peer LMK/PMK 轮换、`espnow_sec` strict 防重放。
- 原版固件侧已定位：`ESP32 → MT6735` 加密帧被 category/PN0 过滤，30 帧约 9 帧到达。
- qosfix18 已集成 Protected Action bypass hook，但**尚未完成 qosfix18 上 `ESP32 → MT6735` 加密单播的 30/30 长测回归**。在把当前 release 固件定性为“完整双向加密 ESP-NOW 已验证”之前，需要按第 5 节重新做真机验证。

## 4. 不是补丁但必须配套的组件

### 4.1 用户态 `espnow_sec`

源码：`src/espnow_sec.c`（无 OpenSSL/libnl 依赖，约 51KB）。

构建：

```bash
# 主机自检
gcc -O2 -Wall -Wextra -o espnow_sec_host src/espnow_sec.c
./espnow_sec_host selftest
# 例如：
# SELFTEST AES key ok
# SELFTEST CCM v1 ok
# SELFTEST CCM v2 ok (nelem=2)
# SELFTEST replay ok
# SELFTEST PASS

# aarch64 设备静态二进制（需内核 uapi 头）
scripts/build_espnow_sec.sh <kernel-source-root>
```

`espnow_sec` 提供：

- RX：`espnow_sec rx -i <iface> -p <pmk> -k <mac>=<lmk>`，默认 64 位滑动窗口 strict 防重放；
- TX：`espnow_sec tx <iface> <freq_mhz> <da-mac> <payload> -p <pmk> -k <da>=<lmk> -V 1|2 -S <pn-state-file>`；
- 支持 v1/v2 解析、重组、CCMP、MIC 校验、每 peer LMK。

测试密钥请自行生成，不要使用仓库历史实验里的示例口令。

### 4.2 ESP32-C3

- sketch：`esp32/espnow_c3_enc6/espnow_c3_enc6.ino`
- board：`AirM2M_CORE_ESP32C3`，FQBN `esp32:esp32:AirM2M_CORE_ESP32C3:CDCOnBoot=cdc`（板载 Type-C 是原生 USB Serial/JTAG，必须启用 CDC On Boot 才能让应用 `Serial` 走 Type-C）
- Arduino-ESP32 core：`3.3.2`（v2 长包完整重组必需）
- 默认目标 MAC：`MTK_MAC = 00:0a:f5:90:53:43`，按实际设备修改

## 5. 最小验证流程

1. 确认驱动版本：使用 `mt6735-4gdoogle` 配套的 `cfg80211.ko`（含未连接 Action 放行）和 `wlan_gen2.ko`（含 Action No Ack/Protected Action RX、ROC 处理，以及已包含的 AP 删除稳定性修复）；设备模块成对替换并重启/重载。
2. 确认固件：当前 release `qosfix18` 或按第 3 节构建的带 hook 固件；确认 `wlan0` 正常 probe。
3. 设备启动 AP 接口（例如 `ap0`）或用未连接 `wlan0` 做 ROC；与 ESP32 固定同信道。
4. 运行 `espnow_sec selftest` 通过。
5. 双向测试：
   - 设备 `espnow_sec tx ap0 <freq> <esp32-mac> hello -p <pmk> -k <esp32-mac>=<lmk> -V 2 -S /tmp/pn.state`；
   - 设备 `espnow_sec rx -i ap0 -t 60 -p <pmk> -k <esp32-mac>=<lmk> -r strict`；
   - ESP32 `f/e` 配置加密 peer，`F/E` 只配置一次使 PN 正常递增；发送 30+ 帧统计到达率。
6. 重点记录：
   - 原版固件：`ESP32 → MT6735` 应复现约 9/30（白名单 PN0）；
   - qosfix18 + hook：目标应为连续 30/30 到达、MIC 正确、无 replay drop/错误帧；
   - `MT6735 → ESP32`：应保持 10/10；
   - dmesg 无 `WMT timeout`、Oops、CONNSYS reset。

如果 qosfix18 上第 6 步未达到 30/30，则说明 hook 还需要调整或尚未覆盖完整路径，不能把“固件 hook 已集成”当作“完整双向加密 ESP-NOW 已完成”。
