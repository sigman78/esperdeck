#!/bin/sh
# An unprivileged sshd on port 2222 for e2e.py, the sim's mosh runs
# through the real shell. Needs the unpacked packages from capture.sh.
# It also writes a mosh-server wrapper and three fake start-up commands
# for the error cases. Prints the host key fingerprint the deck pins.
# With "path", the plain command mosh-server runs the wrapper, as on a
# host with mosh installed: for the deck, which cannot set mosh_command.
#
#   sh sshd.sh CLIENT_KEY_OUT [path]
set -e
OUT=${1:?usage: sshd.sh CLIENT_KEY_OUT [path]}
D=/tmp/deck-sshd
W=/tmp/moshx
mkdir -p $D
[ -f $D/host_ed25519 ] || ssh-keygen -q -t ed25519 -N '' -f $D/host_ed25519
[ -f $D/client ] || ssh-keygen -q -t rsa -b 3072 -m PEM -N '' -f $D/client
cat > $D/sshd_config <<EOF
Port 2222
ListenAddress 0.0.0.0
HostKey $D/host_ed25519
AuthorizedKeysFile $D/authorized_keys
PermitUserEnvironment yes
PasswordAuthentication no
KbdInteractiveAuthentication no
UsePAM no
PidFile $D/sshd.pid
StrictModes no
EOF

cat > $W/mosh-server-wrap <<'EOF'
#!/bin/sh
export LD_LIBRARY_PATH=/tmp/moshx/root/usr/lib/x86_64-linux-gnu
exec /tmp/moshx/root/usr/bin/mosh-server "$@"
EOF
cat > $W/fake-noudp <<'EOF'
#!/bin/sh
printf '\r\n\nMOSH CONNECT 60999 AAAAAAAAAAAAAAAAAAAAAA\r\n'
EOF
cat > $W/fake-badline <<'EOF'
#!/bin/sh
printf '\r\n\nMOSH CONNECT 60999 short-key\r\n'
EOF
cat > $W/fake-noisy <<'EOF'
#!/bin/sh
i=0
while [ $i -lt 300 ]; do echo "a chatty login script line $i"; i=$((i+1)); done
exec /tmp/moshx/mosh-server-wrap "$@"
EOF
chmod +x $W/mosh-server-wrap $W/fake-noudp $W/fake-badline $W/fake-noisy
mkdir -p $W/bin
ln -sf ../mosh-server-wrap $W/bin/mosh-server
if [ "$2" = path ]; then
    printf 'environment="PATH=%s/bin:/usr/local/bin:/usr/bin:/bin" ' $W > $D/authorized_keys
else
    : > $D/authorized_keys
fi
cat $D/client.pub >> $D/authorized_keys

[ -f $D/sshd.pid ] && kill "$(cat $D/sshd.pid)" 2>/dev/null || true
sleep 0.3
/usr/sbin/sshd -f $D/sshd_config -E $D/sshd.log
cp $D/client "$OUT"
cut -d' ' -f2 $D/host_ed25519.pub | base64 -d | sha256sum | cut -d' ' -f1
