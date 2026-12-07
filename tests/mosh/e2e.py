#!/usr/bin/env python3
"""mosh end to end through the sim's shell: SSH, the start-up command,
then UDP. Each case drives the headless sim against the sshd that
capture/sshd.sh starts, and checks no mosh-server is left behind.

    python tests/mosh/e2e.py IP CLIENT_KEY HOST_FP [--remote PREFIX] [CASE ...]

IP reaches the server; CLIENT_KEY and HOST_FP come from sshd.sh.
PREFIX runs a shell command on the server side (for example a WSL
launcher). Without it the leftover-server check is skipped.
"""

import argparse
import shlex
import shutil
import subprocess
import sys
import tempfile
import threading
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SIM = ROOT / "build-sim/sim/cyberdeck_sim.exe"
W = "/tmp/moshx"


def profiles(ip):
    def base(user="{user}"):
        return f"host={ip}\nport=2222\nuser={user}\nauth=key\nkey_id=deck\n"
    rows = [
        ("mosh", f"transport=mosh\nmosh_command={W}/mosh-server-wrap\n"),
        ("ssh", ""),
        ("no-mosh", "transport=mosh\n"),
        ("fake-noudp", f"transport=mosh\nmosh_command={W}/fake-noudp\n"),
        ("fake-badline", f"transport=mosh\nmosh_command={W}/fake-badline\n"),
        ("bad-locale", f"transport=mosh\nmosh_command={W}/mosh-server-wrap\n"
                       "mosh_locale=LANG=xx_XX.UTF-8\n"),
        ("noisy", f"transport=mosh\nmosh_command={W}/fake-noisy\n"),
        ("echo", f"transport=mosh\nmosh_command={W}/mosh-server-wrap\n"
                 "mosh_predict=always\n"),
        ("bad-user", "transport=mosh\n", "no-such-user"),
        # the profile's command: the shell must expand it, so the
        # screen shows 42 and never the literal text
        ("cmd", "command=echo cmd-$((40+2)); exec sleep 60\n"),
        ("cmd-fail", "command=no-such-command-on-deck\n"),
        ("mosh-cmd", f"transport=mosh\nmosh_command={W}/mosh-server-wrap\n"
                     "command=echo 'mosh cmd-'$((40+2)); exec sleep 60\n"),
        ("tmux", "command=tmux new -A -s decktest\n"),
    ]
    return "\n".join(f"[{r[0]}]\n{base(*r[2:])}{r[1]}" for r in rows)


def slot(n):
    keys = ["key:down"] * (n // 3) + ["key:right"] * (n % 3)
    return "".join(k + "|" for k in keys)


HOME = "key:esc|wait:400|expect:home|"
# sleep: steps wait in real time while the network works; the virtual
# clock stands still meanwhile.
UP = "key:enter|sleep:5000|wait:50|sleep:2500|wait:50|expect:session|"
END = "chord:Super+D|sleep:3000|wait:50|quit"
# A case is a drive string or a dict. Dict keys: "drive"; "log", text the
# sim must print; "at", (seconds after start, server command) pairs;
# "leaves", a mosh-server must still run at the end.
CASES = {
    "remote-exit": HOME + UP +
        "type:exit|key:enter|sleep:2500|wait:50|wait:1500|expect:home"
        "|expect-text:session ended|quit",
    "disconnect": HOME + UP +
        "chord:Super+D|wait:100|sleep:4000|wait:100|expect:home|quit",
    "reset": HOME + UP +
        "type:echo reset-ok|key:enter|sleep:1500|wait:50|chord:Super+R|wait:50"
        "|sleep:500|wait:50|chord:Super+D|sleep:3000|wait:50|quit",
    "ssh": HOME + slot(1) +
        "key:enter|sleep:4000|wait:50|expect:session|quit",
    "not-found": HOME + slot(2) +
        "key:enter|sleep:5000|wait:50|expect:connecting"
        "|expect-text:mosh-server was not found|quit",
    "no-udp": HOME + slot(3) +
        "key:enter|sleep:5000|wait:50|wait:6000|expect:connecting"
        "|expect-text:No reply over UDP port 60999|quit",
    "bad-line": HOME + slot(4) +
        "key:enter|sleep:5000|wait:50|expect:connecting"
        "|expect-text:bad MOSH CONNECT line|quit",
    "bad-locale": HOME + slot(5) +
        "key:enter|sleep:5000|wait:50|expect:connecting"
        "|expect-text:UTF-8 locale|quit",
    # an SSH failure on a mosh host keeps the SSH client's reason
    "ssh-auth": HOME + slot(8) +
        "key:enter|sleep:4000|wait:50|wait:500|expect:connecting"
        "|expect-text:Sign in refused: |quit",
    "noisy": HOME + slot(6) + UP + "chord:Super+D|sleep:3000|wait:50|quit",
    "cancel": HOME +
        "key:enter|wait:50|key:esc|sleep:5000|wait:100|wait:500|expect:home|quit",
    # the program sets application cursor mode and a title; Up must
    # reach it as SS3 A
    "keys-title": HOME + UP +
        "type:printf '\\033[?1h\\033]0;mosh-title\\007'; cat -v|key:enter|sleep:1500"
        "|wait:50|key:up|sleep:1500|wait:50|expect-term:^[OA"
        "|expect-title:mosh-title|" + END,
    "rejoin": {
        "drive": HOME + UP +
            "wifi:down|wait:500|wifi:up|wait:100|sleep:1500|wait:50"
            "|type:echo rejoin-$((40+2))|key:enter|sleep:2000|wait:50"
            "|expect-term:rejoin-42|" + END,
        "log": "network changed: new socket",
    },
    # a frozen server fills the session's key log. The keys go in bursts
    # that the task drains, so only the log can overflow. A drive step
    # holds under 64 bytes.
    "keys-full": {
        "drive": HOME + UP + "wait:3100|sleep:2000|wait:50|"
            + (("type:" + "k" * 50 + "|") * 20 + "wait:50|sleep:300|wait:50|") * 5
            + "expect-text:keys dropped|sleep:6000|wait:50|" + END,
        "at": [(9, "pkill -STOP mosh-server"), (15, "pkill -CONT mosh-server")],
    },
    # a frozen server: the toast, then the session carries on. The silence
    # toast yields to others, so the connect toast must expire first.
    "silent": {
        "drive": HOME + UP + "wait:3100|"
            "sleep:9000|wait:50|expect-text:no reply for|sleep:4000|wait:50"
            "|expect-text:server back after"
            "|type:echo back-$((1+1))|key:enter|sleep:2500|wait:50"
            "|expect-term:back-2|" + END,
        "at": [(10, "pkill -STOP mosh-server"), (19, "pkill -CONT mosh-server")],
    },
    # the remote shell exits while the menu covers the session
    "menu-end": {
        "drive": HOME + UP +
            "type:sleep 2; exit|key:enter|wait:50|key:f12|wait:600|expect:menu"
            "|sleep:4000|wait:50|wait:1500|expect:home|expect-text:session ended|quit",
        "log": "mosh ended",
    },
    # local echo: one echoed key proves the line. Then the server freezes.
    # It cannot draw the new keys, so only the guesses can.
    "echo-frozen": {
        "drive": HOME + slot(7) + UP + "wait:3100|type:echo x|sleep:1500|wait:50"
            "|expect-term:echo x|sleep:4500|wait:50|type:yz|sleep:300|wait:50"
            "|expect-term:echo xyz|sleep:4000|wait:50|key:enter|sleep:1500|wait:50"
            "|expect-term:xyz|" + END,
        "at": [(10.5, "pkill -STOP mosh-server"), (16, "pkill -CONT mosh-server")],
    },
    # a prompt that does not echo never shows the typed text. The server
    # freezes first, so even a short wrong guess would stay in view.
    "echo-secret": {
        "drive": HOME + slot(7) + UP +
            "type:read -s p|key:enter|sleep:3000|wait:50|type:hunter2|wait:50"
            "|expect-no-term:hunter2|sleep:1000|wait:50|expect-no-term:hunter2"
            "|sleep:3000|wait:50|key:enter|sleep:1500|wait:50"
            "|expect-no-term:hunter2|" + END,
        "at": [(9.5, "pkill -STOP mosh-server"), (12.5, "pkill -CONT mosh-server")],
    },
    # the profile's command runs in place of the shell, over SSH and mosh
    "cmd": HOME + slot(9) + "key:enter|sleep:4000|wait:50|expect:session"
        "|expect-term:cmd-42|" + END,
    "cmd-fail": HOME + slot(10) +
        "key:enter|sleep:4000|wait:50|wait:1500|expect:home"
        "|expect-text:command exit 127|quit",
    "mosh-cmd": HOME + slot(11) + UP + "expect-term:mosh cmd-42|" + END,
    # tmux new -A: a second connect finds the first one's shell
    "tmux": HOME + slot(12) + "key:enter|sleep:4000|wait:50|expect:session"
        "|type:M=tmux-$((40+2))|key:enter|sleep:1000|wait:50"
        "|chord:Super+D|sleep:3000|wait:50|wait:1500|" + HOME + slot(12) +
        "key:enter|sleep:4000|wait:50|expect:session"
        "|type:echo $M|key:enter|sleep:1500|wait:50|expect-term:tmux-42|" + END,
    # a kill of the server's per-connection sshd ends the link with no
    # EOF. Auto-reconnect signs in again and tmux new -A reattaches.
    "tmux-drop": {
        "drive": HOME + slot(12) + "key:enter|sleep:4000|wait:50|expect:session"
            "|type:M=tmux-$((40+2))|key:enter|sleep:7000|wait:50"
            "|expect-text:session dropped - reconnecting|wait:6000|sleep:5000"
            "|wait:50|wait:500|expect:session"
            "|type:echo $M|key:enter|sleep:1500|wait:50|expect-term:tmux-42|" + END,
        "at": [(9, "pkill -9 -f '^sshd: .*@'")],
    },
    # a user end that the frozen server never acks: the server stays
    "left": {
        "drive": HOME + UP +
            "sleep:3000|wait:50|chord:Super+D|wait:100|sleep:11000|wait:50"
            "|expect:home|expect-text:mosh-server not reached|quit",
        "at": [(9, "pkill -STOP mosh-server")],
        "leaves": True,
    },
}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("ip")
    ap.add_argument("key")
    ap.add_argument("fp")
    ap.add_argument("--user", default="")
    ap.add_argument("--remote", default="")
    ap.add_argument("cases", nargs="*")
    a = ap.parse_args()
    remote = shlex.split(a.remote)

    def on_server(cmd):
        if not remote:
            return ""
        r = subprocess.run(remote + ["sh", "-c", cmd], capture_output=True, text=True)
        return r.stdout.strip()

    user = a.user or on_server("id -un") or "user"
    fails = 0
    for name in a.cases or list(CASES):
        case = CASES[name] if isinstance(CASES[name], dict) else {"drive": CASES[name]}
        on_server("pkill -CONT mosh-server; pkill -f mosh-server; tmux kill-server; true")
        with tempfile.TemporaryDirectory() as tmp:
            store = Path(tmp) / "storage"
            (store / "keys").mkdir(parents=True)
            shutil.copy(a.key, store / "keys/deck.pem")
            (store / "profiles.ini").write_text(profiles(a.ip).replace("{user}", user))
            (store / "known_hosts.ini").write_text(f"{a.ip}:2222={a.fp}\n")
            (store / "settings.ini").write_text("[keys]\ndisconnect=Super+D\n")
            timers = [threading.Timer(t, on_server, [cmd]) for t, cmd in case.get("at", [])]
            for t in timers:
                t.start()
            p = subprocess.run([str(SIM), "--headless", "--no-fx", "--storage-dir",
                                str(store), "--drive", case["drive"]],
                               capture_output=True, text=True, timeout=120)
            for t in timers:
                t.cancel()
        left = on_server("pgrep mosh-server || true")
        if case.get("leaves") and remote:
            left = "" if left else "none"
            on_server("pkill -CONT mosh-server; pkill -f mosh-server; tmux kill-server; true")
        logged = case.get("log", "") in p.stderr
        ok = p.returncode == 0 and not left and logged
        fails += not ok
        why = ""
        if p.returncode:
            why = " " + (p.stderr.strip().splitlines() or [""])[-1]
        elif left:
            why = f" server left: {left}" if left != "none" else " no server left"
        elif not logged:
            why = f" no log line '{case['log']}'"
        print(f"{'PASS' if ok else 'FAIL'}  {name}{why}", flush=True)
    on_server("pkill -CONT mosh-server; pkill -f mosh-server; tmux kill-server; true")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
