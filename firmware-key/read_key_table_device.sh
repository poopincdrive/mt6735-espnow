#!/bin/sh
# Read the 4 x 16-byte WiFi firmware key slots from N9 memory 0x02090644.
# Run on the rooted MT6735 device:
#   ssh root@<device> 'sh -s' < firmware-key/read_key_table_device.sh > keytable.log

dmesg -c >/dev/null 2>&1
printf "1d 02090644 10\n" > /proc/driver/wmt_dbg
sleep 0.2
dmesg | grep -E "wmt_dbg_reg_dump:(DUMP |DUMPFAIL)" | sed "s/.*wmt_dbg_reg_dump://"
