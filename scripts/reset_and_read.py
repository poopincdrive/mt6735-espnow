import sys, time, serial
port = sys.argv[1] if len(sys.argv) > 1 else "COM3"
secs = int(sys.argv[2]) if len(sys.argv) > 2 else 10
s = serial.Serial(port, 115200, timeout=0.2)
# Toggle DTR/RTS in the sequence that takes ESP32-C3 out of download mode:
# set DTR=1,RTS=0 briefly then deassert, then read.
s.dtr = True
s.rts = False
time.sleep(0.1)
s.dtr = False
s.rts = False
time.sleep(0.3)
s.reset_input_buffer()
end = time.time() + secs
data = b""
while time.time() < end:
    c = s.read(4096)
    if c:
        data += c
s.close()
text = data.decode("utf-8", errors="replace")
print("LEN=%d" % len(text))
for line in text.splitlines():
    if any(k in line for k in ("sniff", "ESP-NOW", "rst:", "boot:", "entry", "Guru", "panic", "action", "subtype")):
        print(line)
