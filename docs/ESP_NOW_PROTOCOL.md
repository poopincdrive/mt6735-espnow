# ESP-NOW 协议整理 + MT6735 实现评估

日期：2026-12-15

## 1. 定位

ESP-NOW 是 Espressif 的无连接 2.4GHz 数据协议：

- 不关联、不鉴权、不走 IP
- 对端用 MAC 地址标识
- 本质是 **802.11 vendor-specific action frame**（管理帧），所以任何能发/收这类帧的芯片理论上都能互通（RPINOW 在树莓派上证明了这点）

## 2. 分层

```
应用数据
  ↓
ESP-NOW 帧（vendor action frame 负载）
  ↓
802.11 Action frame（management，category=127 vendor specific）
  ↓
802.11 b/g/n PHY（固定信道，2.4GHz）
```

## 3. 802.11 层结构

Action frame 格式：

```
MAC header (24B)      DA / SA / BSSID
  ├─ DA    目标 MAC（单播或 ff:ff:ff:ff:ff:ff 广播）
  ├─ SA    源 MAC
  └─ BSSID 通常同 DA（广播时也是广播）
Frame body
  ├─ Category = 127 (0x7F, vendor specific action)
  ├─ OUI      = 18:FE:34（Espressif）
  ├─ OUI type / subtype
  └─ Vendor-specific element(s)：ESP-NOW 自己的头 + 数据
```

要点：

- **没有关联过程**，帧直接在信道上收发
- 单播帧会得到 802.11 ACK，可重传；**广播帧没有 ACK**，尽力而为
- 双方必须在同一信道

## 4. ESP-NOW v1 / v2

| | v1 | v2 |
|---|---|---|
| 最大负载 | 250 字节 | **1470 字节** |
| 承载 | 单个 vendor element | 多个 vendor element（分片/扩展头） |
| 加密 | 不支持/有限 | 支持（LMK + peer key） |
| RPINOW 默认 | `--espnow-version 1` 可切回 | 默认 v2 |

精确的 vendor element 字节布局属于 esp-idf 实现细节，权威定义在：
`esp-idf/components/esp_wifi/src/espnow*.c`、`esp_wifi/include/esp_now.h`
（本次未能联网核对源码，字段级细节以该源码为准）。

## 5. 安全模型

- **LMK（Local Master Key）**：16 字节，设备本地主密钥
- **Peer key**：每个对端单独的密钥，与 LMK 一起派生实际加密密钥
- 加密使用 CCMP（AES），带序列号防重放
- 广播通常不加密
- 未配置密钥时明文

## 6. 对端管理与 API 语义（esp-idf）

- `esp_now_init()` / `esp_now_deinit()`
- `esp_now_add_peer()`：MAC + 可选 LMK + 角色（加密/明文）
- 最多约 20 个 peer
- `esp_now_send(dest_mac, data, len)`：dest 为 NULL 时广播
- 回调：`send_cb`（带每帧发送状态）、`recv_cb`
- 没有发现/配对流程，peer 由应用配置

## 7. 信道与共存

- 固定信道；ESP-NOW 与 STA/AP 共存时必须在同一信道
- 不占用 TCP/IP，开销小
- 适合小报文（传感器、遥控），不适合大流量

## 8. RPINOW 在树莓派上的映射

- 接口：`P2P-Device`（nl80211 启动），驻留信道 1
- TX：广播 action frame（所有 ESP 节点能收）
- RX 限制：原厂固件**不上报广播 vendor action frame** 给主机
- 绕法：ESP 节点收到 Pi 的 hello 后记住 Pi 的 MAC，向 Pi 发**单播**；单播会被上报
- 结果：ESP↔ESP 广播、ESP→Pi 单播、Pi→全员广播，双向闭环
- 不改无线固件（合规做法）

## 9. MT6735（MT6625）驱动面评估

从 `wlan_mainline/vendor_gen2` 代码确认：

### RX 完整路径

```
nic_rx.c:878         mgmt subtype 0xD (Action) → nicRxProcessActionFrame
nic_rx.c:3688        switch (Category)
nic_rx.c:3720        case 127 (vendor specific):
                       if (fgIsP2PRegistered)
                           p2pFuncValidateRxActionFrame()
p2p_func.c:1834      if (u4P2pPacketFilter & 0x40000000)
                           kalP2PIndicateRxMgmtFrame()
gl_p2p_kal.c:992     → cfg80211_rx_mgmt(prWdev, freq, dBm, header, len, GFP_ATOMIC)
gl_p2p_kal.c:1035
```

### 过滤条件（逐层）

1. 必须收到 **Action** 管理帧
2. Category 必须为 **127**
3. **`fgIsP2PRegistered`** 必须为真（P2P 模块已初始化）
4. `u4P2pPacketFilter` 必须包含 `PARAM_PACKET_FILTER_ACTION_FRAME`（`0x40000000`）
   - 由 `p2p_func.c:2290 p2pFuncMgmtFrameRegister()` 设置
   - 用户态通过 cfg80211 `mgmt_frame_register` 触发：
     `os/linux/gl_cfg80211.c:1380`、`os/linux/gl_p2p_cfg80211.c:1381`
   - 最终写入固件的 `u4OsPacketFilter`

### TX 能力

- `gl_p2p.c:785 p2p_cfg_mgmt_tx` → `mtk_p2p_cfg80211_mgmt_tx`
- `gl_p2p.c:841` `remain_on_channel`（固定信道）
- `gl_p2p.c:853` `set_monitor_channel`
- AIS 路径 `gl_cfg80211.c:1555`：任意管理帧都转发，但忽略 channel 参数

### 结论

- 需要的 TX/RX 接口在 vendor 驱动里都存在
- 不支持 `P2P_DEVICE` 类型，用 `P2P_GO/CLIENT` + `remain_on_channel` 替代
- 剩余风险：闭源固件是否真的上报 vendor action frame（packet filter 可配，需实测）
- 前提：`wlan_gen2` 完成主线移植

## 10. 验证计划（MT6735）

1. 移植 wlan_gen2，打开 CFG80211
2. 启动 P2P，`remain_on_channel(1)`
3. 注册 action frame（`mgmt_frame_register`），确认固件 filter 生效
4. 用 ESP 节点（RPINOW 的 ESP 侧库）发广播/单播 action frame
5. 观察 `cfg80211_rx_mgmt` 是否收到；再测 Pi→ESP 方向的 `mgmt_tx`
6. 若广播收不到，按 RPINOW 的单播绕法

## 11. 参考资料

- RPINOW：`https://github.com/chrmlinux/RPINOW`（MIT）
- esp-idf ESP-NOW 源码与 `esp_now.h`
- 本仓库：`wlan_mainline/vendor_gen2/`（vendor WLAN 驱动）
- `BT_WIFI_RACE_AUDIT.md`、`CONN_PORT_PLAN.md`
