#!/usr/bin/env python3
"""Reconstruct N9 ROM image from n9_dump_0_60000.log produced by dump_n9_rom_device.sh."""
import hashlib
import re
import sys
from pathlib import Path

ROM_BASE = 0x0
ROM_SIZE = 0x60000
EXPECTED_MD5 = "2e38d37f3b07bdc8baf6c31e193a70ba"

def main():
    if len(sys.argv) < 2:
        print("usage: reconstruct_n9_rom.py <dump.log> [out.bin]", file=sys.stderr)
        sys.exit(2)
    log_path = Path(sys.argv[1])
    out_path = Path(sys.argv[2] if len(sys.argv) > 2 else "n9_rom_full_0_60000.bin")

    mem = bytearray(b"\xaa" * ROM_SIZE)
    seen = set()
    pat = re.compile(r"^([0-9a-fA-F]{8})=([0-9a-fA-F]{8})$")
    for raw in log_path.read_text(errors="ignore").splitlines():
        m = pat.match(raw.strip())
        if not m:
            continue
        addr = int(m.group(1), 16)
        val = int(m.group(2), 16)
        if addr < ROM_BASE or addr + 4 > ROM_BASE + ROM_SIZE:
            continue
        off = addr - ROM_BASE
        mem[off:off + 4] = val.to_bytes(4, "little")
        seen.add(addr)

    expected_words = ROM_SIZE // 4
    missing = [a for a in range(ROM_BASE, ROM_BASE + ROM_SIZE, 4) if a not in seen]
    print(f"words seen: {len(seen)} expected: {expected_words} missing: {len(missing)}")
    if missing:
        print("ERROR: incomplete dump; run dump_n9_rom_device.sh again", file=sys.stderr)
        sys.exit(1)

    out_path.write_bytes(mem)
    md5 = hashlib.md5(mem).hexdigest()
    print(f"wrote: {out_path} size: {len(mem)} md5: {md5}")
    if md5 != EXPECTED_MD5:
        print(f"WARN: md5 differs from tested ROM md5 ({EXPECTED_MD5})")
    else:
        print("ROM md5 matches tested N9 ROM dump")

if __name__ == "__main__":
    main()
