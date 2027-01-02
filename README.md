# mt6735-espnow

ESP-NOW userspace experiments and protocol notes for **MediaTek MT6735 / MT6625** running mainline Linux (`wlan_gen2` gen2 WiFi driver).

这个仓库包含在 MT6735 设备上发送/调试 ESP-NOW 兼容管理帧（802.11 vendor-specific Action frame，Category 127，OUI `18:fe:34`）的用户态工具、串口抓包脚本和 ESP32-C3 测试例程。

> 本仓库源码树包含用户态工具、ESP32 测试例程、脚本及固件逆向说明；预构建固件、提取出的明文固件、反汇编/反编译包作为 GitHub Release assets 发布：<https://github.com/poopincdrive/mt6735-espnow/releases/tag/fw-re-20270103>。源码树仍不包含 rootfs、NVRAM 或密码/token。  
> 固件解密 key 的完整提取/验证流程见下文“从设备 N9 ROM 获取 WiFi 固件解密 key”。  
> 内核/驱动的 ESP-NOW 通路支持在 [poopincdrive/mt6735-4gdoogle](https://github.com/poopincdrive/mt6735-4gdoogle) 中维护。

## 当前状态（重要）

- 早期测试中，旧版 bring-up 使用 `NL80211_CMD_FRAME` 发送 vendor action frame 时固件返回 `ucStatus=0x37`，帧未落到空口。
- 之后在 `mt6735-4gdoogle` 的 mainline WiFi 驱动中加入了 ESP-NOW v2 相关支持：
  - `linux/net/wireless/mlme.c`：允许 STA / P2P_CLIENT 在未关联状态下发送 vendor-specific action frame 和受保护的 action frame。
  - `wlan/gen2/nic/nic_rx.c`：把 Action No Ack (`0xE0`) 分发给 `nicRxProcessActionFrame`；支持带 CCMP 头的受保护 action frame 转发。
  - `wlan/gen2/os/linux/gl_init.c`、`gl_p2p.c`：`mgmt_stypes` 增加 Action + Action No Ack 接收位。
  - `wlan/gen2/os/linux/gl_cfg80211.c`、`gl_p2p_cfg80211.c`：`update_mgmt_frame_registrations` 把 Action / Action No Ack 映射到固件的 `PARAM_PACKET_FILTER_ACTION_FRAME`。
- 驱动侧已经有 ESP-NOW 所需管理帧收发的基础通路；但原版 MT6630 主固件仍有 Action category/PN0 过滤，`ESP32 → MT6735 设备` 加密单播不可靠，完整双向加密 ESP-NOW 需要配套固件 Protected Action bypass hook。最低限度补丁清单见 [firmware-key/ESPNOW_MIN_PATCHES.md](firmware-key/ESPNOW_MIN_PATCHES.md)；当前 `qosfix18` release 固件已集成该 hook，但完整双向加密仍需按文档做最终 30/30 回归。

## 目录结构

```text
.
├── src/
│   ├── espnow_tx.c      # 原始 nl80211 mgmt_tx 注入工具（无 libnl 依赖）
│   ├── espnow_exact.c   # 按 RPINOW 格式构造 ESP-NOW v2 帧
│   ├── espnow_sec.c     # 完整 ESP-NOW CCMP/v1/v2/防重放用户态工具
│   └── create_if.c      # 通过 nl80211 创建/删除 monitor/AP/P2P 接口
├── scripts/             # 串口/ESP32 sniffer 辅助脚本（pyserial）+ build_espnow_sec.sh
├── firmware-key/        # key 提取/明文固件 dump 脚本、原版能力分析、ESP-NOW 最低补丁、固件改造清单
├── esp32/               # ESP32-C3 Arduino 测试例程源码（不含二进制固件）
│   ├── espnow_c3_node/
│   └── espnow_c3_enc6/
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

## 从设备 N9 ROM 获取 WiFi 固件解密 key（完整复现流程）

### 设备 N9 ROM 是什么

- MT6735 SoC 内除了运行 Linux 的应用处理器（AP）外，还有一个独立的连接子系统 **CONNSYS**；其内部 MCU 采用 **Andes N9（NDS32，`nds32le`）架构**。N9 是 Andes 的 32 位 RISC CPU 架构/核心名称（不是 MediaTek 内部代号），WiFi/BT/FM/GPS 的固件都运行在这颗 MCU 上；`WIFI_RAM_CODE_6735` 就是它的 WiFi 主固件（NDS32 代码，加载/运行在 N9 MCU 的 RAM/XRAM，例如主代码段 `0xf0006000`）。
- 本文所说的“**N9 ROM**”指 **MT6735 CONNSYS（Andes N9 架构 MCU）内部的 boot ROM 及其运行时数据区**，是通过 WMT debug 读命令按该 MCU 的地址空间读出的 `0x00000..0x5ffff`（384KB）运行时镜像。它不是：
  - 手机/Android 的 ROM 或系统分区；
  - AP（应用处理器）的 bootloader/ATF/U-Boot；
  - 外部 flash 里的独立文件，也不是 MT7697/MT7603 的 ROM。
- 这份 384KB 镜像里包含 N9 启动/固件下载处理代码（`wifi/ROM/wifi_authen_6582.c` 对应的函数 `0x11cf0`）以及初始化数据区中的 4-slot 静态 AES key 表（N9 地址 `0x02090644`，经 `gp = 0x020973d4` 相对偏移 `-0x6d90` 访问）。WiFi 固件下载时，N9 ROM 代码使用 WIFISYS 硬件块 `0x60150000` 和 slot0 key 解密 `WIFI_RAM_CODE_6735`，再放入 N9 RAM/XRAM 运行。
- 注意 MT6735 CONNSYS（Andes N9）的外设映射与 MT7697/MT7603 不同（例如 `0x81070000` EFUSE_MAC、`0x81090000` PDA 在 MT6735 上读回为 0），不要套用 MT7697 的 ROM/EFUSE 地址。
- 由于它是**运行时** dump（包含已加载的 ROM patch 和运行时改写数据），其 md5 对应本次实测设备/ROM 版本（`2e38d37f3b07bdc8baf6c31e193a70ba`）；不同设备 ROM 版本可能不同。

本节记录如何从 MT6735 设备自身的 N9/CONNSYS ROM/运行时表提取 `WIFI_RAM_CODE_6735` 的 AES 解密 key，并用原版固件做逐字节加解密往返验证。该 key 是 N9 运行时 key 表中的静态 slot key，不是 AP efuse/PDA key，也不是从固件文件爆破出来的。

配套脚本在 `firmware-key/`：

- `dump_n9_rom_device.sh`：设备端经 `/proc/driver/wmt_dbg` dump N9 ROM `0x00000..0x5ffff`
- `reconstruct_n9_rom.py`：把 dmesg dump 日志还原为 `n9_rom_full_0_60000.bin`
- `read_key_table_device.sh`：设备端读取 N9 key table 4 个 slot
- `extract_key.py`：从 key table 输出解析 4 个 slot 并校验 slot0
- `decrypt_wifi_fw.py`：解析/解密 `MTKW` 固件并做重加密 roundtrip 校验；可同时输出合并明文和每段 `secN_plain.bin`（不含 key，key 由参数/环境变量传入）
- `dump_fw_plain_runtime_device.sh`：设备端经 `/proc/driver/wmt_dbg` 从 N9 运行时内存 dump ROM 已解密的 4 个固件 section 明文
- `reconstruct_fw_plain_runtime.py`：还原运行时 dump 为 `secN_runtime.bin`，并与主机侧解出的干净明文逐块对比

> `WIFI_RAM_CODE_6735` 参考来源仓库：<https://github.com/orangepi-xunlong/OrangePi4G-iot_external>（`master` 分支路径 `firmware/WIFI_RAM_CODE_6735`，即 <https://github.com/orangepi-xunlong/OrangePi4G-iot_external/blob/master/firmware/WIFI_RAM_CODE_6735>）。
>
> **版本注意**：该仓库当前文件是另一版 MT6735 构建，大小 `408464`、md5 `33a4ff3aeb42f82cd1521820f1249f8d`；它可以用同一 slot0 key 解密并 roundtrip 通过，但 section 长度/明文 md5 与本文档实测的设备原机固件不同。本文档中的精确输出对应本设备备份的 stock 固件：大小 `427232`、md5 `f6557145af2103d442ee75d3b359bb3c`。若要逐字节复现本文档的 section 输出，请使用自己设备备份的原机固件（或直接从 [Release fw-re-20270103](https://github.com/poopincdrive/mt6735-espnow/releases/tag/fw-re-20270103) 下载本设备 stock/明文/补丁固件与反编译包）；使用 OrangePi 文件也能验证 key/算法，只是输出字段不同。源码树不包含固件二进制。

### 0. 前置条件

- 设备运行 mainline Linux，WMT 驱动已加载，`/proc/driver/wmt_dbg` 存在（加载 `mtk_stp_wmt` / `btif` / `wmt_chrdev_wifi` 等 WMT/BT/WiFi bring-up 模块后；不同系统按实际模块名加载）
- root 权限（要写 `/proc/driver/wmt_dbg` 和执行 `dmesg -c`）
- 主机 Python 3 + `pycryptodome`（`pip install pycryptodome`，`extract_key.py`/`decrypt_wifi_fw.py` 使用 `Crypto.Cipher.AES`）
- `wmt_dbg` 写命令格式：`1d <hex-address> <hex-word-count>`（驱动内命令 0x1d = `wmt_dbg_reg_dump`，经 `wmt_lib_reg_rw` 读 32-bit word；单次 count 最大 `0x100` 个 word = `0x400` bytes；结果打印到 dmesg 的 `wmt_dbg_reg_dump:DUMP <addr>=<value>`）

先确认可读：

```bash
ssh root@<device> 'ls -l /proc/driver/wmt_dbg; dmesg -c >/dev/null 2>&1; printf "1d 00000000 1\n" > /proc/driver/wmt_dbg; sleep 0.2; dmesg | grep wmt_dbg_reg_dump | tail -3'
# 正常应看到 DUMP 00000000=<8hex> / DUMPDONE ...
# 若 DUMPFAIL: WMT/STP 尚未初始化，先完成 WMT/WiFi bring-up 再重试
```

### 1. dump N9 ROM `0x00000..0x5ffff`（384KB）

在主机执行（`<device>` 换成设备 IP）：

```bash
ssh root@<device> 'sh -s' < firmware-key/dump_n9_rom_device.sh > n9_dump_0_60000.log
wc -l n9_dump_0_60000.log
# 应为 98304 行 addr=value + 最后 1 行 "=== DONE ==="
```

脚本按 `0x400` bytes 分 384 块循环，每块：

```sh
dmesg -c >/dev/null 2>&1
printf "1d %05x 100\n" "$base" > /proc/driver/wmt_dbg   # 0x100 words = 0x400 bytes
sleep 0.1
dmesg | awk '/wmt_dbg_reg_dump:DUMP /{sub(/.*wmt_dbg_reg_dump:DUMP /,""); print}'
```

### 2. 还原 ROM 镜像

```bash
python3 firmware-key/reconstruct_n9_rom.py n9_dump_0_60000.log n9_rom_full_0_60000.bin
```

期望输出：

```text
words seen: 98304 expected: 98304 missing: 0
wrote: n9_rom_full_0_60000.bin size: 393216 md5: 2e38d37f3b07bdc8baf6c31e193a70ba
ROM md5 matches tested N9 ROM dump
```

`2e38d37f3b07bdc8baf6c31e193a70ba` 是本次实测设备/ROM 版本的 md5（运行时 dump 含 ROM patch；若设备 ROM 版本不同，md5 可能不同，后续按第 3 步重新定位地址）。

### 3. 反汇编 ROM，定位密钥表和算法

工具链：NDS32 `nds32le-elf-objdump`（本环境路径 `/home/dingle/tools/nds32/nds32le-elf-mculib-v3/nds32le-elf-mculib-v3/bin/`）。

```bash
nds32le-elf-objdump -D -b binary -m n1h -EL n9_rom_full_0_60000.bin > n9_rom_full.disasm.txt
```

定位要点（本次 ROM 实测地址）：

1. ROM 初始化在 `0x26a/0x26e` 设置 `gp`：

   ```asm
   26a: sethi $gp,#0x2097
   26e: ori   $gp,$gp,#0x3d4     ; gp = 0x020973d4
   ```

2. 源文件字符串 `wifi/ROM/wifi_authen_6582.c` 在 ROM 文件偏移 `0x12a8b`：

   ```bash
   strings -t x n9_rom_full_0_60000.bin | grep wifi_authen_6582
   # 12a8b +wifi/ROM/wifi_authen_6582.c
   ```

3. 反汇编中函数 `0x11cf0` 引用了该字符串 `0x12a8c`（`0x11d02`/`0x11d16: movi $r2,#0x12a8c`），且下载处理器 `0xc936` 在 `0xc990: jal 0x11cf0` 调用它；`0x11cf0` 内访问密钥表：

   ```asm
   11d36: slli333 $r6,$r6,#0x4          ; slot * 16
   11d3a: addi.gp $r1,#-28048           ; r1 = gp - 0x6d90 = 0x02090644
   11d42: add333  $r6,$r6,$r1           ; key ptr = 0x02090644 + slot*16
   ```

4. 因此 4 个 16-byte slot 位于 N9 地址 `0x02090644..0x02090683`（小端）。实测值：

| slot | 地址 | 4 个小端 32-bit word | key (hex) |
|---|---|---|---|
| 0 | `0x02090644` | `20667a03 f40d5464 954f5466 e2a25b28` | `037a662064540df466544f95285ba2e2` |
| 1 | `0x02090654` | `23473366 0d663ce0 4def6615 822c28f5` | `66334723e03c660d1566ef4df5282c82` |
| 2 | `0x02090664` | `1dec1e2f 0f3b0cbd b166767e 22282823` | `2f1eec1dbd0c3b0f7e7666b123282822` |
| 3 | `0x02090674` | `96722f67 2ea358fa 66a15351 28e0f92d` | `672f7296fa58a32e5153a1662df9e028` |

5. 正常驱动下载时 `u4DataMode = BIT31 (DOWNLOAD_BUF_ACK_OPTION) | BIT0 (DOWNLOAD_BUF_ENCRYPTION_MODE)`，`slot = (u4DataMode & 6) >> 1 = 0`，所以 `WIFI_RAM_CODE_6735` 使用 **slot 0**：`037a662064540df466544f95285ba2e2`。

6. 解密引擎/公式：`0x11cf0` 把 slot key 写入 WIFISYS 硬件块 `0x60150000`（`+0x70` 控制、`+0x80..0x8c` key、`+0x90..0x9c` 输入块、`+0xa0..0xac` 输出块）。硬件“解密”步等价于 AES-128-ECB **加密**，固件文件加密公式为：

   ```text
   P_i = AES_128_ECB_Encrypt(K, C_i XOR P_{i-1})
   C_i = AES_128_ECB_Decrypt(K, P_i) XOR P_{i-1}
   P_{-1} = 00*16
   ```

   注意：4 个 section 按文件顺序**连续链式**，`prev` 不跨 section 清零（N9 侧 prev 缓冲在 `gp-1548 = 0x02096dc8`）。密钥有效性可用下式校验：

   ```text
   AES_128_ECB_Decrypt(slot0, 00*16) == b48d136fe376127cc5f91fb483e9d660
   ```

### 4. 从设备运行时表读取 key

在设备上执行：

```bash
ssh root@<device> 'sh -s' < firmware-key/read_key_table_device.sh > keytable.log
python3 firmware-key/extract_key.py keytable.log
```

期望输出：

```text
slot0=037a662064540df466544f95285ba2e2
slot1=66334723e03c660d1566ef4df5282c82
slot2=2f1eec1dbd0c3b0f7e7666b123282822
slot3=672f7296fa58a32e5153a1662df9e028
AES_DECRYPT_SLOT0_0=b48d136fe376127cc5f91fb483e9d660
verify=OK
```

也可以只读 slot0 的 4 个 word（`0x02090644`，count `0x4`）：

```bash
dmesg -c >/dev/null 2>&1
printf "1d 02090644 4\n" > /proc/driver/wmt_dbg
sleep 0.2
dmesg | grep -E 'wmt_dbg_reg_dump:(DUMP |DUMPFAIL)' | sed 's/.*wmt_dbg_reg_dump://'
# DUMP 02090644=20667a03
# DUMP 02090648=f40d5464
# DUMP 0209064c=954f5466
# DUMP 02090650=e2a25b28
```

小端拼成 16 字节即 `037a662064540df466544f95285ba2e2`。

### 5. 用原版固件验证 key 并 dump 解密后的明文固件（主机侧）

```bash
# 本文档实测的 stock 固件是本设备备份：
#   大小 427232；期望 md5：f6557145af2103d442ee75d3b359bb3c
# 也可从 OrangePi 仓库下载参考文件：
#   https://github.com/orangepi-xunlong/OrangePi4G-iot_external
#   master 分支 firmware/WIFI_RAM_CODE_6735
#   该仓库当前文件是另一构建（大小 408464，md5 33a4ff3aeb42f82cd1521820f1249f8d），
#   同 key 可解密，但 section 布局和下面的期望输出会不同。
md5sum WIFI_RAM_CODE_6735
# 设备原机备份期望：f6557145af2103d442ee75d3b359bb3c

KEY=$(python3 firmware-key/extract_key.py keytable.log | awk -F= '/^slot0=/{print $2}')
python3 firmware-key/decrypt_wifi_fw.py WIFI_RAM_CODE_6735 --key "$KEY" \
    --out WIFI_RAM_CODE_6735.plain.bin --sections-dir plain_sections
```

期望输出：

```text
AES_DECRYPT_KEY_0=b48d136fe376127cc5f91fb483e9d660
magic=MTKW crc=0x0af63156 sections=4 fw_md5=f6557145af2103d442ee75d3b359bb3c
section[0] off=0x50 len=0x2070 dest=0x0006a000
section[1] off=0x20c0 len=0x4650 dest=0x0209f800
section[2] off=0x6710 len=0x48450 dest=0xf0006000
section[3] off=0x4eb60 len=0x19980 dest=0xf0054400
roundtrip=OK plain_size=427152 plain_md5=a565c00d9af9cc53d321aab7709422f3
wrote: WIFI_RAM_CODE_6735.plain.bin
section[0]_plain md5=1c0a1231142ecfdae00e3cd5f65e493a wrote=plain_sections/sec0_plain.bin
section[1]_plain md5=045e36857d12405519744f15d2ba9b8a wrote=plain_sections/sec1_plain.bin
section[2]_plain md5=36c4c795c79487b1f5b673ea96abeae1 wrote=plain_sections/sec2_plain.bin
section[3]_plain md5=2e139dae0c18afbbe5dd444806a9a7cc wrote=plain_sections/sec3_plain.bin
```

输出文件：

| 文件 | 大小 | md5 | 说明 |
|---|---:|---|---|
| `WIFI_RAM_CODE_6735.plain.bin` | 427152 | `a565c00d9af9cc53d321aab7709422f3` | 4 个 section 明文按文件顺序拼接的连续流 |
| `plain_sections/sec0_plain.bin` | 8304 | `1c0a1231142ecfdae00e3cd5f65e493a` | 加载地址 `0x0006a000` |
| `plain_sections/sec1_plain.bin` | 18000 | `045e36857d12405519744f15d2ba9b8a` | 加载地址 `0x0209f800` |
| `plain_sections/sec2_plain.bin` | 296016 | `36c4c795c79487b1f5b673ea96abeae1` | 加载地址 `0xf0006000`（主代码段） |
| `plain_sections/sec3_plain.bin` | 104832 | `2e139dae0c18afbbe5dd444806a9a7cc` | 加载地址 `0xf0054400` |

固件格式：`MTKW` 4 字节 magic；offset 4 为 `crc32(file[8:])`；offset 8 为 section 数（4）；offset 16 起每 16 字节一个 section descriptor：`<file_offset, zero, length, dest_addr>`（小端）。`decrypt_wifi_fw.py` 会校验头的 CRC32、解析 4 个 section、连续链式解密，再按反公式重加密，只有 roundtrip 逐字节等于原固件才报告 `roundtrip=OK`。

如果用 OrangePi 仓库当前文件（md5 `33a4ff3aeb42f82cd1521820f1249f8d`）验证，脚本会提示 `NOTE: fw md5 differs from tested original`；仍可得到 `roundtrip=OK`，但 section 长度/明文 md5 为另一组值（该文件 header CRC `0xd80429ca`，4 段长度 `0x20a0/0x4040/0x4c090/0x119d0`，合并明文大小 `408384`、md5 `fc93a041b4649086db148b3b37c04807`）。这属于不同固件构建，不是解密失败。

如要生成修改后的固件：在还原出的明文上打补丁，再按 `C_i = AES_128_ECB_Decrypt(K, P_i) XOR P_{i-1}`（4 段连续链式）重新加密并更新 offset 4 的 CRC32；输出 `.bin` 放到本地 `out/`，不要提交到仓库（`.gitignore` 已忽略 `*.bin`）。

### 6. 从设备运行时内存 dump 已解密的明文固件（wmt_dbg）

上面的 `secN_plain.bin` 是主机侧按固件文件解出的**干净 load-time 明文**。也可以直接从设备 N9 运行时内存 dump ROM 下载后已经解密的 4 个 section（即固件在 N9 RAM/XRAM 中的实际内容），命令同样是 `/proc/driver/wmt_dbg` 的 `1d` 读，不需要改 ROM patch 或加载内核模块。

```bash
ssh root@<device> 'sh -s' < firmware-key/dump_fw_plain_runtime_device.sh > fw_plain_runtime.log
wc -l fw_plain_runtime.log
# 期望 106793 行 = 4 行 "# SEC ..." + 106788 行 "addr=value" + 1 行 "# DONE"
# 注意：读取约 427KB，脚本单次最多读 0x100 words，约需 90~120 秒

python3 firmware-key/reconstruct_fw_plain_runtime.py fw_plain_runtime.log \
    --out-dir fw_plain_runtime --plain-dir plain_sections
```

脚本按 MTKW 头的 4 个 section descriptor dump：

| section | 运行时起始地址 | 大小 | 读取方式 |
|---|---|---:|---|
| 0 | `0x0006a000` | 8304 (`0x2070`) | `1d 0006a000 100` 分块 |
| 1 | `0x0209f800` | 18000 (`0x4650`) | `1d 0209f800 100` 分块 |
| 2 | `0xf0006000` | 296016 (`0x48450`) | `1d f0006000 100` 分块 |
| 3 | `0xf0054400` | 104832 (`0x19980`) | `1d f0054400 100` 分块 |

每块读 `0x100` 个 32-bit word（`0x400` bytes），日志格式：

```text
# SEC 0 base=0006a000 size=8304
0006a000=6b000046
0006a004=74030058
...
# SEC 1 base=0209f800 size=18000
...
# DONE
```

`reconstruct_fw_plain_runtime.py` 会检查 4 个 section 的每个 word 是否齐全，写出 `fw_plain_runtime/secN_runtime.bin`，并与主机侧 `plain_sections/secN_plain.bin` 按 16 字节块对比。本次设备实测输出（具体运行时数据会随 WiFi 状态/扫描次数变化，所以运行时 md5 和块匹配数可能略有不同）：

```text
section[0] base=0x0006a000 size=8304 md5=1c0a1231142ecfdae00e3cd5f65e493a wrote=fw_plain_runtime/sec0_runtime.bin
  compare clean vs runtime: blocks_same=519/519 diff_ranges=0
section[1] base=0x0209f800 size=18000 md5=b6a338b57ff96a8a2e6ce6136bddbd86 wrote=fw_plain_runtime/sec1_runtime.bin
  compare clean vs runtime: blocks_same=941/1125 diff_ranges=70
    ...
section[2] base=0xf0006000 size=296016 md5=d942af1ecafe0eb419989ebb987e909c wrote=fw_plain_runtime/sec2_runtime.bin
  compare clean vs runtime: blocks_same=18415/18501 diff_ranges=35
    ...
section[3] base=0xf0054400 size=104832 md5=d1bbbcce38a932a380351687869ff1a5 wrote=fw_plain_runtime/sec3_runtime.bin
  compare clean vs runtime: blocks_same=6472/6552 diff_ranges=14
    ...
```

关键点：

- 运行时 dump 的 `sec0`（启动代码）与干净明文完全一致（`519/519` 块相同）。
- `sec1`/`sec2`/`sec3` 的差异集中在运行时被改写的数据/BSS、重定位/堆/日志区域，属于预期现象；**要打补丁生成新固件，必须用主机侧解出的 `secN_plain.bin`，不要用运行时 self-modified 快照**。
- 若设备 WiFi/WMT 未初始化，`1d` 可能返回 `DUMPFAIL` 或全 0；先完成 WiFi/WMT bring-up，并确认能读到 `0006a000` 开头为 `6b000046`（小端对应干净明文开头 `46 00 00 6b`）。

### 7. 复现注意事项

- 上述地址/ROM md5 对应本次测试设备的 `WIFI_RAM_CODE_6735` 和 N9 ROM 版本；若 ROM 版本不同，按第 3 步从字符串/`0x11cf0`/`gp` 相对偏移重新定位 key table。
- N9 key table 不是 AP efuse/PDA key；`/proc/driver/wmt_dbg` 的 `1d` 读取依赖 WMT 已初始化。
- 源码树不包含原版/补丁后固件二进制；需要现成文件时直接下载 [Release fw-re-20270103](https://github.com/poopincdrive/mt6735-espnow/releases/tag/fw-re-20270103)（含 stock、明文、qosfix18 和反编译包）。也可参考 <https://github.com/orangepi-xunlong/OrangePi4G-iot_external>（`firmware/WIFI_RAM_CODE_6735`，注意当前版本与本设备 stock 备份不同），或使用自己设备备份的原机固件。

## 原版 WiFi 固件能力分析

详见独立文档：[firmware-key/ORIGINAL_FIRMWARE_CAPABILITIES.md](firmware-key/ORIGINAL_FIRMWARE_CAPABILITIES.md)。

摘要：

- 原版 `WIFI_RAM_CODE_6735`（md5 `f6557145af2103d442ee75d3b359bb3c`，build 2016-06-03）是 MT6735/MT6625L 的 Wi-Fi 4（802.11n）单射频固件，原生面向 **AIS (nettype 0) + P2P (nettype 1)** 两个普通 BSS；nettype 2 原本是 legacy BOW，不是通用第三 AP。
- 固件内包含 WPA/WPA2 RSN、WMM/QoS、AMPDU/Block Ack、扫描/PNO/GSCAN、省电/UAPSD/WOW/ARP offload、P2P、BOW、TDLS、RRM、LTE/BT 共存等代码路径；未发现 WPA3/SAE/802.11ac 等实现证据。TDLS/RRM/GSCAN 等在当前 mainline 移植中未验证。
- 资源上限：20 个 STA_REC/AID（多 BSS 共享）、2 个硬件 BSSID match slot（own-MAC 3 slot）、单射频同信道约束。
- 原版固件的并发限制：AIS+P2P 双 AP 默认 beacon 都走 queue 7 会冲突；同 AP 双 STA 只按 TA/MAC 查找 STA_REC/key；BSS2/nettype 2 有 BOW +6 字节 header、NULL STA_REC assert、无周期 beacon 等问题。这些都需要固件补丁，不能视为原版已有能力。
- ESP-NOW：原版固件 + 驱动补丁可做明文双向和 MT6735 设备→ESP32 加密；ESP32→MT6735 设备加密帧被固件 category/PN0 过滤（实测 9/30），完整双向加密仍需固件/ROM 补丁。
- 实测边界：原版固件 + clean6 驱动本次确认了基本 AIS STA 关联/ping；三 BSS、BSS2 AP、同 AP 双 STA 等结果来自带 qosfix 补丁的固件。

## 完整 ESP-NOW 的最低限度补丁

详见：[firmware-key/ESPNOW_MIN_PATCHES.md](firmware-key/ESPNOW_MIN_PATCHES.md)。

最低改动集合：

- **驱动：不需要单独打补丁**。mainline `wlan_gen2` 移植只在 [poopincdrive/mt6735-4gdoogle](https://github.com/poopincdrive/mt6735-4gdoogle) 维护，当前 commit `f6e71854c6f667b9fca3b6ec095dade9c809b7a3` 已包含全部 ESP-NOW/AP 驱动改动与 clean6（`cfg80211.ko` 放行未连接 Action/Protected Action，`wlan_gen2.ko` 支持 Action No Ack `0xE0`、Protected Action RX、ROC 处理和 AP 删除稳定性）。这些改动基于新 mainline 内核的移植，不适用于 3.18 旧驱动内核，也不需要在 `mt6735-4gdoogle` 上重复应用。
- 固件 Protected Action bypass hook：handler 放 `0xf004de80`，跳转 `0xf004de7c`→`0xf004df66`，Action 表指针 `0xf00670cc` `0xf002faac`→`0xf004de80`（已包含在 qosfix18 release 固件中；旧的 `espnow_fix_aes.bin` 位置不安全，勿用于 WPA2）
- 用户态：`src/espnow_sec.c`（CCMP/PMK+LMK/v1/v2/64 位防重放窗口）；`scripts/build_espnow_sec.sh`
- ESP32：`esp32/espnow_c3_enc6/`，`AirM2M_CORE_ESP32C3`，FQBN `esp32:esp32:AirM2M_CORE_ESP32C3:CDCOnBoot=cdc`，Arduino-ESP32 core 3.3.2

注意：qosfix18 的固件 hook 已集成，但 `ESP32 → MT6735` 加密单播的 30/30 长测回归尚未完成，验证步骤见文档第 5 节。

## 目前对 WiFi 固件的改造

详见：[firmware-key/FIRMWARE_MODIFICATIONS.md](firmware-key/FIRMWARE_MODIFICATIONS.md)。

当前固件 `WIFI_RAM_CODE_6735_dualap_bss2init_qosfix18.bin`（md5 `ecfbf5cebc2bd66f7f415da9b4ab695b`）相对原版 stock 的主要改造：

- BSS2/nettype2 从 legacy BOW 槽位改造成普通第三 AP：独立 BSS/own-MAC slot 2、beacon desc/frame buffer、公共 `set_bss_info`/WPA2/group key 路径、去掉 BOW +6 字节 header、修正 NULL STA_REC 广播路径
- 每 BSS 独立模板/构造器基址（`nettype << 8`）与 beacon queue 重映射：AIS→Q4、P2P→Q12、BSS2→Q5
- 关闭误伤 P2P 的 CNM GO absence 调度；补齐 BSS2 group key 删除/abort 清理
- 同 AP 双 STA：`lookup_rx`（`f006d100`，按 RA/own-MAC + nettype 查 STA_REC）和 `lookup_key`（`f006d1c0`，按 nettype+peer MAC 查 STA_REC）
- qosfix18 修复：qosfix17 把 `keydel_bss2` / `abort_clear` / `lookup_rx` / `lookup_key` 四个 cave 放在 `0xf0058000/20/60/200`，该区域实际是 N9 运行时 trace/log 缓冲区（`0xf0054400..0xf005d0ac`，镜像中为全零但运行期会被日志文本覆盖），快速连续扫描数次后 `lookup_rx` cave 被覆盖导致固件卡死；qosfix18 将四个 cave 全部迁移到未使用且运行期保持全零的 `0xf006d0c0..0xf006d250`（`keydel_bss2`=`f006d0c0`、`abort_clear`=`f006d0e0`、`lookup_rx`=`f006d100`、`lookup_key`=`f006d1c0`）
- 集成 ESP-NOW Protected Action bypass hook（`f004de80` / `f00670cc`）
- **未改**：ROM patch、NVRAM/RF 校准、下载密钥/加密协议；P2P STA 30 秒 timeout 由 clean6 驱动侧修复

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

- 源码树不包含设备固件（`WIFI_RAM_CODE_*`）、内核模块二进制、NVRAM、rootfs、生产密钥或测试密码；固件、明文固件及反编译产物仅在 [Release fw-re-20270103](https://github.com/poopincdrive/mt6735-espnow/releases/tag/fw-re-20270103) 发布，二进制不适用仓库脚本/文档的 MIT 许可。
- 串口脚本中的 `COM3` 只是通用默认值，请根据主机实际端口修改或传参。
