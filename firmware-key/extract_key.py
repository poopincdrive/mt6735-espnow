#!/usr/bin/env python3
"""Parse keytable.log (from read_key_table_device.sh) and print the 4 key slots + verification."""
import re
import sys
from pathlib import Path
from Crypto.Cipher import AES

KEY_TABLE_ADDR = 0x02090644
SLOT_COUNT = 4
SLOT_SIZE = 16
EXPECTED_DECRYPT_ZERO = "b48d136fe376127cc5f91fb483e9d660"

def main():
    if len(sys.argv) < 2:
        print("usage: extract_key.py <keytable.log>", file=sys.stderr)
        sys.exit(2)
    text = Path(sys.argv[1]).read_text(errors="ignore")
    words = {}
    for m in re.finditer(r"(?:DUMP\s+)?([0-9a-fA-F]{8})=([0-9a-fA-F]{8})", text):
        words[int(m.group(1), 16)] = int(m.group(2), 16)

    slots = []
    for slot in range(SLOT_COUNT):
        addr = KEY_TABLE_ADDR + slot * SLOT_SIZE
        raw = bytearray()
        for i in range(4):
            a = addr + i * 4
            if a not in words:
                print(f"ERROR: missing word for address 0x{a:08x}", file=sys.stderr)
                sys.exit(1)
            raw += words[a].to_bytes(4, "little")
        slots.append(bytes(raw))
        print(f"slot{slot}={raw.hex()}")

    aes = AES.new(slots[0], AES.MODE_ECB)
    got = aes.decrypt(bytes(16)).hex()
    print(f"AES_DECRYPT_SLOT0_0={got}")
    if got == EXPECTED_DECRYPT_ZERO:
        print("verify=OK")
    else:
        print(f"WARN: expected {EXPECTED_DECRYPT_ZERO} for slot0 key")
        sys.exit(1)

if __name__ == "__main__":
    main()
