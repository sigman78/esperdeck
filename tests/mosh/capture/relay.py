import json
import select
import socket
import sys
import time

lp, sp, out, dur = int(sys.argv[1]), int(sys.argv[2]), sys.argv[3], float(sys.argv[4])
c = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
c.bind(("127.0.0.1", lp))
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.connect(("127.0.0.1", sp))
client = None
end = time.time() + dur
with open(out, "w") as f:
    while time.time() < end:
        r, _, _ = select.select([c, s], [], [], 0.1)
        for sock in r:
            data, addr = sock.recvfrom(4096)
            if sock is c:
                client = addr
                s.send(data)
                d = "c2s"
            else:
                if client:
                    c.sendto(data, client)
                d = "s2c"
            f.write(json.dumps({"dir": d, "hex": data.hex()}) + "\n")
            f.flush()
