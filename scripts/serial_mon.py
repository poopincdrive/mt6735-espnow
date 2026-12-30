import sys, time, serial

port = sys.argv[1] if len(sys.argv) > 1 else "COM3"
secs = int(sys.argv[2]) if len(sys.argv) > 2 else 8

s = serial.Serial(port, 115200, timeout=0.2)
# Do not toggle DTR/RTS (avoid resetting the board on open)
s.dtr = False
s.rts = False
time.sleep(0.3)
s.reset_input_buffer()

end = time.time() + secs
data = b""
while time.time() < end:
    chunk = s.read(4096)
    if chunk:
        data += chunk
    else:
        time.sleep(0.05)
s.close()

text = data.decode("utf-8", errors="replace")
print("TOTAL_LEN=%d" % len(text))
# Show only meaningful lines (skip boot ROM spam)
for line in text.splitlines():
    if any(k in line for k in ("HELLO", "tick", "sniff", "ESP-NOW", "Guru", "panic", "rst:", "abort", "Backtrace")):
        print(line)
