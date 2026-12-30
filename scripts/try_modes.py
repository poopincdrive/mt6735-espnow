import sys, time, serial
port = sys.argv[1] if len(sys.argv) > 1 else "COM3"
# ESP32-C3 download/run mode is controlled by DTR/RTS at reset:
#   DTR=0,RTS=0 -> download; DTR=1 or RTS toggles -> run
# Try several sequences, each: set lines, reset via toggle, read 3s.
seqs = [
    ("DTR1_RTS1", True, True),
    ("DTR1_RTS0", True, False),
    ("DTR0_RTS1", False, True),
]
for name, dtr, rts in seqs:
    try:
        s = serial.Serial(port, 115200, timeout=0.2)
    except Exception as e:
        print(name, "OPEN_FAIL", e)
        time.sleep(1)
        continue
    s.dtr = dtr
    s.rts = rts
    time.sleep(0.2)
    # pulse reset-ish: toggle RTS high then back
    s.rts = not rts
    time.sleep(0.1)
    s.rts = rts
    time.sleep(0.3)
    s.reset_input_buffer()
    data = b""
    end = time.time() + 3
    while time.time() < end:
        c = s.read(4096)
        if c:
            data += c
    s.close()
    text = data.decode("utf-8", errors="replace")
    hits = [l for l in text.splitlines() if any(k in l for k in ("sniff","HELLO","tick","entry","boot:","rst:"))]
    print("=== %s LEN=%d ===" % (name, len(text)))
    for h in hits[:4]:
        print(" ", h)
