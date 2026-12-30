#!/bin/sh
# Dump the WiFi firmware sections that the N9 ROM has already decrypted into
# runtime memory, using /proc/driver/wmt_dbg command 0x1d (reg dump).
#
# Run on the rooted MT6735 device while WMT/WiFi is initialized:
#   ssh root@<device> 'sh -s' < firmware-key/dump_fw_plain_runtime_device.sh > fw_plain_runtime.log
#
# Output format:
#   # SEC <idx> base=<8hex-addr> size=<decimal-bytes>
#   <8hex-addr>=<8hex-word>
#   ...
#   # DONE
#
# Section load addresses/sizes are from the MTKW header of WIFI_RAM_CODE_6735:
#   sec0 0x0006a000 len 0x2070  (8304)
#   sec1 0x0209f800 len 0x4650  (18000)
#   sec2 0xf0006000 len 0x48450 (296016)
#   sec3 0xf0054400 len 0x19980 (104832)

dump_region() {
    idx=$1
    base=$2
    total=$3
    echo "# SEC $idx base=$(printf '%08x' "$base") size=$total"
    off=0
    while [ "$off" -lt "$total" ]; do
        addr=$((base + off))
        rem=$((total - off))
        cnt=$(((rem + 3) / 4))
        [ "$cnt" -gt 256 ] && cnt=256
        ahex=$(printf '%08x' "$addr")
        chex=$(printf '%x' "$cnt")
        dmesg -c >/dev/null 2>&1
        printf '1d %s %s\n' "$ahex" "$chex" > /proc/driver/wmt_dbg
        sleep 0.2
        dmesg | awk '/wmt_dbg_reg_dump:DUMP /{sub(/.*wmt_dbg_reg_dump:DUMP /,""); print}'
        off=$((off + cnt * 4))
    done
}

dump_region 0 0x0006a000 8304
dump_region 1 0x0209f800 18000
dump_region 2 0xf0006000 296016
dump_region 3 0xf0054400 104832

echo "# DONE"
