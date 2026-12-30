import sys, time, serial
port = sys.argv[1] if len(sys.argv) > 1 else "COM3"
secs = int(sys.argv[2]) if len(sys.argv) > 2 else 20
outfile = sys.argv[3] if len(sys.argv) > 3 else r"F:\espnow_test\sniff_capture.txt"
s = serial.Serial(port, 115200, timeout=0.1)
# Keep lines high so the board stays in RUN mode (not download)
s.dtr = True
s.rts = True
time.sleep(0.5)
s.reset_input_buffer()
end = time.time() + secs
data = b""
while time.time() < end:
    c = s.read(4096)
    if c:
        data += c
s.close()
with open(outfile, "wb") as f:
    f.write(data)
text = data.decode("utf-8", errors="replace")
print("LEN=%d" % len(text))
hits = [l for l in text.splitlines() if any(k in l for k in ("sniff", "ESP-NOW", "subtype", "hex:", "broadcast", "non-ESP"))]
for h in hits[:40]:
    print(h)
