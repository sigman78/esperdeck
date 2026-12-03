#!/usr/bin/env python3
"""Print program status reports (OSC 7501, OSC 9;4) to drive the deck.

Run it on the remote host, inside the deck's session:

    python3 status_demo.py [scenario ...] [--speed X]

With no scenario it runs them all. Standard library only. The protocol
and the deck's rules: docs/program-status.md.
"""
import argparse
import base64
import os
import select
import sys
import time

ESC = "\x1b"
ST = ESC + "\\"
SPEED = 1.0


def out(s):
    sys.stdout.write(s)
    sys.stdout.flush()


def b64(text):
    return base64.b64encode(text.encode("utf-8")).decode("ascii")


def report(state, id=None, kind=None, progress=None, app=None, title=None,
           msg=None):
    pairs = [f"state={state}"]
    if id is not None:
        pairs.append(f"id={id}")
    if kind is not None:
        pairs.append(f"kind={kind}")
    if progress is not None:
        pairs.append(f"progress={progress}")
    if app is not None:
        pairs.append(f"app={app}")
    if title is not None:
        pairs.append(f"title={b64(title)}")
    if msg is not None:
        pairs.append(f"msg={b64(msg)}")
    out(f"{ESC}]7501;{':'.join(pairs)}{ST}")


def conemu(state, percent=None):
    tail = "" if percent is None else f";{percent}"
    out(f"{ESC}]9;4;{state}{tail}{ST}")


def prompt():
    out(f"{ESC}]133;A{ST}")


def say(text):
    out(f"\r\n# {text}\r\n")


def pause(seconds):
    time.sleep(seconds / SPEED)


def s_progress():
    say("root record, working 0..100%, then done")
    for p in range(0, 101, 5):
        report("working", app="rsync", progress=p, msg=f"photos/2026 {p}%")
        pause(0.2)
    report("done", app="rsync", msg="photos/2026 synced")
    pause(3)
    report("clear")


def s_indeterminate():
    say("working with no percent, then error")
    report("working", app="make", msg="building firmware")
    pause(4)
    report("error", app="make", msg="link failed: 3 undefined symbols")
    pause(4)
    report("clear")


def s_blocked():
    say("each blocked kind, then no kind")
    for kind, text in (("permission", "Run `make flash`?"),
                       ("question", "Which branch to deploy?"),
                       ("auth", "Touch your security key")):
        report("blocked", app="claude-code", kind=kind, msg=text)
        pause(3)
    report("blocked", app="deploy", progress=60, msg="waiting for review")
    pause(3)
    report("clear")


def s_tree():
    say("a tree: deploy with web and db children")
    report("working", app="deploy", title="Deploy prod")
    for i in range(0, 101, 20):
        report("working", id="web", title="web", progress=i)
        report("working", id="web/assets", progress=min(100, i + 20))
        report("working", id="db", app="psql", title="migrate",
               progress=i // 2)
        pause(0.6)
    report("done", id="web")
    report("blocked", id="db", app="psql", kind="permission",
           msg="Drop column `legacy`?")
    pause(4)
    report("clear", id="web")
    report("done", id="db", app="psql", msg="migrated")
    report("done", msg="deployed")
    pause(3)
    report("clear")


def reset_terminal():
    """RIS. Once an OSC 7501 report arrives the deck ignores OSC 9;4 until
    a full reset, so the 9;4 scenarios start with one. It clears the screen."""
    out(f"{ESC}c")


def s_conemu():
    reset_terminal()
    say("OSC 9;4 states 1 (percent), 4 (paused), 2 (error), 3 (busy), 0")
    for p in range(0, 61, 10):
        conemu(1, p)
        pause(0.3)
    conemu(4)
    pause(2)
    conemu(2)
    pause(2)
    conemu(3)
    pause(2)
    conemu(0)
    pause(1)


def s_takeover():
    reset_terminal()
    say("OSC 9;4 then OSC 7501: the deck stops mapping 9;4 until a reset")
    conemu(1, 30)
    pause(2)
    report("working", app="build", progress=10)
    pause(1)
    conemu(1, 90)               # ignored now
    pause(2)
    report("clear")
    reset_terminal()            # 9;4 maps again
    conemu(1, 90)
    pause(2)
    conemu(0)


def s_prompt():
    say("a new prompt (OSC 133;A) drops working and blocked, keeps done")
    report("working", id="job", progress=40)
    report("blocked", id="ask", kind="question")
    report("done", id="old", msg="finished earlier")
    pause(2)
    prompt()
    pause(3)
    report("clear")


def s_flood():
    say("flood: 2000 reports as fast as possible")
    for i in range(2000):
        report("working", id=f"f{i % 80}", progress=i % 101)
    pause(2)
    report("clear")


REFUSED = (
    ("no state", "progress=40"),
    ("bad id", "state=done:id=a//b"),
    ("bad base64", "state=done:msg=QUJDR"),
    ("control character", "state=done:msg=" + b64("tab\there")),
    ("over the limit", "state=done:msg=" + "A" * 5000),
)


def s_refused():
    say("refused reports: none of these should change anything")
    for label, payload in REFUSED:
        say(label)
        out(f"{ESC}]7501;{payload}{ST}")
        pause(1)


def s_query():
    say("support query (needs a real terminal on stdin)")
    if not sys.stdin.isatty():
        say("stdin is not a terminal: skipped")
        return
    import termios
    import tty
    fd = sys.stdin.fileno()
    saved = termios.tcgetattr(fd)
    try:
        tty.setraw(fd)
        out(f"{ESC}]7501;?{ST}{ESC}[c")
        got = b""
        end = time.time() + 2
        while time.time() < end and not got.rstrip().endswith(b"c"):
            ready, _, _ = select.select([fd], [], [], 0.1)
            if ready:
                got += os.read(fd, 256)
    finally:
        termios.tcsetattr(fd, termios.TCSADRAIN, saved)
    supported = b"]7501;?" in got
    say(f"OSC 7501 {'supported' if supported else 'not supported'}: {got!r}")


SCENARIOS = {
    "query": s_query,
    "progress": s_progress,
    "indeterminate": s_indeterminate,
    "blocked": s_blocked,
    "tree": s_tree,
    "conemu": s_conemu,
    "takeover": s_takeover,
    "prompt": s_prompt,
    "refused": s_refused,
    "flood": s_flood,
}


def main():
    global SPEED
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("scenario", nargs="*",
                    help="default: all, in this order: " + ", ".join(SCENARIOS))
    ap.add_argument("--speed", type=float, default=1.0,
                    help="2 runs twice as fast")
    args = ap.parse_args()
    unknown = [n for n in args.scenario if n not in SCENARIOS]
    if unknown:
        ap.error("unknown scenario: " + ", ".join(unknown))
    SPEED = max(args.speed, 0.01)
    for name in args.scenario or SCENARIOS:
        SCENARIOS[name]()
    say("done")


if __name__ == "__main__":
    main()
