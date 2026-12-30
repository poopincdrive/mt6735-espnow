import sys, time, serial
port = sys.argv[1] if len(sys.argv) > 1 else "COM3"
secs = int(sys.argv[2]) if len(sys.argv) > 2 else 15
outfile = sys.argv[3] if len(sys.argv) > 3 else r"F:\espnow_test\capture.txt"
s = serial.Serial(port, 115200, timeout=0.1)
s.dtr = False
s.rts = False
end = time.time() + secs
data = b""
while time.time() < end:
    c = s.read(4096)
    if c:
        data += c
    else:
        time.sleep(0.02)
s.close()
with open(outfile, "wb") as f:
    f.write(data)
text = data.decode("utf-8", errors="replace")
lines = text.splitlines()
print("LEN=%d LINES=%d" % (len(text), len(lines)))
# show last meaningful lines
meaningful = [l for l in lines if any(k in l for k in ("HELLO","tick","sniff","ESP-NOW","rst:","boot:","entry","Guru","panic"))]
for l in meaningful[-25:]:
    print(l)
