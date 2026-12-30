# mt6735-espnow

ESP-NOW userspace experiments and protocol notes for **MediaTek MT6735 / MT6625** running mainline Linux (`wlan_gen2` gen2 WiFi driver).

这个仓库包含在 MT6735 设备上发送/调试 ESP-NOW 兼容管理帧（802.11 vendor-specific Action frame，Category 127，OUI `18:fe:34`）的用户态工具、串口抓包脚本和协议整理文档。

> 本仓库只包含用户态工具和文档，不包含 WiFi 固件、rootfs、NVRAM 或任何密钥/密码。  
> 内核/驱动的 ESP-NOW 通路支持在 [poopincdrive/mt6735-4gdoogle](https://github.com/poopincdrive/mt6735-4gdoogle) 中维护。

## 当前状态（重要）

- 本仓库 `docs/` 下的 `ESPNOW_*.md` 是 2026-12 早期 MT6735 mainline WiFi bring-up 阶段的调试记录，保留作为问题分析参考。
- 早期测试中，旧版 bring-up 使用 `NL80211_CMD_FRAME` 发送 vendor action frame 时固件返回 `ucStatus=0x37`，帧未落到空口（见 `docs/ESPNOW_FINAL_STATUS.md`）。
- 之后在 `mt6735-4gdoogle` 的 mainline WiFi 驱动中加入了 ESP-NOW v2 相关支持：
  - `linux/net/wireless/mlme.c`：允许 STA / P2P_CLIENT 在未关联状态下发送 vendor-specific action frame 和受保护的 action frame。
  - `wlan/gen2/nic/nic_rx.c`：把 Action No Ack (`0xE0`) 分发给 `nicRxProcessActionFrame`；支持带 CCMP 头的受保护 action frame 转发。
  - `wlan/gen2/os/linux/gl_init.c`、`gl_p2p.c`：`mgmt_stypes` 增加 Action + Action No Ack 接收位。
  - `wlan/gen2/os/linux/gl_cfg80211.c`、`gl_p2p_cfg80211.c`：`update_mgmt_frame_registrations` 把 Action / Action No Ack 映射到固件的 `PARAM_PACKET_FILTER_ACTION_FRAME`。
- 因此驱动侧已经有 ESP-NOW 所需管理帧收发的基础通路；在此 mainline bring-up 之后，端到端 ESP-NOW 收发（尤其 `mgmt_tx` 与固件返回状态）需要根据实际固件版本重新实测确认。

## 目录结构

```text
.
├── src/
│   ├── espnow_tx.c      # 原始 nl80211 mgmt_tx 注入工具（无 libnl 依赖）
│   ├── espnow_exact.c   # 按 RPINOW 格式构造 ESP-NOW v2 帧
│   └── create_if.c      # 通过 nl80211 创建/删除 monitor/AP/P2P 接口
├── scripts/             # 串口/ESP32 sniffer 辅助脚本（pyserial）
├── esp32/               # ESP32-C3 Arduino 测试例程源码（不含二进制固件）
│   ├── espnow_c3_node/
│   └── espnow_c3_enc6/
└── docs/
    ├── ESP_NOW_PROTOCOL.md
    ├── ESPNOW_FINAL_STATUS.md
    ├── ESPNOW_RX_GAP.md
    └── ESPNOW_TX_STATUS55.md
```

## 编译

在 x86_64 主机交叉编译 aarch64 静态程序（需要内核 UAPI 头文件里的 `linux/nl80211.h`）：

```bash
aarch64-linux-gnu-gcc -static -I<kernel>/include/uapi src/espnow_tx.c -o espnow_tx
aarch64-linux-gnu-gcc -static -I<kernel>/include/uapi src/espnow_exact.c -o espnow_exact
aarch64-linux-gnu-gcc -static -I<kernel>/include/uapi src/create_if.c -o create_if
```

如果目标设备已有 `linux/nl80211.h`（例如来自系统头文件），可以去掉 `-I<kernel>/include/uapi`。

## 使用

### 创建接口

```bash
# 创建一个 P2P-GO / AP 等接口
./create_if add phy0 p2p0 9        # 9 = NL80211_IFTYPE_P2P_GO
./create_if add phy0 ap0 3         # 3 = NL80211_IFTYPE_AP
./create_if del p2p0
```

接口类型编号参考 `nl80211.h`：`3=AP`, `4=monitor`, `9=P2P_GO`, `10=P2P_CLIENT`。

### 发送 ESP-NOW 兼容帧

```bash
# 广播格式测试帧（默认目标 MAC 见源码）
./espnow_tx wlan0

# 指定目标 MAC（十六进制，无分隔符）
./espnow_tx wlan0 aabbccddeeff

# ESP-NOW v2 精确格式
./espnow_exact wlan0 aabbccddeeff 32
```

使用前需要确保：
- 接口已 up；
- 处于固定信道（ESP-NOW 无连接，双方必须在同一信道）；
- 用户态有 `CAP_NET_ADMIN` 权限（通常 root 运行）；
- 对端（ESP32/ESP8266）在同一信道并能接收对应 OUI/category 的 vendor action frame。

### 串口脚本

`scripts/` 下脚本使用 `pyserial`，默认串口为 `COM3`，可通过参数覆盖：

```bash
python3 scripts/serial_mon.py COM5
```

## 相关仓库与驱动支持

- Kernel/驱动仓库：<https://github.com/poopincdrive/mt6735-4gdoogle>
  - ESP-NOW 相关驱动文件位于 `linux/drivers/misc/mediatek/connectivity/wlan/gen2/` 和 `linux/net/wireless/mlme.c`。
  - 当前 WiFi 驱动更新 commit：`f6e71854c6f667b9fca3b6ec095dade9c809b7a3`（含 BSS2 AP、P2P STA legacy AP、同 AP 双 STA、P2P PM connect 修复，同时保留/包含 ESP-NOW v2 管理帧通路支持）。
- 协议文档中提到的 RPINOW 参考实现：<https://github.com/chrmlinux/RPINOW>（MIT）。

## 许可

- 本仓库用户态工具与文档采用 MIT License，见 `LICENSE`。
- 其中 `espnow_exact.c` 的帧格式参考 RPINOW 项目，保留其 MIT 归属说明。
- `mt6735-4gdoogle` 中的内核驱动代码为 GPL-2.0 派生代码，不在本仓库的 MIT 授权范围内。

## 注意

- 本仓库不包含任何设备固件（`WIFI_RAM_CODE_*`）、内核模块二进制、NVRAM、rootfs、生产密钥或测试密码。
- 串口脚本中的 `COM3` 只是通用默认值，请根据主机实际端口修改或传参。
