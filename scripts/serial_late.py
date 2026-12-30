import sys, time, serial
port = sys.argv[1] if len(sys.argv) > 1 else "COM3"
# Wait 6s after opening (let any open-time reset settle), then read 8s
s = serial.Serial(port, 115200, timeout=0.2)
s.dtr = False
s.rts = False
time.sleep(6.0)          # discard startup/restart storm window
s.reset_input_buffer()
end = time.time() + 8
data = b""
while time.time() < end:
    c = s.read(4096)
    if c:
        data += c
s.close()
text = data.decode("utf-8", errors="replace")
print("LEN=%d" % len(text))
for line in text.splitlines():
    if any(k in line for k in ("HELLO", "tick", "sniff", "ESP-NOW", "Guru", "panic", "rst:", "boot:")):
        print(line)
