import sys, time, serial
port = sys.argv[1] if len(sys.argv) > 1 else "COM3"
secs = int(sys.argv[2]) if len(sys.argv) > 2 else 12
outfile = sys.argv[3] if len(sys.argv) > 3 else r"F:\espnow_test\sniff_nr.txt"
s = serial.Serial(port, 115200, timeout=0.1)
s.dtr = False
s.rts = False
# DO NOT reset_input_buffer - keep everything from the first moment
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
for line in text.splitlines():
    if any(k in line for k in ("sniff", "ESP-NOW", "subtype", "hex:", "broadcast", "entry", "rst:", "boot:")):
        print(line)
