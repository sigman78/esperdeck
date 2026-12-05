"""lossy_relay.py -- a UDP relay that drops, delays and reorders, for
live runs of mosh_live against a real mosh-server.

  python3 lossy_relay.py LISTEN_PORT SERVER_PORT SECONDS
          [--drop PCT] [--delay MS] [--jitter MS] [--seed N] [--log FILE]

The client talks to LISTEN_PORT on every address; the server is on
127.0.0.1. Prints how many datagrams each way were sent and dropped.
--log writes each datagram as "c2s HEX" or "s2c HEX" (dg_dump reads it).
"""
import argparse
import heapq
import random
import select
import socket
import time


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("listen", type=int)
    ap.add_argument("server", type=int)
    ap.add_argument("seconds", type=float)
    ap.add_argument("--drop", type=float, default=0)
    ap.add_argument("--delay", type=float, default=0)
    ap.add_argument("--jitter", type=float, default=0)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--log")
    a = ap.parse_args()
    rng = random.Random(a.seed)
    log = open(a.log, "w") if a.log else None

    c = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    c.bind(("0.0.0.0", a.listen))
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.connect(("127.0.0.1", a.server))
    client = None
    queue = []
    n = 0
    count = {"c2s": [0, 0], "s2c": [0, 0]}
    end = time.time() + a.seconds
    while time.time() < end:
        now = time.time()
        while queue and queue[0][0] <= now:
            _, _, way, data = heapq.heappop(queue)
            if way == "c2s":
                s.send(data)
            elif client:
                c.sendto(data, client)
        wait = 0.01 if not queue else max(0.0, min(0.01, queue[0][0] - now))
        r, _, _ = select.select([c, s], [], [], wait)
        for sock in r:
            try:
                data, addr = sock.recvfrom(4096)
            except ConnectionRefusedError:      # the server has exited
                continue
            way = "c2s" if sock is c else "s2c"
            if sock is c:
                client = addr
            count[way][0] += 1
            if log:
                log.write("%s %s\n" % (way, data.hex()))
            if rng.random() * 100 < a.drop:
                count[way][1] += 1
                continue
            at = now + (a.delay + rng.random() * a.jitter) / 1000.0
            n += 1
            heapq.heappush(queue, (at, n, way, data))
    for way, (seen, dropped) in count.items():
        print("%s: %d seen, %d dropped" % (way, seen, dropped))


if __name__ == "__main__":
    main()
