# ESP-NOW RX 路径缺口评估

日期：2026-12-16
状态：**仅评估记录，未改代码**。先记下，ESP-NOW TX 已通，RX 待补。

## 背景

RPINOW（已拉取到 `wlan_mainline/RPINOW/`）证明了 ESP-NOW 可以在通用 WiFi 芯片上跑通。
它的 RX 流程（纯 Python 标准库 nl80211）：

1. `CMD_START_P2P_DEVICE`（89）启动 P2P-Device 接口
2. `CMD_REGISTER_FRAME`（58）注册接收，参数：
   - `ATTR_WDEV`
   - `ATTR_FRAME_TYPE = ACTION_FRAME_TYPE`
   - `ATTR_FRAME_MATCH = [category 0x7F][OUI 18:FE:34]`（只上报匹配的帧）
3. `CMD_REMAIN_ON_CHANNEL` 驻留信道 1
4. 固件上报 vendor action frame → `cfg80211_rx_mgmt`

## 我们驱动的两个缺口（都是移植遗漏，非 BSP 限制）

### 缺口 1：没有 mgmt_frame_register 回调

驱动**两个 wiphy 的 cfg80211_ops 都没挂 `.mgmt_frame_register`**：
- `mtk_wlan_ops`（gl_init.c:988 附近）：没有
- `mtk_p2p_config_ops`（gl_p2p.c:838）：没有

虽然函数存在：
- `mtk_cfg80211_mgmt_frame_register`（gl_cfg80211.c:1353）
- `mtk_p2p_cfg80211_mgmt_frame_register`（gl_p2p_cfg80211.c:1352）

内核 `CMD_REGISTER_FRAME`（nl80211.c `nl80211_register_frame`）检查
`rdev->ops->mgmt_frame_register == NULL` → 返回 **EOPNOTSUPP**。
所以用户态 `iw mgmt dump` / RPINOW 的 `_register_frame()` 都无法真正让固件开 RX filter。

### 缺口 2：register 函数内部发往固件的消息被 #if 0 禁用

`mtk_p2p_cfg80211_mgmt_frame_register` 里：
```c
#if 0
    P_MSG_P2P_MGMT_FRAME_REGISTER_T prMgmtFrameRegister = ...
    ...
    prMgmtFrameRegister->u2FrameType = frame_type;
    prMgmtFrameRegister->fgIsRegister = reg;
    mboxSendMsg(... MID_MNY_P2P_MGMT_FRAME_REGISTER ...);
#endif
```
只剩本地改 `u4OsMgmtFrameFilter`，没有真正下发到固件/P2P FSM。
而且函数只按 `frame_type`（MAC_FRAME_ACTION）开关 filter，
**不处理 `ATTR_FRAME_MATCH`（category+OUI 精确匹配）**，会把所有 action frame 都上报。

### 缺口 3（附带）：没有 start_p2p_device 回调

`mtk_p2p_config_ops` 没有 `.start_p2p_device` / `.stop_p2p_device`。
RPINOW 的 `CMD_START_P2P_DEVICE` 返回 EOPNOTSUPP。
但这条不是死路——可以用现有的 `p2p%d` 接口（驱动内部已建）或 AIS wlan0 替代。
AIS wlan0 的 `mgmt_frame_register` 挂上后，应该能在 station 接口上注册 RX。

## 修复工作量评估

### 最小方案（让 RX 可用，约 80-150 行）

1. 把 `mtk_cfg80211_mgmt_frame_register` 挂到 `mtk_wlan_ops` 的 `.mgmt_frame_register`
   （AIS wlan0，station 接口；不需要 P2P-Device）
2. 使能该函数里 `#if 0` 的消息下发，或至少确保 `u4OsMgmtFrameFilter` 的值
   被同步到驱动 RX 判断处（`nic_rx.c:3688 nicRxProcessActionFrame` → `p2pFuncValidateRxActionFrame`
   检查的是 `u4P2pPacketFilter`，不是 `u4OsMgmtFrameFilter`——需要对齐）
3. `ATTR_FRAME_MATCH` 过滤：当前函数签名 `(wiphy, wdev, frame_type, reg)` 不包含 match 数组。
   内核 7.x 的 `.mgmt_frame_register` 签名已扩展为 `(wiphy, wdev, frame_type, reg, frame_match, n_match)`。
   需要更新函数签名，接收并保存 category=127 + OUI 的 match 规则。
4. 确保 RX 路径对 **AIS station** 也上报（当前 `nic_rx.c:3720` 只对 `fgIsP2PRegistered` 调
   `p2pFuncValidateRxActionFrame`；AIS 路径需要补 `kalIndicateRxMgmtFrame`）

风险点：
- `#if 0` 的消息结构/消息 ID 是否仍有效（`MID_MNY_P2P_MGMT_FRAME_REGISTER`）需验证
- RX 上报路径的 packet filter 变量（AIS 的 `u4OsMgmtFrameFilter` vs P2P 的 `u4P2pPacketFilter`）不一致

### 完整方案（对齐 RPINOW，约 200-300 行）

除上述外，补 `start_p2p_device` / `stop_p2p_device` 和独立的 P2P-Device 接口，
让完整的 RPINOW Python 代码能直接跑。工作量更大，且与 AP_MODE_PORT_ESTIMATE.md 的
add_virtual_interface 问题重叠。

## 结论

- TX：已打通（cfg80211 patch，实测 category=127 发出成功）
- RX：**未打通**，根因是驱动没挂 `mgmt_frame_register` + 函数内部 `#if 0`
- 这是移植遗漏，BSP 代码里有函数框架，WMT 固件侧应该支持 action frame filter
- 最小修复约 80-150 行，可让 AIS station 接口接收 vendor action frame

## 相关位置
- `gl_cfg80211.c:1353` mtk_cfg80211_mgmt_frame_register（AIS，未挂 ops）
- `gl_p2p_cfg80211.c:1352` mtk_p2p_cfg80211_mgmt_frame_register（P2P，未挂 ops，内部 #if 0）
- `gl_init.c:988` mtk_wlan_ops
- `gl_p2p.c:838` mtk_p2p_config_ops
- `nic/nic_rx.c:3688` nicRxProcessActionFrame（RX 分发）
- `ESP_NOW_PROTOCOL.md`（RX 路径分析）
- RPINOW 源码：`wlan_mainline/RPINOW/src/rpiNow.py`（完整参考实现）
