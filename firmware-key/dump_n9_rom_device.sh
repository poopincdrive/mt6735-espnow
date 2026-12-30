#!/bin/sh
# Dump MT6735 N9/CONNSYS ROM 0x00000..0x5ffff via /proc/driver/wmt_dbg.
# Run on the rooted MT6735 device (mainline kernel + WMT debug node available):
#   ssh root@<device> 'sh -s' < firmware-key/dump_n9_rom_device.sh > n9_dump_0_60000.log
#
# wmt_dbg command 0x1d (wmt_dbg_reg_dump) reads N 32-bit words:
#   printf "1d <hex-address> <hex-word-count>\n" > /proc/driver/wmt_dbg
# max count 0x100 words (0x400 bytes) per read; output is in dmesg.

total=393216   # 0x60000 bytes
step=1024      # 0x400 bytes = 0x100 words
b=0
while [ "$b" -lt "$total" ]; do
    base=$(printf "%05x" "$b")
    dmesg -c >/dev/null 2>&1
    printf "1d %s 100\n" "$base" > /proc/driver/wmt_dbg
    sleep 0.1
    dmesg | awk '/wmt_dbg_reg_dump:DUMP /{sub(/.*wmt_dbg_reg_dump:DUMP /,""); print}'
    b=$((b + step))
done
echo "=== DONE ==="
