#!/bin/sh
# Records one short real mosh session for the host suite: the real
# mosh-client talks to the real mosh-server through relay.py, which logs
# every datagram. Needs a Debian or Ubuntu shell and no root: the mosh
# packages are unpacked, not installed. Ubuntu 20.04 gives mosh 1.3.2,
# whose transport matches 1.4.0 and master.
#
# The environment is neutral (env -i), so nothing from the account that
# runs it lands in the capture. The session key is throwaway.
#
#   sh capture.sh            then copy /tmp/moshx/capture.jsonl and
#                            /tmp/moshx/key.txt next to this script,
#                            and run gen_capture.py.
set -e
W=/tmp/moshx
HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$W/debs" "$W/root"
cd "$W/debs"
[ -n "$(ls ./*.deb 2>/dev/null)" ] || apt-get download mosh libprotobuf17 libutempter0
for d in ./*.deb; do dpkg -x "$d" "$W/root"; done
cd "$W"

LIB=$W/root/usr/lib/x86_64-linux-gnu
OUT=$W/capture.jsonl
rm -f "$OUT"
line=$(env -i PATH=/usr/bin:/bin HOME=/tmp LANG=C.UTF-8 LD_LIBRARY_PATH=$LIB \
    ./root/usr/bin/mosh-server new -i 127.0.0.1 -p 60011 -c 256 -- \
    /bin/sh "$HERE/session.sh" \
    2>/dev/null | grep "MOSH CONNECT")
port=$(echo "$line" | awk '{print $3}')
key=$(echo "$line" | awk '{print $4}')
echo "$key" > "$W/key.txt"
python3 "$HERE/relay.py" 61011 "$port" "$OUT" 11 &
RP=$!
sleep 0.3
(sleep 1; printf 'x'; sleep 9) | env -i PATH=/usr/bin:/bin HOME=/tmp LANG=C.UTF-8 \
    TERM=xterm-256color MOSH_KEY="$key" LD_LIBRARY_PATH=$LIB \
    script -qfc "stty cols 80 rows 24; ./root/usr/bin/mosh-client 127.0.0.1 61011" \
    /dev/null > "$W/client_tty.txt" 2>&1 || true
wait $RP
wc -l "$OUT"
