# ESP-NOW 最终状态（2026-12-17）

## 干净启动已验证成功

从硬复位后的干净状态运行 `bringup_all.sh`（`/tmp/bringup_all.sh`），结果全绿：
```
fw_ok=1, irq_fail=0, oops=0
wlan0 + ap0 出现
hci0 UP RUNNING, BD 00:00:46:03:35:01
```

### 关键修复（这一步之前一直失败的原因）
1. **加载顺序**：必须先 `modprobe cfg80211` 再加载 wlan_gen2，否则 Unknown symbol
2. **电源域**：必须 `modprobe mt6328-pwrc/clkbuf`，否则 CONSYS powered OFF
3. **wmtd-lite daemon**：patch 下载需要它应答 srh_patch
4. **BT func on 先行**：STP ready 后才能开 WiFi（`hciup up` → BT func on）
5. **NULL-fix**：`kalPerMonDisable` 加 NULL 检查，避免 probe-fail 时 Oops + IRQ 泄漏
   （之前每次 Oops 后 IRQ 254 泄漏，导致后续 func on 全部失败）

这些都已固化在 `bringup_all.sh` 和 `wlan_gen2.ko`（NULL-fix 版 md5 64d02f3f）中。

## ESP-NOW 自定义帧：仍然发不出去（status=0x37）

从干净状态、用 RPINOW 精确帧格式（`espnow_exact`，category 127 + OUI 18fe34 + random + vendor element）：
- 15 帧全部 `mgmt_tx done`，TX_DONE `ucStatus=0x37` 恒定
- 无 inactive Bss 丢弃
- ESP32-C3 sniffer 全信道 hopping 抓不到任何 00:08:22 的帧
- event buffer dump: `seq=0x10, status=0x37`, 其余字段多为 0

## 结论

**BT/WiFi 栈本身已完全正常运行**（这是本次最大成果——之前从没成功 bring-up 过）。
**但自定义管理帧（ESP-NOW 载体）无法通过固件发送**：固件对所有 mgmt_tx 帧返回 0x37，帧不落到空口。

这不是加载顺序/BSS/IRQ/Oops 问题（全部已排除），是固件层对 mgmt_tx 提交帧的固有拒绝。
0x37 在所有 MTK 驱动源码（gen2/gen3/mt_wifi/ALPS）和公开文档中均无定义。

## 剩余方向
1. 逆向加密的 WiFi RAM code（PDA 密钥在 efuse，之前确认无法静态解密）
2. 反汇编 ROM patch（明文 NDS32）查找 0x37 相关逻辑
3. 查 MTK 内部/泄漏 SDK 文档
4. 非 mgmt_tx 注入路径（私有 ioctl / 直接 HIF）

## 关键文件
- `bringup_all.sh`：一键启动（干净复位后运行）
- `wlan_gen2.ko`：NULL-fix 版
- `espnow_exact`：RPINOW 精确格式工具
- `wifi_dtbo_fixed.ko`：修正版 DT overlay
- 所有工具在设备 `/tmp`（重启丢失，需重传）
