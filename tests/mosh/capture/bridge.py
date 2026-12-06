#!/usr/bin/env python3
"""LAN bridge for testing mosh on the deck against a server the deck
cannot reach itself (a NAT'd VM). Forwards TCP for SSH and a UDP port
range for mosh, counts datagrams each way, and can drop all UDP to fake
an outage.

    python bridge.py TARGET_IP [--tcp 2222] [--udp 60001-60010] [--ctl 2299]

The deck connects to this machine's LAN address. The control port takes
one line per connection: "drop on", "drop off", "loss PCT" (random loss
both ways), "blip MS" (drop everything for MS, then log how soon each
side sends again), "stats" or "zero".
"""

import argparse
import random
import select
import socket
import sys
import threading
import time


def pump(a, b):
    try:
        while True:
            d = a.recv(65536)
            if not d:
                break
            b.sendall(d)
    except OSError:
        pass
    for s in (a, b):
        try:
            s.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass


def tcp_forward(port, target):
    ls = socket.socket()
    ls.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    ls.bind(("0.0.0.0", port))
    ls.listen(4)
    while True:
        c, addr = ls.accept()
        try:
            u = socket.create_connection((target, port), timeout=5)
            u.settimeout(None)
        except OSError as e:
            print(f"tcp {addr[0]}: upstream failed: {e}", flush=True)
            c.close()
            continue
        print(f"tcp {addr[0]}:{addr[1]} connected", flush=True)
        threading.Thread(target=pump, args=(c, u), daemon=True).start()
        threading.Thread(target=pump, args=(u, c), daemon=True).start()


class Udp:
    def __init__(self, target, lo, hi):
        self.lock = threading.Lock()
        self.drop = False
        self.loss = 0
        self.restored = None        # time of the last blip's end
        self.first = {}             # direction -> ms after restore
        self.ports = {}
        for p in range(lo, hi + 1):
            down = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            down.bind(("0.0.0.0", p))
            up = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            up.connect((target, p))
            self.ports[p] = {"down": down, "up": up, "client": None}
        self.zero()

    def zero(self):
        with self.lock:
            self.c = {"to_server": 0, "to_deck": 0, "bytes_to_deck": 0,
                      "dropped": 0, "client_moves": 0}

    def stats(self):
        with self.lock:
            return " ".join(f"{k} {v}" for k, v in self.c.items()) + \
                f" drop {'on' if self.drop else 'off'} loss {self.loss}%"

    def run(self):
        socks = {}
        for p, e in self.ports.items():
            socks[e["down"]] = (p, True)
            socks[e["up"]] = (p, False)
        while True:
            r, _, _ = select.select(list(socks), [], [], 1.0)
            for s in r:
                p, from_deck = socks[s]
                e = self.ports[p]
                try:
                    data, addr = s.recvfrom(4096)
                except OSError:
                    continue
                with self.lock:
                    if self.drop or (self.loss and random.randrange(100) < self.loss):
                        self.c["dropped"] += 1
                        continue
                    d = "to_server" if from_deck else "to_deck"
                    if self.restored is not None and d not in self.first:
                        self.first[d] = (time.time() - self.restored) * 1000
                        print(f"blip: first {d} {self.first[d]:.0f} ms after restore",
                              flush=True)
                    if from_deck:
                        if e["client"] and e["client"] != addr:
                            self.c["client_moves"] += 1
                        e["client"] = addr
                        self.c["to_server"] += 1
                    elif e["client"]:
                        self.c["to_deck"] += 1
                        self.c["bytes_to_deck"] += len(data)
                try:
                    if from_deck:
                        e["up"].send(data)
                    elif e["client"]:
                        e["down"].sendto(data, e["client"])
                except OSError:
                    pass


def control(port, udp):
    ls = socket.socket()
    ls.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    ls.bind(("127.0.0.1", port))
    ls.listen(2)
    while True:
        c, _ = ls.accept()
        cmd = c.recv(256).decode(errors="replace").strip()
        if cmd == "drop on":
            udp.drop = True
        elif cmd == "drop off":
            udp.drop = False
        elif cmd == "zero":
            udp.zero()
        elif cmd.startswith("loss "):
            udp.loss = int(cmd.split()[1])
        elif cmd.startswith("blip "):
            ms = int(cmd.split()[1])
            with udp.lock:
                udp.drop = True
                udp.restored = None
                udp.first = {}
            time.sleep(ms / 1000)
            with udp.lock:
                udp.drop = False
                udp.restored = time.time()
        print(f"ctl {cmd!r}: {udp.stats()}", flush=True)
        c.sendall((udp.stats() + "\n").encode())
        c.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("target")
    ap.add_argument("--tcp", type=int, default=2222)
    ap.add_argument("--udp", default="60001-60010")
    ap.add_argument("--ctl", type=int, default=2299)
    a = ap.parse_args()
    lo, hi = (int(x) for x in a.udp.split("-"))
    udp = Udp(a.target, lo, hi)
    threading.Thread(target=tcp_forward, args=(a.tcp, a.target), daemon=True).start()
    threading.Thread(target=control, args=(a.ctl, udp), daemon=True).start()
    threading.Thread(target=udp.run, daemon=True).start()
    print(f"bridge: tcp {a.tcp}, udp {lo}-{hi} -> {a.target}; control 127.0.0.1:{a.ctl}",
          flush=True)
    while True:
        time.sleep(10)
        print(f"udp {udp.stats()}", flush=True)


if __name__ == "__main__":
    sys.exit(main())
