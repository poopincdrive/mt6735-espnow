#!/usr/bin/env python3
"""Decrypt MTKW WiFi firmware (WIFI_RAM_CODE_6735) with slot0 key and verify roundtrip.

Usage:
  FW_KEY_HEX=... python3 decrypt_wifi_fw.py WIFI_RAM_CODE_6735 \
      --out WIFI_RAM_CODE_6735.plain.bin --sections-dir plain_sections
  python3 decrypt_wifi_fw.py WIFI_RAM_CODE_6735 --key 037a... --out plain.bin

Note: this script does not contain a firmware key; extract it from the device N9 key table
using read_key_table_device.sh + extract_key.py.
"""
import argparse
import hashlib
import os
import struct
import sys
import zlib
from pathlib import Path
from Crypto.Cipher import AES

MAGIC = b"MTKW"
EXPECTED_FW_MD5 = "f6557145af2103d442ee75d3b359bb3c"

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("firmware")
    ap.add_argument("--key", default=os.environ.get("FW_KEY_HEX", ""),
                    help="16-byte AES key hex (or env FW_KEY_HEX)")
    ap.add_argument("--out", default="WIFI_RAM_CODE_6735.plain.bin")
    ap.add_argument("--sections-dir", default="",
                    help="optional directory to also write secN_plain.bin per section")
    args = ap.parse_args()

    key_hex = args.key.strip().replace(":", "").replace(" ", "")
    if len(key_hex) != 32:
        print("ERROR: key must be 32 hex chars (16 bytes); pass --key or FW_KEY_HEX", file=sys.stderr)
        sys.exit(2)
    key = bytes.fromhex(key_hex)
    aes = AES.new(key, AES.MODE_ECB)
    print("AES_DECRYPT_KEY_0=" + aes.decrypt(bytes(16)).hex())

    data = Path(args.firmware).read_bytes()
    if data[:4] != MAGIC:
        print("ERROR: not MTKW firmware", file=sys.stderr)
        sys.exit(1)
    crc_stored = struct.unpack_from("<I", data, 4)[0]
    crc_calc = zlib.crc32(data[8:]) & 0xffffffff
    if crc_stored != crc_calc:
        print(f"ERROR: header crc mismatch stored={crc_stored:08x} calc={crc_calc:08x}", file=sys.stderr)
        sys.exit(1)
    n = struct.unpack_from("<I", data, 8)[0]
    if n <= 0 or n > 16:
        print(f"ERROR: bad section count {n}", file=sys.stderr)
        sys.exit(1)
    descs = [struct.unpack_from("<4I", data, 16 + i * 16) for i in range(n)]
    print(f"magic=MTKW crc=0x{crc_stored:08x} sections={n} fw_md5={hashlib.md5(data).hexdigest()}")
    if hashlib.md5(data).hexdigest() != EXPECTED_FW_MD5:
        print(f"NOTE: fw md5 differs from tested original ({EXPECTED_FW_MD5})")

    ct = bytearray()
    for i, (off, zero, ln, dest) in enumerate(descs):
        if off + ln > len(data):
            print(f"ERROR: section {i} out of range", file=sys.stderr)
            sys.exit(1)
        print(f"section[{i}] off=0x{off:x} len=0x{ln:x} dest=0x{dest:08x}")
        ct += data[off:off + ln]
    if len(ct) % 16:
        print("ERROR: section stream length is not a multiple of 16", file=sys.stderr)
        sys.exit(1)

    # Chain is continuous across all sections: P_i = AES_Encrypt(K, C_i XOR P_{i-1})
    prev = bytes(16)
    plain = bytearray()
    for j in range(0, len(ct), 16):
        c = bytes(ct[j:j + 16])
        x = bytes(a ^ b for a, b in zip(c, prev))
        p = aes.encrypt(x)
        plain += p
        prev = p

    # Verify inverse: C_i = AES_Decrypt(K, P_i) XOR P_{i-1}
    prev = bytes(16)
    back = bytearray()
    for j in range(0, len(plain), 16):
        p = bytes(plain[j:j + 16])
        x = aes.decrypt(p)
        back += bytes(a ^ b for a, b in zip(x, prev))
        prev = p
    if bytes(back) != bytes(ct):
        print("ERROR: roundtrip verification failed", file=sys.stderr)
        sys.exit(1)

    out_path = Path(args.out)
    if out_path.parent != Path("."):
        out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(plain)
    print(f"roundtrip=OK plain_size={len(plain)} plain_md5={hashlib.md5(plain).hexdigest()}")
    print(f"wrote: {args.out}")

    if args.sections_dir:
        sdir = Path(args.sections_dir)
        sdir.mkdir(parents=True, exist_ok=True)
        pos = 0
        for i, (off, zero, ln, dest) in enumerate(descs):
            sec = bytes(plain[pos:pos + ln])
            pos += ln
            sec_path = sdir / f"sec{i}_plain.bin"
            sec_path.write_bytes(sec)
            print(f"section[{i}]_plain md5={hashlib.md5(sec).hexdigest()} wrote={sec_path}")
        if pos != len(plain):
            print("ERROR: section split did not consume all plaintext", file=sys.stderr)
            sys.exit(1)

if __name__ == "__main__":
    main()
