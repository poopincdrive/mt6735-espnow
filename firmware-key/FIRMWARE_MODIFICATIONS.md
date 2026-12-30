# 目前对 MT6735 WiFi 固件的改造清单

当前固件：`WIFI_RAM_CODE_6735_dualap_bss2init_qosfix17.bin`  
MD5：`3e8f9cbb5910ccd5fc35a4945dbf5207`  
基础固件：stock `WIFI_RAM_CODE_6735`，md5 `f6557145af2103d442ee75d3b359bb3c`  
配套驱动：`wlan_gen2.ko.bss2step2_clean6`，md5 `083a0d9496eabfb1e2fcd0c92e3faa96`（clean6）

> 所有修改都是在明文 section 上打补丁，再按 `C_i = AES_128_ECB_Decrypt(K, P_i) XOR P_{i-1}` 连续链式重新加密，并更新 `MTKW` 头 offset 4 的 CRC32。没有修改 AP efuse/NVRAM/RF 校准，也没有修改设备上的 `ROMv2_lm_patch_1_0_hdr.bin` ROM patch。

## 1. 改造目标

把原版只面向 **AIS + P2P 两个普通 BSS** 的 stock 固件，扩展为：

- 保留 AIS STA / AP、P2P GO/GC 主路径；
- 增加第三 BSS（nettype 2，BSS2）作为普通 AP；
- 支持三 BSS 同时在线：`AIS STA + P2P STA + BSS2 AP`；
- 支持两个 STA 连接同一个外部 AP BSSID；
- 支持 BSS2 WPA2/CCMP（含 group key 路径）；
- 集成 ESP-NOW Protected Action bypass hook（见 `ESPNOW_MIN_PATCHES.md`）；
- 修正双 AP / 三 BSS 下的 beacon queue 冲突。

## 2. 最终固件改造总览

| 类别 | 主要改动地址（加载地址） | 作用 |
|---|---|---|
| 容器重加密 | sec0~sec3 连续链式 AES + header CRC | 让修改后的固件仍能被 N9 ROM 加密下载路径接受 |
| ESP-NOW Protected Action hook | `0xf004de7c`、`0xf004de80`、`0xf00670cc` | 绕过固件把加密帧 CCMP PN0 当 Action category 过滤的问题；详细见 `ESPNOW_MIN_PATCHES.md` |
| AIS/P2P/BSS2 初始化与动态 desc | `0xf0016ec0`、`0xf0016f06`、`0xf004decc`、`0xf00098a6`、`0xf0009148`、`0xf0028d14`、`0xf004dea8`、`0xf0009156` | 初始化 BSS2 的 BSS/beacon desc/frame buffer；给 P2P/BSS2 分配独立 desc 和帧缓冲；补齐 AIS AP 字段与 BSS 选择 |
| 每 BSS 模板/构造器基址 | `0xf0031b16`、`0xf0044948`、`0xf00310ac`、`0xf0031050`、`0xf0031084`；hook `0xf000a15c`、`0xf0019d6a`、`0xf0019e32`、`0xf000a216`、`0xf001bcc2`、`0xf000a5c4`、`0xf000a796` | 把原来只区分 AIS/P2P 的模板、builder base、store/send/clear/power 路径统一成按 nettype 索引（模板基址 `0xf007d430 + (nettype << 8)`） |
| beacon queue 重映射 | `0xf0013560` → cave `0xf004df00` | 避免原版所有 beacon 挤在 queue 7：AIS → q4、P2P → q12、BSS2 → q5 |
| `set_bss_info` BSS2 AP 分支 | `0xf00099d4` → cave `0xf004df24` | 让 nettype2 的 AP 模式走公共 AP 尾部（HAL BSSID/own MAC 设置等） |
| BSS2 硬件 BSS/own-MAC slot | `0xf000b0f4`、`0xf000b0f8`、`0xf000b0fc`、`0xf000b616`、`0xf002e6ba`、`0xf004e046` | `fw_bss_init_all` 分配 BSS0=0 / BSS1=1 / BSS2=2；允许 `0x020202` id；绕过只支持 0..1 的 BSSID match HAL 断言，BSS2 使用 own-MAC slot 2 |
| BSS2 WTABLE/数据通路 | `0xf004d898`、`0xf004dd36`、`0xf001704e`、`0xf0017076`、`0xf004df40`、`0xf001702c`、`0xf0026bea`、`0xf0026c04`、`0xf004e044` | nettype2 的 key/WTABLE 映射；group key dispatch、广播保护标志、TX 查 group key entry；STA_REC 使用通用 WTABLE 范围，避开 legacy BOW 的 entry1 限制 |
| BSS2 AP TX 修正 | `0xf0028aba`、`0xf0028cc2` | 去掉 nettype2 legacy BOW 的 +6 字节额外 header；允许 `STA_REC == NULL` 的广播/组播帧走 AP FromDS header 分支，避免 `txm.c:0xd6b`/`0x1972` assert |
| CNM P2P GO absence 规避 | `0xf000bca8` 改为 `ret5` | 该函数硬编码 nettype1，BSS2 启动时会被误调用并破坏 P2P PM/NoA 状态；三 BSS 同信道场景不需要 GO absence |
| BSS2 group key 清理 | `0xf0017d1e` → cave `0xf0058000`；`0xf001cf72` → cave `0xf0058020` | DEL_KEY / BSS abort 时清理 BSS2 group-key 槽（`0x020a2e57`），避免 WPA2→open 热切换残留 protected/WTABLE 状态 |
| 同 AP 双 STA：RX lookup | `0xf00310fe` → cave `0xf0058060` | 不再只按 TA 查第一个 STA_REC：先按 RA 匹配 3 个 BSS own MAC（`bss+0x51`）得到 nettype，再按 TA+nettype 找 STA_REC；无法匹配时回退任意 nettype 的 TA 匹配 |
| 同 AP 双 STA：key lookup | `0xf0017a4e`、`0xf0017c54`、`0xf0017cb4` → cave `0xf0058200` | privacy ADD/REMOVE_KEY 按 key 命令中的 nettype（`peerAddr+6`）+ peer MAC 匹配 STA_REC，避免 P2P key 装到 AIS STA_REC |

## 3. 关键改造细节

### 3.1 BSS2（第三 BSS）从 BOW 槽位改造为普通 AP

原版固件中 nettype 2 是 MTK legacy BOW（Bluetooth-over-WiFi）专用槽位：

- 只有 BSS0=0、BSS1=1 的硬件 slot 分配，BSS2 会和 BSS1 冲突；
- BOW 数据帧会额外插入 6 字节 header；
- `STA_REC == NULL` 的广播/组播会走 `txm.c` assert；
- 没有 nettype2 的 TBTT 周期 beacon 路径；
- CNM GO absence 把 nettype2 误当 P2P。

qosfix17 的改造：

- `fw_bss_init_all` 给 BSS2 分配硬件 BSS/own-MAC index 2；
- 给 BSS2 独立 beacon desc `0xf007dc00` / frame buffer `0x203800`，P2P desc 移到 `0xf007db60` / `0x203000`；
- beacon 发送队列改为 AIS/Q4、P2P/Q12、BSS2/Q5；
- 去掉 BOW +6 字节 header，允许 NULL `STA_REC` 的 AP FromDS 广播/组播路径；
- BSS2 AP 走公共 `set_bss_info` 路径和 WPA2/group key 路径；
- 关闭会误伤 P2P 的 CNM GO absence 调度；
- group-key 删除/abort 时同步清理 BSS2 的 `0x020a2e57` 槽位。

### 3.2 AIS + P2P 双 AP beacon 冲突

原版 `FUN_ram_f00134b0` 中 beacon（FC `0x80`）对 AIS 和 P2P 默认都走 queue 7；两个 AP 同时 beacon 时空口只稳定看到一个 SSID。qosfix17 在 `0xf0013560` hook 到 `0xf004df00` 队列选择 cave，按 nettype 分配 Q4/Q12/Q5，解决双 AP/三 BSS 的 beacon 冲突。

### 3.3 同 AP 双 STA

原版：

- `rxmLookupStaRecIndexFromTA()` / `FUN_ram_f002f3e4()` 只按 TA（AP BSSID）找，返回第一个匹配项；
- `privacy.c` 的 ADD/REMOVE_KEY 只按 key MAC 查 STA_REC。

两个 STA（AIS `wlan0` + P2P `p2psta`）连接同一个 AP BSSID 时，第二个 STA 的 auth/assoc/EAPOL 和 key 安装会命中错误 STA_REC。qosfix17 增加：

- `lookup_rx` @ `0xf0058060`：RA 先匹配 BSS own MAC 得 nettype，再按 TA+nettype 匹配 STA_REC；
- `lookup_key` @ `0xf0058200`：按 nettype+peer MAC 匹配 STA_REC。

### 3.4 ESP-NOW hook（已集成，待最终完整双向加密复测）

qosfix17 包含 relocated ESP-NOW handler：

- `0xf004de7c` 跳过 `FUN_ram_f004db48` 调试块到真实尾部 `0xf004df66`；
- `0xf004de80` 放入 Protected Action 判断 handler；
- `0xf00670cc` Action dispatch 指针 `0xf002faac` → `0xf004de80`。

该 hook 针对的是原版固件把 Protected Action 帧 offset 24 的 CCMP PN0 当 Action category 过滤的问题。详细原理、最低驱动补丁和验证矩阵见 `ESPNOW_MIN_PATCHES.md`。

### 3.5 由驱动而不是固件修复的问题

以下问题没有改固件：

- **P2P STA 约 30 秒断开**：固件 BSS+0x190 的 30 秒 connect-timeout 定时器仍然存在；clean6 驱动在 P2P join complete 调 `nicPmIndicateBssConnected(P2P)`、并在 legacy AP beacon 分支补 PM 指示来取消该定时器。
- **AP 删除触发 CONNSYS reset**：由 `mt6735-4gdoogle` 驱动中的 AP 删除稳定性修复（`p2pFsmWaitApStopped()` 等）修复，不是固件改动。
- **WiFi 载荷加解密/下载密钥**：仍使用原版 N9 key table slot0；qosfix17 没有改静态 key table 或下载加密协议，只是改了固件文件内容并重新加密。

## 4. 未改动/不要混淆的部分

- 没有修改 `/system/etc/firmware/ROMv2_lm_patch_1_0_hdr.bin` 或 `ROMv2_lm_patch_1_1_hdr.bin`；设备上 ROM patch 保持原版。
- 没有修改 NVRAM、RF 校准、MAC 地址、原版 AIS STA 主路径、WPA2 4-way 核心状态机（只补了 BSS2 group key/WTABLE 路由）。
- 没有把早期实验性的固定 XOR keystream 固件（`WIFI_RAM_CODE_6735_espnow_fix.bin`）或 `espnow_fix_aes.bin`（handler 在 `0xf004df00`，与真实 key 安装尾部重叠）作为最终固件。
- `qosfix17_v2_badbcast.bin`（在 `lookup_rx` 中加广播 RA 刷新分支）会导致约 1 分钟后固件异常/WMT timeout，已废弃；最终使用不带该分支的 v1，内容等同 `qosfix17.bin` 最终版。
- 没有实现/声称：WPA3/SAE、完整 BSS2 native probe request 分支、IDC/CNM 对 BSS2 的完整审计、BSS2 5G 全组合、扫描机 ~33s 重认证的单独排查等，这些属于原版/后续待办边界。

## 5. 最终验证记录（摘要）

使用 qosfix17 + clean6：

- 三 BSS 并发（WPA2/CCMP）：`wlan0` AIS STA + `p2psta` P2P STA + `bss2ap0` BSS2 AP 同时在线；
- 同 AP 双 STA：两个 STA 连同一个 SoftAP BSSID，连续 >2 分钟 ping 全部成功；
- BSS2 AP WPA2：4-way 完成、DHCP、双向 ping、group key 安装和删除清理均通过；
- 三 BSS 同信道约束：BSS2 AP 必须与外部 AP 同信道；跨信道会触发固件无响应/WMT timeout；
- 全程无 `Oops`、`assert`、`WMT timeout`（正确同信道配置下）。

历史开发过程/完整验证日志未全部放入本仓库；本文件是当前最终固件改造的清单与边界说明。
