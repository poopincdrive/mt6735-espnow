import sys, time, serial
port = sys.argv[1] if len(sys.argv) > 1 else "COM3"
secs = int(sys.argv[2]) if len(sys.argv) > 2 else 4
s = serial.Serial(port, 115200, timeout=0.2)
s.dtr = False
s.rts = False
time.sleep(0.2)
s.reset_input_buffer()
end = time.time() + secs
data = b""
while time.time() < end:
    c = s.read(4096)
    if c:
        data += c
s.close()
text = data.decode("utf-8", errors="replace")
# Only print first boot cycle in full to see where it dies
lines = text.splitlines()
printed = 0
for line in lines:
    if "ESP-ROM" in line and printed > 0:
        break
    print(line)
    printed += 1
