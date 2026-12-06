#!/bin/sh
# Starts mosh-server with a tmux pane running CMD (default: cases.sh)
# and prints the MOSH CONNECT line. Needs the unpacked mosh packages
# from ../capture.sh and tmux on the host.
#
#   sh run.sh PORT [CMD...]
set -e
H=$(cd "$(dirname "$0")" && pwd)
W=/tmp/moshx
LIB=$W/root/usr/lib/x86_64-linux-gnu
PORT=$1; shift
CMD=${*:-sh $H/cases.sh}
tmux -L conf kill-server 2>/dev/null || true
cd "$W"
env -i PATH=/usr/bin:/bin HOME=/tmp LANG=C.UTF-8 LD_LIBRARY_PATH=$LIB \
    ./root/usr/bin/mosh-server new -i 0.0.0.0 -p "$PORT" -c 256 -- \
    env -u LD_LIBRARY_PATH tmux -L conf -f "$H/tmux.conf" new-session -s conf "$CMD" \
    2>/dev/null | grep "MOSH CONNECT"
