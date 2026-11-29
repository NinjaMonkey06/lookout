"""
Lookout web page preview. No ESP32 needed.

Serves the real index.html and fakes the controller's endpoints with moving pot values,
a pretend Unity link and an in-memory calibration, using the same validation rules as the firmware.

Run (from the firmware folder):
    python mock_server.py
or point it at the page:
    python mock_server.py components/web/index.html
Then open http://localhost:8080
Type "t" + Enter in this window to simulate a card tap with a new random UID.
"""
import json, math, os, random, sys, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs

HERE = os.path.dirname(os.path.abspath(__file__))
CANDIDATES = [sys.argv[1]] if len(sys.argv) > 1 else [
    os.path.join(os.getcwd(), "components", "web", "index.html"),
    os.path.join(HERE, "components", "web", "index.html"),
    os.path.join(HERE, "index.html"),
]
PAGE = next((p for p in CANDIDATES if os.path.isfile(p)), None)
if PAGE is None:
    sys.exit("Could not find index.html. Pass its path: python mock_server.py path/to/index.html")

state = {
    "pot": [[0, 4095], [0, 4095], [0, 4095]],
    "servo": [1000, 1500, 2000],
    "cards": [[0x115C1A2E, 1], [0x137F3339, 2], [0xE24EAFAB, 3]],
    "last_uid": 0, "last_card": 255, "taps": 0, "pause": 0,
    "needle_us": None, "needle_until": 0.0,
}
t0 = time.time()

def raw_values():
    t = time.time() - t0
    return [int(2048 + 2000 * math.sin(t * 0.7)),
            int(2048 + 2000 * math.sin(t * 0.4 + 1)),
            int(2048 + 2000 * math.sin(t * 0.25 + 2))]

def calibrated(raw, cal):
    lo, hi = cal
    if hi <= lo: return 0
    return max(0, min(1000, (raw - lo) * 1000 // (hi - lo)))

def tap(uid=None):
    uid = uid or random.choice([c[0] for c in state["cards"]] + [random.getrandbits(32) | 1])
    known = [c for c in state["cards"] if c[0] == uid]
    state["last_uid"] = uid
    state["last_card"] = known[0][1] if known else 255
    state["taps"] = (state["taps"] + 1) & 0xFF
    print("  simulated tap: %08X (%s)" % (uid, "known" if known else "unknown"))

def status():
    raw = raw_values()
    t = time.time() - t0
    sent = int(t * 50); recv = int(t * 20)
    return {
        "raw": raw,
        "val": [calibrated(raw[i], state["pot"][i]) for i in range(3)],
        "pot": state["pot"], "servo": state["servo"],
        "pause": state["pause"], "taps": state["taps"], "card": state["last_card"],
        "uid": "%08X" % state["last_uid"], "rfid": True, "inputs": True,
        "net": {"sent": sent, "recv": recv, "lost": recv // 200, "rtt": 38, "rttmin": 21, "conn": True},
        "cards": [["%08X" % u, ty] for u, ty in state["cards"]],
    }

def to_int(form, key, lo, hi):
    try:
        v = int(form[key][0])
    except (KeyError, ValueError, IndexError):
        return None
    return v if lo <= v <= hi else None

class H(BaseHTTPRequestHandler):
    def log_message(self, fmt, *a): pass
    def send(self, code, body, ctype="text/plain"):
        data = body.encode() if isinstance(body, str) else body
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)
    def do_GET(self):
        if self.path == "/":
            self.send(200, open(PAGE, "rb").read(), "text/html")
        elif self.path == "/status":
            self.send(200, json.dumps(status()), "application/json")
        elif self.path == "/favicon.ico":
            self.send(204, b"")
        else:
            self.send(404, "not found")
    def do_POST(self):
        n = int(self.headers.get("Content-Length", 0))
        form = parse_qs(self.rfile.read(n).decode())
        if self.path == "/cal/pot":
            i, lo, hi = to_int(form, "idx", 0, 2), to_int(form, "min", 0, 65535), to_int(form, "max", 0, 65535)
            if None in (i, lo, hi):
                return self.send(400, "Rejected: pot, min and max must be whole numbers. Old values kept.")
            if lo >= hi or hi > 4095:
                return self.send(400, "Rejected: min must be below max, and max at most 4095. Old values kept.")
            state["pot"][i] = [lo, hi]; print("  pot %d saved: %d..%d" % (i, lo, hi))
            return self.send(200, "OK")
        if self.path == "/cal/servo":
            l, c, r = (to_int(form, k, 0, 65535) for k in ("left", "centre", "right"))
            if None in (l, c, r):
                return self.send(400, "Rejected: left, centre and right must be whole numbers. Old values kept.")
            ok = all(500 <= v <= 2500 for v in (l, c, r)) and (l < c < r or l > c > r)
            if not ok:
                return self.send(400, "Rejected: each value must be 500 to 2500 us, and centre must lie between left and right. Old values kept.")
            state["servo"] = [l, c, r]; print("  servo saved: %d / %d / %d us" % (l, c, r))
            return self.send(200, "OK")
        if self.path == "/servo/test":
            us, w = to_int(form, "us", 500, 2500), to_int(form, "w", -100, 100)
            if us is not None: print("  needle -> %d us" % us)
            elif w is not None: print("  needle -> saved position for wind %d" % w)
            else: return self.send(400, "Rejected: give us (500 to 2500) or w (-100 to 100).")
            return self.send(200, "OK")
        if self.path == "/card":
            try: uid = int(form["uid"][0], 16)
            except (KeyError, ValueError, IndexError): uid = 0
            ty = to_int(form, "type", 1, 3)
            if not (0 < uid <= 0xFFFFFFFF) or len(form["uid"][0]) > 8 or ty is None:
                return self.send(400, "Rejected: the UID must be 1 to 8 hex digits and the type 1, 2 or 3.")
            for c in state["cards"]:
                if c[0] == uid: c[1] = ty; break
            else:
                if len(state["cards"]) >= 16:
                    return self.send(400, "Rejected: the card registry is full (16 cards).")
                state["cards"].append([uid, ty])
            print("  card %08X -> type %d" % (uid, ty))
            return self.send(200, "OK")
        self.send(404, "not found")

def keys():
    for line in sys.stdin:
        if line.strip().lower() == "t": tap()

if __name__ == "__main__":
    threading.Thread(target=keys, daemon=True).start()
    print("Serving %s" % PAGE)
    print("Open http://localhost:8080   (type t + Enter here to simulate a card tap)")
    ThreadingHTTPServer(("127.0.0.1", 8080), H).serve_forever()
