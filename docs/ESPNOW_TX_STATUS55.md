# ESP-NOW 自定义帧发送：status=0x37 定位结论

日期：2026-12-16

## 最终结论

**当前驱动/固件组合无法通过 `mgmt_tx` 把自定义管理帧送到空口。** 帧被驱动完整处理并交给固件，但固件返回 TX_DONE `ucStatus=0x37 (55)`，对端 ESP32 sniffer 抓不到任何来自 MT6735 (00:08:22) 的帧。

## 决定性证据链

### 1. TX 路径完整执行（不是驱动丢包）
BSS 未激活时 QM 会丢包：
```
qmEnqueueTxPackets: Drop the Packet for inactive Bss 1
```
用 `echo A > /dev/wmtWifi` 激活 BSS 后，**inactive Bss 丢弃 = 0**，帧走完整流程：
```
mtk_cfg80211_mgmt_tx → aisFuncTxMgmtFrame "Mgmt seq NO.N"
nicTxCmd: Wait Cmd TxSeqNum:N
kalDevPortWrite port=0x2c size=74   ← 帧写入 HIF（58帧+16 TXWI）
kalDevPortRead  port=0x30 size=16   ← 读 TX_DONE event
EVENT_ID_TX_DONE PacketSeq:N ucStatus: 55
Mgmt Frame TX Fail, Status:55
```

### 2. status 与帧长无关（排除帧长巧合）
| payload | 帧长 | PortWrite size | ucStatus |
|---|---|---|---|
| 11 | 39 | 55 | 55 |
| 30 | 58 | 74 | 55 |
| 60 | 88 | 104 | 55 |
`size = 帧长 + 16 (TXWI)`，帧完整送达；status 恒为 55。

### 3. 完整 TX_DONE event buffer（16 字节 dump）
在 `nic_rx.c` EVENT_ID_TX_DONE 加 `pr_warn` dump（ko 已含 TXD-DUMP）：
```
[TXD-DUMP] raw16:
01 37 00 00 | 00 00 00 00 | c0 2a 03 00 | 00 00 00 00
```
按 gen3 `EVENT_TX_DONE_T` 布局解析：
- ucPacketSeq = 0x01
- **ucStatus = 0x37 = 55**
- u2SequenceNumber = 0
- ucWlanIndex = 0, ucTxCount = 0, u2TxRate = 0
- **ucFlag = 0xc0**（BIT(0)=0，走简略日志，与观察一致）
- 0x00032ac0 (timestamp/TSF 相关)

### 4. 对端 sniffer 抓不到
ESP32-C3 sniffer（已确认工作正常，能抓到环境 category 127/3/21 帧）在信道 1 及全信道 hopping 均抓不到 00:08:22 的帧。

## 穷举排除的变量
| 变量 | 测试值 | 结果 |
|---|---|---|
| 接口 | wlan0(AIS)、p2p0、ap0 | 都 status 55 |
| category | 4(public)、127(vendor) | 都 status 55 |
| 帧长 | 39/58/88 | status 恒定 |
| DA | 广播、单播 | 都 status 55 |
| adapter 状态 | 未关联、SCAN、ROC、BSS active | 都 status 55 |
| BSS 上下文 | AIS active、P2P registered | 都 status 55 |

## BSP vs 移植版逐层对比（移植没改坏 TX 路径）
`aisFuncTxMgmtFrame`/`p2pFuncTxMgmtFrame`、`ENUM_TX_RESULT_CODE_T`、`EVENT_TX_DONE_T`、TX_DONE 处理——与 android_src/gen2、ALPS/mt_wifi、gen3 全部一致。

## status=0x37 分析
- 驱动枚举 `ENUM_TX_RESULT_CODE_T` 只有 0-6/32，0x37 超范围，被直接 cast 判为失败
- 所有 BSP/gen3 都这么 cast，所以 0x37 在 BSP 原生也会被判失败
- 源码/头文件全网搜索无 0x37 定义
- 固件 RAM code 加密（无法静态反汇编）；ROM patch 明文但不含此逻辑
- 推断：0x37 是固件 TX 失败的原始码（可能与速率/功率/校准/硬件相关）

## 已打通并保留的成果
1. WiFi 栈运行 + AIS(wlan0) + P2P(p2p0) + AP(ap0)
2. `echo 1` STA / `echo P` P2P / `echo A` AP 三种模式均已验证
3. 内核 cfg80211 patch（未连接接口发 vendor action）
4. SMP timer 修复、dev_addr_check 修复
5. 合宙 ESP32-C3 正确烧录：`AirM2M_CORE_ESP32C3` + `CDCOnBoot=cdc` + dio/80m/4MB
6. raw netlink mgmt_tx 工具 + ESP32 sniffer（固定/全信道）

## 剩余方向
1. 逆向 WiFi RAM code（需解 PDA 加密，之前结论：密钥在 efuse 不可静态解）
2. 查 MTK 内部文档/SDK 中 0x37 定义
3. JTAG 调试固件 TX 路径
4. 非 mgmt_tx 注入（厂商私有 ioctl / HIF 直接注入）

## 关键文件/命令
- 工具：`espnow_tx/espnow_tx.c`（支持 payload 长度参数）
- 调试 ko：`wlan_gen2.ko`（含 TXD-DUMP，md5 已部署到设备 /tmp/wlan_gen2_dump.ko）
- 编译命令：`WLAN_GEN2_BUILD_20261212.md`（必须带 KCFLAGS shims + emi_mpu.h 路径）
- sniffer：`F:\espnow_test\sniffer_slowhop_build\`
- 内核 patch：`net/wireless/mlme.c`（.bak-espnow）
