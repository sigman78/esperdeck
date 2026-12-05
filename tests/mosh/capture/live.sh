#!/bin/sh
# Starts a real mosh-server for a live run of mosh_live (or the sim's
# --mosh path) and prints its MOSH CONNECT line. Needs the unpacked
# packages from capture.sh. The server runs an interactive sh in a
# neutral environment and binds to every address, so the Windows side
# can reach it at the WSL address.
#
#   sh live.sh [PORT]
set -e
W=/tmp/moshx
LIB=$W/root/usr/lib/x86_64-linux-gnu
PORT=${1:-60020}
cd "$W"
env -i PATH=/usr/bin:/bin HOME=/tmp LANG=C.UTF-8 PS1='$ ' LD_LIBRARY_PATH=$LIB \
    ./root/usr/bin/mosh-server new -i 0.0.0.0 -p "$PORT" -c 256 -- /bin/sh -i \
    2>/dev/null | grep "MOSH CONNECT"
