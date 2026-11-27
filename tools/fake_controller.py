#!/usr/bin/env python3
"""
fake_controller.py — pretends to be the Lookout ESP32 so ControllerLink can be tested without hardware.

It speaks exactly the protocol in the design doc (sections 4 and 5):
  - sends 22-byte type-1 packets at 50 Hz from UDP port 4211
  - broadcasts to 255.255.255.255:4210 until it receives a valid type-2 packet from Unity,
    then sends straight to Unity's IP; after 500 ms of silence it goes back to broadcasting
  - checks Unity's packets (magic, type, version, length, sequence) and measures round-trip time

Run it (Unity in Play mode, ControllerLink with UseKeyboard OFF):
    python tools/fake_controller.py
If nothing connects, try sending straight to this computer:
    python tools/fake_controller.py --target 127.0.0.1

Commands (type and press Enter):
    p            press PAUSE
    1 / 2 / 3    tap ground crew / helicopter / air tanker card
    u            tap an unknown card (card_type 255)
    r <0-1000>   set the radio knob          z <0-1000>  set the zoom slider
    pan <0-1000> hold pan at a value         sweep       pan sweeps back and forth (default)
    s            stop/start sending (simulates the controller dropping off Wi-Fi)
    q            quit
"""
import argparse
import socket
import struct
import sys
import threading
import time

GAME_PORT = 4210
CONTROLLER_PORT = 4211
HEARTBEAT_TIMEOUT = 0.5
SEND_HZ = 50

# '<' = little-endian, no padding. Field order and sizes are section 5 of the design doc.
#                  magic type ver seq  t_ms pan zoom radio pause card ctype status
UP = struct.Struct("<2s B B I I H H H B B B B")      # 22 bytes, controller -> game
#                  magic type ver seq  echo wind str static cue_cnt cue_id alarm state
DOWN = struct.Struct("<2s B B I I b B B B B B B")    # 19 bytes, game -> controller
assert UP.size == 22 and DOWN.size == 19

CUE_NAMES = {1: "crew sent", 2: "denied", 3: "fire out", 4: "crew failed"}
STATE_NAMES = {0: "menu", 1: "running", 2: "paused", 3: "ended"}

lock = threading.Lock()
state = {
    "pan": 0, "zoom": 0, "radio": 550, "sweep": True,
    "pause_count": 0, "card_count": 0, "card_type": 0,
    "sending": True,
    "peer": None, "last_rx": 0.0, "connected": False,
    "have_seq": False, "last_seq": 0,
    "sent": 0, "received": 0, "lost": 0, "stale": 0, "rtt_ms": None,
    "last_game": None, "cue_baseline": None,
}
start = time.monotonic()


def now_ms():
    return int((time.monotonic() - start) * 1000) & 0xFFFFFFFF


def receiver(sock):
    while True:
        try:
            data, (ip, _port) = sock.recvfrom(64)
        except socket.timeout:
            continue
        except OSError:
            return
        if len(data) != DOWN.size:
            continue
        magic, ptype, ver, seq, echo, wind, strength, static, cue_count, cue_id, alarm, gstate = DOWN.unpack(data)
        if magic != b"LK" or ptype != 2 or ver != 1:
            continue
        with lock:
            s = state
            if s["have_seq"]:
                diff = (seq - s["last_seq"]) & 0xFFFFFFFF
                if diff == 0 or diff >= 0x80000000:      # same as (int32)(seq - last) <= 0
                    s["stale"] += 1
                    continue
                s["lost"] += diff - 1
            s["have_seq"], s["last_seq"] = True, seq
            s["received"] += 1
            s["last_rx"] = time.monotonic()
            if not s["connected"]:
                s["connected"] = True
                s["cue_baseline"] = cue_count             # first packet: baseline, no cue event
                print(f"\n[connected] Unity at {ip}, sending direct")
            s["peer"] = ip
            sample = (now_ms() - echo) & 0xFFFFFFFF
            if sample < 5000:
                s["rtt_ms"] = sample if s["rtt_ms"] is None else s["rtt_ms"] + (sample - s["rtt_ms"]) / 8
            prev = s["last_game"]
            if cue_count != s["cue_baseline"]:
                s["cue_baseline"] = cue_count
                print(f"\n[cue] {cue_id} {CUE_NAMES.get(cue_id, '?')}")
            if prev is None or prev[2] != gstate:
                print(f"\n[state] {STATE_NAMES.get(gstate, gstate)}")
            if prev is None or prev[1] != alarm:
                print(f"\n[alarm] {'ON' if alarm else 'off'}")
            s["last_game"] = (wind, alarm, gstate, strength, static)


def sender(sock, target):
    seq = 0
    period = 1.0 / SEND_HZ
    next_t = time.monotonic()
    while True:
        next_t += period
        with lock:
            s = state
            # Heartbeat: 500 ms without a valid packet -> disconnected, back to broadcasting.
            if s["connected"] and time.monotonic() - s["last_rx"] > HEARTBEAT_TIMEOUT:
                s["connected"], s["have_seq"], s["peer"] = False, False, None
                print("\n[disconnected] no packets from Unity for 500 ms, broadcasting again")
            if s["sweep"]:
                t = (time.monotonic() - start) % 20.0                # 0 -> 1000 -> 0 every 20 s
                s["pan"] = int(t * 100) if t < 10 else int(1000 - (t - 10) * 100)
            dest = (s["peer"], GAME_PORT) if s["connected"] else (target, GAME_PORT)
            packet = UP.pack(b"LK", 1, 1, seq, now_ms(), s["pan"], s["zoom"], s["radio"],
                             s["pause_count"], s["card_count"], s["card_type"], 0b11)
            sending = s["sending"]
        if sending:
            try:
                sock.sendto(packet, dest)
                seq = (seq + 1) & 0xFFFFFFFF
                with lock:
                    state["sent"] += 1
            except OSError as e:
                print(f"\n[send error] {e}")
        time.sleep(max(0.0, next_t - time.monotonic()))


def status_printer():
    while True:
        time.sleep(2)
        with lock:
            s = state
            g = s["last_game"]
            out = "-" if g is None else f"wind {g[0]:+d} strength {g[3]} static {g[4]} state {STATE_NAMES.get(g[2], g[2])}"
            rtt = "-" if s["rtt_ms"] is None else f"{s['rtt_ms']:.0f} ms"
            print(f"[{'CONN' if s['connected'] else 'search'}{'' if s['sending'] else ', NOT SENDING'}] "
                  f"pan {s['pan']} zoom {s['zoom']} radio {s['radio']} | sent {s['sent']} rx {s['received']} "
                  f"lost {s['lost']} stale {s['stale']} rtt {rtt} | {out}")


def commands():
    for line in sys.stdin:
        parts = line.strip().split()
        if not parts:
            continue
        cmd, arg = parts[0].lower(), (parts[1] if len(parts) > 1 else None)
        with lock:
            s = state
            if cmd == "q":
                return
            elif cmd == "p":
                s["pause_count"] = (s["pause_count"] + 1) & 0xFF
            elif cmd in ("1", "2", "3", "u"):
                s["card_type"] = 255 if cmd == "u" else int(cmd)
                s["card_count"] = (s["card_count"] + 1) & 0xFF
            elif cmd in ("r", "z", "pan") and arg is not None and arg.isdigit():
                value = max(0, min(1000, int(arg)))
                key = {"r": "radio", "z": "zoom", "pan": "pan"}[cmd]
                s[key] = value
                if cmd == "pan":
                    s["sweep"] = False
            elif cmd == "sweep":
                s["sweep"] = True
            elif cmd == "s":
                s["sending"] = not s["sending"]
                print("sending OFF (Unity should show disconnected within 500 ms)" if not s["sending"] else "sending ON")
            else:
                print("unknown command; see the top of this file")


def main():
    ap = argparse.ArgumentParser(description="Fake Lookout controller")
    ap.add_argument("--target", default="255.255.255.255",
                    help="where to send while not connected (default: broadcast)")
    args = ap.parse_args()

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    sock.bind(("", CONTROLLER_PORT))
    sock.settimeout(0.1)

    print(f"Fake controller on UDP {CONTROLLER_PORT}, sending to {args.target}:{GAME_PORT}. Type q to quit.")
    for fn, fargs in ((receiver, (sock,)), (sender, (sock, args.target)), (status_printer, ())):
        threading.Thread(target=fn, args=fargs, daemon=True).start()
    commands()
    sock.close()


if __name__ == "__main__":
    main()
