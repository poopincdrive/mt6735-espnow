# 原版 MT6735 WiFi 固件能力分析

分析对象：MT6735M 设备原厂 WiFi 固件 `WIFI_RAM_CODE_6735`（未打任何 BSS2 / 双 AP / ESP-NOW 补丁）。

- 文件大小：`427232` bytes
- MD5：`f6557145af2103d442ee75d3b359bb3c`
- 容器：`MTKW`，CRC32（offset 4）= `0x0af63156`（覆盖 `file[8:]`）
- 明文 build 信息：`Build Time: Date:Jun  3 2016 Time:10:35:02`
- 明文平台字符串：`A-Die MT6625L`
- 解密/校验流程见 [README](../README.md) 的“从设备 N9 ROM 获取 WiFi 固件解密 key（完整复现流程）”。
- 参考仓库：<https://github.com/orangepi-xunlong/OrangePi4G-iot_external> 的 `firmware/WIFI_RAM_CODE_6735`。注意该仓库当前文件是另一版 MT6735 构建（大小 `408464`、md5 `33a4ff3aeb42f82cd1521820f1249f8d`，同 key 可解密但 section/md5 不同）；本文分析对象是本设备备份的 stock 固件（大小 `427232`、md5 `f6557145af2103d442ee75d3b359bb3c`）。

> 说明：本分析来自对原版固件解密明文的静态分析（字符串、section 布局、已有反汇编/内存调试记录）以及原版固件实机兼容性测试。  
> 本文统一称测试设备为 **MT6735 设备**（MT6735M + MT6625L 的 4G 便携 WiFi 设备）；历史日志、旧源码标识或早期笔记中出现的 “WOO” 只是该设备的早期内部代号，指的就是 MT6735 设备。  
> “固件里有代码路径/字符串”不等于“当前 mainline 驱动和用户态已经暴露或验证”，下文会明确区分。

## 1. 结论摘要

1. 这是一份 **2016 年、Wi-Fi 4（802.11n）时代的单射频 WiFi/BT 共存固件**，面向 AIS（普通 STA/AP）和 P2P 两类网络，原生支持 WPA/WPA2 时代的 RSN、WMM/QoS、AMPDU/Block Ack、扫描/PNO、省电/UAPSD/WOW 等功能。
2. 原版固件设计上只有 **AIS (nettype 0) + P2P (nettype 1)** 两个可用于普通 STA/AP 的 BSS 上下文；第三个上下文 nettype 2 是 MTK legacy **BOW（Bluetooth-over-WiFi）** 专用槽位，不是通用第三 AP。
3. 原版固件的多 BSS 并发能力有限：
   - AIS + P2P 两个 AP 同时 beacon 时默认都走 queue 7，会互相冲突；
   - 两个 STA 连接同一个 AP BSSID 时，固件只按 TA 查 STA_REC / 按 MAC 查 key，RX 和 key 都会落到错误 STA_REC；
   - nettype 2 作为普通 AP 会触发 BOW 专用 +6 字节 header、NULL STA_REC assert、无 TBTT beacon、CNM GO absence 误判等问题。
   因此双 AP、三 BSS、同 AP 双 STA、BSS2 WPA2 AP 都需要固件补丁，不能靠原版固件直接实现。
4. 安全能力方面，原版固件具备 RSN/4-way/EAPOL、CCMP/TKIP/WEP（以及 WAPI 相关代码路径）、PMF/BIP 等；**未发现 WPA3/SAE/OWE/GCMP、802.11ac(VHT)/HE、MU-MIMO/Beamforming、Mesh 等新特性实现证据**。
5. ESP-NOW 不是原版固件的原生一等公民，只是复用 802.11 vendor-specific Action 帧路径：
   - 明文 ESP-NOW v1/v2 在驱动补丁配合下可双向工作（使用原版固件即可）；
   - MT6735 设备 → ESP32 的 CCMP 加密单播可工作；
   - ESP32 → MT6735 设备的加密 Protected Action 帧会在原版固件层被 category/PN0 过滤，可靠性很低（实测 9/30），需要额外固件/ROM 补丁。
6. 原版固件 + clean6 驱动本次仅复测了**基本 AIS STA 关联和 ping**（通过）；其余高级角色/并发的实测记录来自带补丁固件，详见第 6 节能力矩阵。

## 2. 固件容器与加载布局

原版 `WIFI_RAM_CODE_6735` 是 4 段连续链式 AES 加密的 `MTKW` 容器；解密后得到 427152 字节明文载荷：

| section | 文件偏移 | 明文长度 | 加载地址 | 作用 |
|---|---:|---:|---:|---|
| 0 | `0x50` | `0x2070` (8304) | `0x0006a000` | 启动/下载辅助段 |
| 1 | `0x20c0` | `0x4650` (18000) | `0x0209f800` | 全局数据/配置段 |
| 2 | `0x6710` | `0x48450` (296016) | `0xf0006000` | 主代码段 |
| 3 | `0x4eb60` | `0x19980` (104832) | `0xf0054400` | 扩展代码/数据段 |

固件运行在 MT6735 SoC 内部的 CONNSYS（Andes N9 架构）MCU 上，依赖该 SoC 的 ROM 函数、N9 地址空间和外设映射；MT6625L 只是外围 RF/companion 芯片。因此同一份 6735 固件可用于 MT6735 家族，但不能拿 MT6755 等其他 SoC 的 `WIFI_RAM_CODE_*` 混用。

## 3. 原生功能清单（静态证据）

从解密明文的 `wifi/...` 源文件字符串和功能日志字符串可确认以下模块已编进原版固件：

| 能力类别 | 固件内证据（字符串/源文件） | 原版固件能力说明 |
|---|---|---|
| AIS STA/AP | `wifi/mgmt/bss.c`、`wifi/mgmt/cnm.c`、`wifi/mgmt/scan.c`、`wifi/mgmt/privacy.c`、`<AIS>` 日志 | 普通 STA/AP 主路径；nettype 0 |
| P2P GO/GC | `wifi/mgmt/p2p_fsm.c`、`<P2P>`、`P2P GO` 相关日志、`secCmdP2PDisconnect` | Wi-Fi Direct/P2P 角色发现、连接、GO 省电等；nettype 1 |
| BOW（Bluetooth-over-WiFi） | `BOW AbsReq`、`BOW management data frame (Drop Pkt)`、`Cancel BOW AbsReq Handle` | nettype 2 原本是 BOW 专用，不是普通 AP |
| RSN/WPA2 | `<RSN>` 日志、`PMF Protected Mgmt Frame`、`Add BIP Key`、`TKIP MSDU Decapsulate`、`1x`/`EAPOL` 相关流程、`Change wapi key index` | WPA/WPA2 4-way、组播/单播密钥、CCMP/TKIP/WEP；另有 WAPI 代码痕迹；含 PMF/BIP 路径 |
| WMM/QoS | `mqmCmdUpdateWmmParms`、`mqmUpdateHwEdcaParameters`、`WMM PS`、`UAPSD` | WMM EDCA、省电、UAPSD 支持 |
| 802.11n/Block Ack | `ADDBA_REQ/RSP`、`DELBA`、`BAR`、`AMPDU`、`BA Entry`、`Short GI`、`40M` | 802.11n HT、AMPDU/Block Ack、20/40MHz、Short GI 路径 |
| 扫描/省电扫描 | `wifi/mgmt/scan.c`、`scan_fsm.c`、`GSCAN`、`PNO`、`NLO`、`batch`、`BATCH bucket` | 普通扫描、PNO、GSCAN bucket、NLO（具体是否暴露取决于驱动/固件命令） |
| 省电/WOW | `<PM>`、`Power save profile - FAST mode`、`[WOW]`、`Magic Packet`、`ARP offload` | 省电模式、WOW 魔法包、ARP offload |
| TDLS | `wifi/mgmt/tdls.c`、大量 `<tdls_setup>`/`<tdls_ps>` 日志、PTI、通道切换 | 固件内 TDLS 代码完整，但当前 mainline 移植未接入/未验证 |
| RRM/无线测量 | `wifi/mgmt/rrm_measure.c`、`rrmCmdSetRrmCapability`、channel load/ANPI 日志 | 802.11k 类 RRM 测量代码存在，当前移植未验证 |
| 漫游/速率控制 | `roaming_fsm.c`、`roam`/`fast roaming` 日志、`wifi/mgmt/rate.c`、`rate.c` | 漫游、快速漫游辅助、速率控制 |
| LTE/BT 共存 | `<IDC>` 大量日志（LTE band safe channel bitmap、ACS）、`<BCM>` 动态 BA、BT profile、2.4G/BT 共存 | LTE/WiFi 共存保护、BT/WiFi 共存调度 |
| 厂商 Action 帧 | `<RXM> Enter rxmProcessActionFrame()`、`rxmProcessVendorSpecificAction()` | 可作为 ESP-NOW 等 vendor Action 帧的收发基础 |
| 监控/调试 | SnifferDBG、EasyDbg、WMT 调试、assert 日志（`wifi/mgmt/txm.c` 等） | 调试能力存在；也说明固件对非法状态会直接 assert/挂死 |

固件内可确认的源文件/模块（节选）：

```text
wifi/Service/wifi_init.c, wifi_var.c
wifi/mgmt/bcm.c, bss.c, cnm.c, cnm_mem.c, cnm_timer.c
wifi/mgmt/hem.c, hem_cmd.c, hem_mbox.c, hem_pwr.c
wifi/mgmt/idc_fsm.c, mqm.c, p2p_fsm.c, pm_timer.c, privacy.c
wifi/mgmt/pwr_apsd.c, pwr_mgt_fsm.c, rate.c, rlm.c, rlm_ar.c
wifi/mgmt/rlm_domain.c, rlm_protection.c, rlm_statistics.c
wifi/mgmt/rrm_measure.c, rxm.c, scan.c, scan_fsm.c, stats.c
wifi/mgmt/tdls.c, txm.c
wifi/nic/nic.c, nic_dma.c, nic_pm.c, nic_privacy.c
wifi/mgmt/mt6571/hem_efuse.c, rlm_phy.c, rlm_sensor.c, rlm_test.c
wifi/mgmt/mt6571/rlm_txpwr.c, roaming_fsm.c
```

## 4. 多 BSS/并发能力与原始限制

### 4.1 三个 BSS 表项，但只有前两个是普通 BSS

原版固件的全局 BSS 表 `g_fw_bss_table`（`0x0209fa30`）有 3 个指针：

- index 0：AIS（`nettype 0`）
- index 1：P2P（`nettype 1`）
- index 2：BOW（`nettype 2`，legacy Bluetooth-over-WiFi）

nettype 2 在原版固件中有多处 BOW 专用假设：

- `fw_tx_build_80211_header` 对 nettype 2 会走 legacy BOW 的“额外 +6 字节 header”逻辑，普通 AP 数据帧会在 802.11 header 与 LLC/SNAP 之间多出 6 字节；
- nettype 2 的 `STA_REC == NULL`（广播/组播）路径会在 `txm.c:0xd6b` 和 `txm.c:0x1972` 触发 assert；
- 固件 TBTT 周期 beacon 只覆盖 nettype 0/1，没有 nettype 2 的普通 AP beacon 分支；
- CNM 的 P2P GO absence 调度会把 nettype 2 误当 P2P AP 处理；
- 原版 `fw_bss_init_all` 给 BSS0=0、BSS1/BSS2 都分配 1，BSS2 启动时会发生硬件 BSS slot 冲突。

因此 **原版固件只有 2 个普通 BSS 能力（AIS+P2P）**；第三 BSS 需要 qosfix 系列补丁重新初始化并修正 BOW 假设，不能把 nettype 2 当“原生第三个 AP”使用。

### 4.2 硬件/固件资源上限

- STA_REC 表：`CFG_STA_REC_NUM = 20`，AID 1..20，多个 BSS 共享这 20 个 STA_REC。
- 硬件 BSSID match slot：ROM HAL `_14d90`/`0x16944` 仅提供 0..1 两个 BSSID slot；own-MAC 设置 `_14d98`/`0x169ac` 支持 0..2。BSS2 只能借用 own-MAC slot2，长期仍受该硬件限制约束。
- 单射频/单信道：同一时刻所有 BSS 工作在同一个信道（single-channel/MCC 约束）；三 BSS 场景下 BSS2 AP 必须与外部 AP 同信道，否则会触发固件无响应/WMT timeout。
- 同一 STA_REC 表下，AP 模式总客户端数受 20 个 STA_REC 限制，而不是每个 BSS 各有 20 个。

### 4.3 并发场景的具体限制

1. **AIS+P2P 双 AP beacon 冲突**
   - 原版 `FUN_ram_f00134b0` 中 FC `0x80` 的 beacon 对 AIS/P2P 都默认走 queue 7（`else -> q7`，只有 `nettype==2` 才走 q4）。
   - 空口实测：两个 AP 同时启动时只有 P2P SSID 可见；AIS 的 enqueue/TXD/frame 都还在，但 queue 7 在双 BSS 下冲突。
   - 解决：需要 qosfix beacon queue 重映射（最终方案 AIS → q4、P2P → q12、BSS2 → q5）。

2. **同 AP 双 STA 不支持**
   - 原版 `rxmLookupStaRecIndexFromTA()` / `FUN_ram_f002f3e4()` 只按 TA（AP BSSID）查找 STA_REC，返回第一个匹配项；
   - `privacy.c` 的 ADD/REMOVE_KEY 也只按 key MAC 查 STA_REC，不区分 nettype；
   - 两个 STA（AIS `wlan0` + P2P `p2psta`）连同一个 AP BSSID 时，第二个 STA 的 auth/assoc/EAPOL 和 key 安装都会落到错误的 STA_REC。
   - 解决：需要 qosfix18 的 `lookup_rx`（先按 RA 匹配 BSS own MAC 得 nettype，再按 TA+nettype 找 STA_REC）和 `lookup_key`（按 nettype+peer MAC 找 STA_REC）。

3. **P2P STA 约 30 秒断开**
   - 这是固件 BSS+0x190 的 30 秒 connect-timeout 定时器（回调 `f0018aa8`，超时发 `EVENT_ID_BSS_BEACON_TIMEOUT` reason=2）与驱动配合问题；
   - 原版固件下驱动若未在 P2P join complete / beacon 时调用 PM connected 指示，定时器不取消，就会 30 秒断开；
   - 该问题可由驱动 clean6 修复（P2P join complete 调 `nicPmIndicateBssConnected(P2P)`，并在 legacy AP beacon 分支补 PM 指示），不需要改这块固件逻辑。

4. **BOW/nettype 2 不能直接当 AP**
   - 上述 +6 字节 header、NULL STA_REC assert、无 TBTT beacon、CNM GO absence、BSS slot 冲突、STA_REC 释放泄漏、group key 清理缺失等问题，均需固件补丁逐一修复。

## 5. 安全与加解密能力

### 5.1 空口安全

- 原版固件包含完整 RSN/802.11i 状态机：`wifi/mgmt/privacy.c`、`nic_privacy.c`、`wifi/mgmt/rlm_protection.c`、`pmf`/BIP 相关字符串。
- 支持的加密算法代码路径：WEP、TKIP、CCMP、WAPI（字符串）；PMF 管理帧保护/BIP。
- 未发现 WPA3/SAE/OWE/GCMP、802.11ac(VHT)/HE、MU-MIMO/Beamforming、Mesh 等代码/字符串证据。按 2016 年 MT6625L/MT6735 平台定位，应将其视为 **Wi-Fi 4 (802.11n) + WPA2 时代**固件。
- 本次实测的 AP 场景（AIS/P2P/BSS2）使用 WPA2-PSK/CCMP 4-way + group key 流程，相关密钥安装均走原版固件 privacy/WTABLE 路径；BSS2 场景是在原版路径上补了 nettype2/group key 路由后验证的。

### 5.2 固件文件下载加密（与空口安全无关）

- 原版固件文件本身是 `MTKW` + 4 段链式 AES 加密；正常下载时 `u4DataMode` 的 bit0（ENCRYPTION_MODE）必须置位，ROM 会用 N9 静态 key table 的 slot0 解密。
- 密钥不在 AP efuse/NVRAM，也不在固件文件里，而在 N9 ROM 的 `0x02090644` 静态表；提取/验证方法见 README。
- 直接喂纯明文 `WIFI_RAM_CODE_6735` 不能走加密下载路径；修改固件后必须按连续链式公式重新加密并更新 CRC32，或另行走明文下载旁路。

## 6. ESP-NOW / Vendor Action 帧能力

原版固件不是为 ESP-NOW 设计的，但 802.11 vendor-specific Action 帧的管理帧通路存在：

- `<RXM> Enter rxmProcessActionFrame()`、`rxmProcessVendorSpecificAction()` 证明固件能解析/分发 Action 帧；
- 但驱动侧还需要额外补丁：
  1. `net/wireless/mlme.c`：允许未连接的 STA/P2P_CLIENT 发送 vendor Action 和 Protected Action；
  2. `nic_rx.c`：分发 Action No Ack (`0xE0`) 类型，并把带 CCMP 的受保护 Action 原始帧交给 cfg80211；
  3. `gl_init.c`/`gl_p2p.c`/`gl_*_cfg80211.c`：注册 Action/Action No Ack 的 mgmt frame filter；
  4. ROC 信道处理、AP 直接删除的 CONNSYS 复位修复等驱动修复。

原版固件下的 ESP-NOW 实测结论：

| 场景 | 结果 | 原因 |
|---|---|---|
| 明文 v1/v2（Action / Action No Ack）双向 | 通过（配驱动补丁） | 原版固件管理帧通路可用 |
| MT6735 设备 → ESP32 CCMP 加密单播 | 通过 | 发送方向由驱动构造 Protected Action，固件按普通管理帧发出 |
| ESP32 → MT6735 设备 CCMP 加密单播 | 不可靠（实测 9/30） | 原版固件把 Protected Action 帧偏移 24 的 CCMP PN0 当成 Action category 做白名单过滤；PN0 不在白名单（实测含 1,2,4,5,6,7,8,10,17,127）即丢弃 |
| 完整双向加密 ESP-NOW | 需要额外固件/ROM 补丁 | 需要绕过或修正固件的 category/PN0 过滤位置；原版固件不能稳定做到 |

因此：**原版固件 + 驱动补丁可以完成明文 ESP-NOW 和 MT6735 设备→ESP32 加密，但不能完成可靠的 ESP32→MT6735 设备加密 ESP-NOW**。最低限度完整 ESP-NOW 补丁清单见 [ESPNOW_MIN_PATCHES.md](ESPNOW_MIN_PATCHES.md)，当前固件改造见 [FIRMWARE_MODIFICATIONS.md](FIRMWARE_MODIFICATIONS.md)。

## 7. 原版固件能力矩阵（含实测边界）

| 场景 | 原版固件固有能力 | 原版固件 + clean6 驱动实测 | 备注/需要条件 |
|---|---|---|---|
| 基本 AIS STA 关联 + ping | 原生支持 | **通过**（wlan0 连接，ping 4/4） | 原版固件向后兼容 clean6 驱动 |
| AIS AP / P2P GO 单个 AP | 固件有 AIS/P2P AP 控制路径 | 本次未单独用 stock 固件复测 | 单 AP 2.4G/5G 在带补丁 bring-up 固件上验证过 |
| P2P STA / GC 连接 legacy AP | 固件有 P2P STA 路径，但有 30s timeout 机制 | 需 clean6 驱动 PM 修复；本次未单独用 stock 固件复测 | 不改固件即可修驱动侧问题 |
| AIS + P2P 双 AP 并发 | 默认 beacon 都走 q7，空口冲突 | 不可直接使用 | 需 beacon queue 重映射补丁 |
| 第三 BSS / BSS2 AP | nettype 2 是 BOW 专用，不是普通 AP | 不可直接使用 | 需 qosfix 系列固件补丁 + 驱动支持 |
| 三 BSS：AIS STA + P2P STA + BSS2 AP | 原版不支持 | 不可直接使用 | 需 qosfix18 + clean6（已另证） |
| 同 AP 双 STA（同一 BSSID） | 只按 TA 查 STA_REC，不支持 | 不可直接使用 | 需 qosfix18 `lookup_rx`/`lookup_key` |
| BSS2 WPA2/CCMP AP | 原版 BOW 路径不适用于普通 AP | 不可直接使用 | 需 qosfix9+ 及 group key 路由补丁 |
| 明文 ESP-NOW v1/v2 双向 | Action 帧路径存在 | 配驱动补丁通过 | 原版固件可保留 |
| MT6735 设备 → ESP32 加密 ESP-NOW | 发送路径可用 | 配驱动补丁通过 | 原版固件可保留 |
| ESP32 → MT6735 设备加密 ESP-NOW | 被 category/PN0 过滤 | 不可靠（9/30） | 需固件/ROM 补丁 |
| TDLS / RRM / GSCAN / NLO / WOW / ARP offload | 固件代码/字符串存在 | 当前 mainline 移植未验证 | 驱动/固件命令未接入或未启用 |
| WPA3 / SAE / OWE / 802.11ac / 802.11ax | 未发现实现证据 | 不支持 | 按原版固件能力边界处理 |
| 5G 频段 | 固件含频段/信道管理代码 | stock 未单独复测 | 5G ch36 在带补丁双 AP bring-up 中验证过 |

## 8. 对固件修改/复现的启示

1. **先区分“原版能力”和“补丁新增能力”**：原版固件是 AIS+P2P 双 BSS、WPA2/WMM/802.11n 的成熟量产固件；BSS2 AP、三 BSS 并发、同 AP 双 STA、完整加密 ESP-NOW 都是后期补丁能力，不应回写成原版已有功能。
2. **原版固件适合作为基础的功能验证**：如果只需要单 STA 上网，stock 固件 + 当前 clean6 驱动即可；不需要 BSS2/qosfix18 补丁。
3. **需要三 BSS 或加密 ESP-NOW 时**：必须清楚补丁改了哪些原版假设（BSS slot、beacon queue、STA_REC 查找、key 查找、nettype2 BOW 逻辑、Action category 过滤），并在打包/部署时把固件和驱动成对管理。
4. **资源边界**：20 个 STA_REC、2 个硬件 BSSID slot、单射频同信道、20 个 AID 是所有上层功能共享的硬约束；设计多 AP/多 STA 场景时需先满足这些约束。

## 9. 复现方法（只依赖解密后的明文）

按 README 第 5 节从原版 `WIFI_RAM_CODE_6735` 解出 `plain_sections/sec0_plain.bin`~`sec3_plain.bin` 后，可复现本文档的字符串证据：

```bash
strings -n 5 plain_sections/sec0_plain.bin \
              plain_sections/sec1_plain.bin \
              plain_sections/sec2_plain.bin \
              plain_sections/sec3_plain.bin > fw_strings.txt

grep -nE 'Build Time|A-Die|wifi/mgmt/|wifi/Service/' fw_strings.txt | head -80
grep -niE 'RSN|PMF|BIP|TKIP|WAPI|P2P|BOW|TDLS|UAPSD|WMM|ADDBA|AMPDU|GSCAN|PNO|NLO|WOW|RRM|IDC|BCM' fw_strings.txt | head -120
```

按 `Build Time`、`A-Die`、`wifi/mgmt/tdls.c`、`wifi/mgmt/rrm_measure.c`、`rxmProcessActionFrame` 等特征可确认解密明文就是原版 stock 固件。

> 源码树不包含 stock 固件二进制、补丁固件或运行时 dump；本文分析的 stock 固件、提取出的明文固件、qosfix18 补丁固件及反编译产物已打包在 [Release fw-re-20270103](https://github.com/poopincdrive/mt6735-espnow/releases/tag/fw-re-20270103)，也可使用自己设备备份的原机固件（md5 `f6557145af2103d442ee75d3b359bb3c`）按 README 流程本地解密/验证。二进制 artifact 不适用仓库脚本/文档的 MIT 许可。
