#!/usr/bin/env python3
"""Shell-flow regression via the simulator's --drive hook.

Each scenario walks a screen flow, asserts the active screen (and important
published overlay text), then ends with `quit`. A mismatch, crash, or timeout
fails the scenario. Keyboard steps where possible - tile coordinates go
stale. Only the `touch` scenario uses them, and it lists its points.
Each scenario gets a fresh temporary copy of sim_storage.example.
Run from the repo root after building the simulator:

    python tools/sim_regress.py [-k PATTERN] [-j N] [--window] [simulator]

The scenarios run headless, side by side: no window, and a wait costs
no wall time. `-k` keeps the scenarios whose name matches a regular
expression. `--window` shows each run in a window at real speed.
"""

import argparse
import re
import subprocess
import sys
import shutil
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SIM_DEFAULT = ROOT / "build-sim/sim/cyberdeck_sim.exe"


def timeout_s(script, window):
    """Per-scenario budget. In a window, steps fire about 450 ms apart
    after a 2.5 s boot delay. That budget scales with the script.
    A headless run takes a second or two."""
    return 8 + 0.6 * (script.count("|") + 1) if window else 30

PAD_OPEN = ("key:esc|wait:400|tap:744,24|wait:500|key:left|key:down|key:down"
            "|key:enter|wait:300|expect-text:Create keystore"
            "|key:enter|wait:300|expect:unlock")
PAD_MAKE = (PAD_OPEN + "|type:1234|key:enter|wait:300|type:1234|sleep:2500"
            "|wait:700|expect:menu|expect-text:Lock deck")

HUB = ("key:esc|wait:400|expect:home|key:up|key:right|key:enter|wait:500"
       "|expect:menu")
WIFI_OPEN = (HUB + "|key:right|key:enter|wait:300|expect-text:Setup / Wi-Fi"
             "|key:right|key:enter|wait:400|expect:wifiprov")
WIFI_SECTION = HUB + "|key:right|key:enter|wait:300|expect-text:Setup / Wi-Fi"
# The first tile is the joined network; the second is Workshop.
WIFI_SECOND = WIFI_SECTION + "|key:down|key:right|key:enter|wait:400|expect:wifinet"
WIFI_HAND = (WIFI_SECTION + "|key:right|key:right|key:enter|wait:400"
             "|expect:wifiadd")
# With the fake BLE service HOME has a Pair pill, so walk right to Setup.
KBD_HUB = ("key:esc|wait:400|expect:home|key:up|key:right|key:right|key:right"
           "|key:enter|wait:500|expect:menu")
KBD_SECTION = (KBD_HUB + "|key:right|key:right|key:enter|wait:300"
               "|expect-text:Setup / Keyboard")
# The first tile is Keychron K2; the second is Logitech K380.
KBD_SECOND = KBD_SECTION + "|key:down|key:right|key:enter|wait:400|expect:kbddev"
PAIR_OPEN = "key:esc|wait:400|expect:home|key:b|wait:200|expect:pairing"
EDIT_DROPS_KEY = (
    "key:esc|wait:400|expect:home|key: |wait:400|expect:host|key:right"
    "|key:enter|wait:400|expect:profile|key:tab|key:tab|key:tab|key:tab"
    "|key:enter|wait:200|key:tab|key:tab|key:tab|key:tab|key:tab"
    "|key:enter"
    "|wait:400|expect:ask|expect-text:Delete key id_missing?"
    "|expect-text:Keep key")

# Esc first: skips the boot splash, harmless if HOME is already up.
# Never send a bare Enter on HOME - it would start a real SSH connect.
SCENARIOS = {
    # boot -> HOME, arrow navigation, profile reload + wifi kick keys
    "home-nav":
        "key:esc|wait:400|expect:home|expect-text:CYBERDECK sim"
        "|key:right|key:down|key:left|key:up|key:r|key:w"
        "|wait:600|expect:home|quit",
    # An unchanged form leaves on one Esc, with no question.
    "editor-roundtrip":
        "key:esc|wait:400|expect:home|key:n|wait:500|expect:profile"
        "|expect-text:New host|key:esc|wait:500|expect:home|quit",
    "editor-typing":
        "key:esc|wait:400|key:n|wait:400|expect:profile|type:wxz|key:left"
        "|type:y|expect-text:wxyz|key:bs|expect-text:wxz|key:esc|wait:300"
        "|expect:profile|key:tab|type:bob|key:tab|type:h|key:tab|type:x"
        "|type:5|expect-text:225|key:esc|key:esc"
        "|wait:300|expect:ask|key:esc|wait:300|expect:profile|quit",
    "editor-new":
        "key:esc|wait:400|expect:home|key:n|wait:400|expect:profile"
        "|type:nas|key:tab|type:me|key:tab|type:10.0.0.9|key:tab|key:tab"
        "|key:tab|key:tab|type:pw|key:tab|key:enter|wait:200|expect-text:On"
        "|key:tab|key:tab|key:enter|wait:500|expect:home|expect-text:me@10.0.0.9|quit",
    "editor-dup":
        "key:esc|wait:400|key:n|wait:400|type:example|key:tab|type:me"
        "|key:tab|type:h|key:tab|key:tab|key:tab|key:tab|key:tab|key:tab|key:tab"
        "|key:enter"
        "|wait:300|expect:profile|expect-text:That name is in use.|quit",
    "editor-edit":
        "key:esc|wait:400|expect:home|key: |wait:400|expect:host"
        "|key:right|key:enter|wait:400|expect:profile|expect-text:Edit example"
        "|type:2|key:tab|key:tab|key:tab|key:tab|key:tab|key:tab|key:tab"
        "|key:tab|key:tab|key:enter|wait:500|expect:host|expect-text:example2|quit",
    # The Via chips (docs/mosh.md, "Profiles") take one tab stop.
    "editor-via":
        "key:esc|wait:400|expect:home|key: |wait:400|expect:host"
        "|key:right|key:enter|wait:400|expect:profile|expect-text:Via"
        "|key:tab|key:tab|key:tab|key:tab|key:tab|key:right|key:enter"
        "|key:tab|key:tab|key:tab|key:tab|key:tab|key:enter|wait:500|expect:host"
        "|expect-text:host saved|quit",
    # A mosh host shows the Echo control right of Command, the tab stop
    # after it. Enter steps it: off, adaptive, always.
    "editor-echo":
        "key:esc|wait:400|expect:home|key: |wait:400|expect:host"
        "|key:right|key:enter|wait:400|expect:profile"
        "|key:tab|key:tab|key:tab|key:tab|key:tab|key:right|key:enter"
        "|expect-text:Echo|key:tab|key:tab|key:tab|key:tab|key:enter"
        "|expect-text:adaptive|key:tab|key:enter|wait:500|expect:host"
        "|expect-text:host saved|key:esc|wait:400|expect:home|key: |wait:400"
        "|expect:host|key:right|key:enter|wait:400|expect:profile"
        "|expect-text:adaptive|quit",
    # Command is the tab stop after Show. A saved command is in the form
    # on the next edit (the ini keeps it, conn_profile_t does not).
    "editor-command":
        "key:esc|wait:400|expect:home|key: |wait:400|expect:host"
        "|key:right|key:enter|wait:400|expect:profile|expect-text:Command"
        "|key:tab|key:tab|key:tab|key:tab|key:tab|key:tab|key:tab|key:tab"
        "|type:tmux new -A -s deck|key:tab|key:enter|wait:500|expect:host"
        "|expect-text:host saved|key:esc|wait:400|expect:home|key: |wait:400"
        "|expect:host|key:right|key:enter|wait:400|expect:profile"
        "|expect-text:tmux new -A -s deck|quit",
    # Save is off. A tap there does nothing. A tap hides the focus ring,
    # so the question page needs a left key first.
    "editor-bad-port":
        "key:esc|wait:400|key:n|wait:400|type:nas|key:tab|type:me|key:tab"
        "|type:h|key:tab|key:bs|key:bs"
        "|expect-text:Port: a number from 1 to 65535."
        "|key:esc|wait:300|tap:744,24|wait:300|expect:profile"
        "|expect-text:Port: a number|type:99999|expect-text:Port: a number"
        "|key:esc|key:esc|wait:300|expect:ask|key:left|key:right|key:enter"
        "|wait:400|expect:home|quit",
    "editor-discard":
        "key:esc|wait:400|expect:home|key:n|wait:400|expect:profile"
        "|type:abcd|key:esc|key:esc|wait:300|expect:ask"
        "|expect-text:Discard the changes?|expect-text:The new host is not stored."
        "|key:enter|wait:300|expect:profile|expect-text:abcd|key:esc|wait:300"
        "|expect:ask|key:right|key:enter|wait:500|expect:home"
        "|expect-no-text:abcd|quit",
    "editor-key":
        "key:esc|wait:400|key:n|wait:400|type:nas|key:tab|type:me|key:tab"
        "|type:h|key:tab|key:tab|key:enter|wait:300"
        "|expect-text:none stored|expect-text:No stored key. Setup"
        "|expect-text:Passphrase|key:esc|wait:300|expect:ask|key:right"
        "|key:enter|wait:400|expect:home|quit",
    # Sign-in steps password -> each stored key -> password, with the
    # place in that list. An edit opens on the host's own key.
    "editor-signin-step":
        "key:esc|wait:400|expect:home|key: |wait:400|expect:host"
        "|key:right|key:enter|wait:400|expect:profile"
        "|expect-text:key id_b|expect-text:3/3|expect-text:Passphrase"
        "|key:tab|key:tab|key:tab|key:tab|key:enter|wait:200"
        "|expect-text:1/3|expect-text:Password|key:enter|wait:200"
        "|expect-text:key id_a|expect-text:2/3|key:enter|wait:200"
        "|expect-text:key id_b|quit",
    # Points (100x30 grid): 200,72 Name; 300,120 Host; 230,168 Sign-in.
    "editor-tap":
        "key:esc|wait:400|expect:home|key:n|wait:400|expect:profile"
        "|tap:200,72|wait:200|type:zz|expect-text:zz|tap:300,120|wait:200"
        "|type:hh|expect-text:hh|tap:230,168|wait:300|expect-text:none stored"
        "|key:esc|wait:300|expect:ask|key:left|key:right|key:enter"
        "|wait:400|expect:home|quit",
    # HOME -> Setup pill -> the hub; also verifies the published overlay
    # is the hub frame, catching an accidental second ui_present().
    "config-menu-roundtrip":
        "key:esc|wait:400|expect:home|key:up|key:right|key:enter"
        "|wait:500|expect:menu|expect-text:Setup|expect-text:1 stored"
        "|expect-text:HomeAP|expect-no-text:127.0.0.1|key:esc|wait:500"
        "|expect:home|quit",
    # Hub tiles, row-major, three columns: Hosts, Wi-Fi, Keyboard (off),
    # CRT FX, Motion FX, System, Keystore, Saver. An FX tile says "on"
    # while any of its effects is on. Two switches flip and a chip picks
    # Phosphor. System no longer holds the saver timeout.
    "config-pages":
        "key:esc|wait:400|expect:home|key:up|key:right|key:enter"
        "|wait:500|expect:menu|expect-no-text:scanlines"
        "|key:down|key:enter|wait:300|expect-text:Setup / CRT FX"
        "|key:enter|wait:200|key:down|key:enter|wait:200"
        "|key:down|key:left|key:left|key:left|key:right|key:enter|wait:200"
        "|key:esc|wait:400|expect-no-text:phosphor"
        "|key:right|key:enter|wait:300|expect-text:Setup / Motion FX"
        "|expect-text:Wobble|key:esc|wait:300|key:right|key:enter|wait:300"
        "|expect-text:Setup / System|expect-text:Font size"
        "|expect-no-text:Saver + lock|key:esc|wait:300"
        "|expect:menu|key:esc|wait:500|expect:home|quit",
    # A switch shows its new word at once.
    "config-switch":
        "key:esc|wait:400|expect:home|key:up|key:right|key:enter"
        "|wait:500|expect:menu|key:down|key:right|key:right|key:enter"
        "|wait:300|expect-text:Setup / System|key:down|key:left"
        "|expect-text:On"
        "|key:enter|wait:300|expect-text:Off|key:enter|wait:300"
        "|expect-text:On|key:esc|wait:300|key:esc|wait:500|expect:home|quit",
    # The Saver page holds the switch and the timeout. Off, the hub tile
    # says so and an idle HOME stays up.
    "config-saver":
        "key:esc|wait:400|expect:home|key:up|key:right|key:enter"
        "|wait:500|expect:menu|key:down|key:down|key:right|key:enter"
        "|wait:300|expect-text:Setup / Saver|expect-text:Saver + lock"
        "|expect-text:On|key:enter|wait:300|expect-text:Off"
        "|key:esc|wait:400|expect:menu|key:esc|wait:500|expect:home"
        "|wait:185000|expect:home|quit",
    # A destructive action asks on its own page; Cancel is the default.
    # A new font size asks too, and the active size does nothing.
    "config-destructive":
        "key:esc|wait:400|expect:home|key:up|key:right|key:enter"
        "|wait:500|expect:menu|key:down|key:right|key:right|key:enter"
        "|wait:300|expect-text:Setup / System|key:down|key:down|key:down"
        "|key:down|key:down|key:left|key:enter|wait:300|expect:ask"
        "|expect-text:Clear every pinned host key?|key:enter|wait:300"
        "|expect:menu|expect-text:Setup / System"
        "|key:enter|wait:300|expect:ask|key:right|key:enter|wait:300"
        "|expect:menu|expect-text:Setup / System|expect-text:host keys"
        "|key:up|key:up|key:up|key:up|key:up|key:enter|wait:300"
        "|expect:menu"
        "|key:right|key:enter|wait:300|expect:ask"
        "|expect-text:Restart with the 10x20 font?|key:esc|wait:300"
        "|expect:menu|expect-text:Font size"
        "|key:enter|wait:300|key:right|key:enter|wait:300|expect:menu"
        "|expect-text:saved|key:esc|wait:300|key:esc|wait:500|expect:home|quit",
    # Touch: a finger-down alone does nothing; a long press opens the host
    # page; empty space does nothing. Points: 130,64 first HOME tile;
    # 744,24 Setup pill; 130,80 first hub tile; 40,24 header back.
    "touch":
        "key:esc|wait:400|expect:home|press:130,64|wait:300|expect:home"
        "|release:130,64|hold:130,64|wait:500|expect:host"
        "|key:esc|wait:500|expect:home|tap:744,24|wait:500|expect:menu"
        "|expect-text:1 stored|press:130,80|wait:300|expect-text:1 stored"
        "|release:130,80|tap:400,300|wait:300|expect-text:1 stored"
        "|tap:130,80|wait:400|expect-text:From phone"
        "|tap:400,300|wait:300|expect-text:From PC"
        "|tap:40,24|wait:400|expect-text:1 stored|tap:40,24|wait:500"
        "|expect:home|quit",
    # The remote names the session. A terminal reset keeps the title. A new
    # connect forgets it, even one that fails. A string with no number or
    # an OSC 9 progress report is not a title.
    "title-feed":
        "key:esc|wait:400|expect:home|expect-title:"
        "|feed:\\e]2;user@box: ~\\a|expect-title:user@box: ~"
        "|feed:\\e]0;caf\\xc3\\xa9 \\xe2\\x9c\\x93\\e\\\\"
        "|expect-title:caf\\xc3\\xa9 \\xe2\\x9c\\x93"
        "|feed:\\e]foo\\a\\e]9;4;1;50\\a\\e]9;hello\\a"
        "|expect-title:caf\\xc3\\xa9 \\xe2\\x9c\\x93"
        "|feed:\\ec|expect-title:caf\\xc3\\xa9 \\xe2\\x9c\\x93"
        "|tap:130,64|wait:150|expect:connecting|expect-title:"
        "|key:esc|sleep:300|wait:700|expect:home|quit",
    # Notifications reach the history while a connect has the stack. On
    # HOME there is no session to keep them for. The same text again joins
    # the newest entry, and an OSC 9 progress report is not a notification.
    # A burst overflows the terminal's four pending slots: the newest four
    # stay and the rest count as missed. HOME ends the history.
    "notes-feed":
        "key:esc|wait:400|expect:home|expect-notes:0,0,0"
        "|feed:\\e]9;stray\\a|wait:200|expect-notes:0,0,0"
        "|tap:130,64|wait:150|expect-stack:connecting"
        "|feed:\\e]9;backup done\\a\\e]777;notify;Build;finished\\a"
        "|wait:200|expect-notes:2,2,0"
        "|feed:\\e]777;notify;Build;finished\\a\\e]9;4;1;50\\a"
        "|wait:200|expect-notes:2,2,0"
        "|feed:\\e]9;a\\a\\e]9;b\\a\\e]9;c\\a\\e]9;d\\a\\e]9;e\\a\\e]9;f\\a"
        "|wait:200|expect-notes:6,6,2"
        "|key:esc|sleep:300|wait:700|expect:home|expect-notes:0,0,0|quit",
    # A session with no transport (session:up) has the terminal on top.
    # A notification raises a card with the host name. A tap takes the
    # card down and marks the entry read. An untouched card leaves when
    # its time is up and the entry stays unread.
    "notes-card":
        "key:esc|wait:400|expect:home|session:up|wait:300"
        "|expect-stack:session|wait:3500"
        "|feed:\\e]777;notify;Build;finished\\a|wait:200|expect-text:Build"
        "|expect-text:finished|expect-text:example|expect-notes:1,1,0"
        "|tap:780,10|wait:200|expect-no-text:Build|expect-notes:1,0,0"
        "|feed:\\e]9;second\\a|wait:200|expect-text:second|wait:9000"
        "|expect-no-text:second|expect-notes:2,1,0|quit",
    # The toast keeps the top row and the card starts under it. A tap on
    # the top row misses the card. A second notification joins the card
    # as a count. A key does not take the card down.
    "notes-card-toast":
        "key:esc|wait:400|expect:home|session:up|wait:300"
        "|expect-text:F12 or long-press|feed:\\e]9;one\\a|wait:200"
        "|expect-text:one|expect-text:F12 or long-press|tap:780,10"
        "|wait:200|expect-text:one|feed:\\e]9;two\\a|wait:200"
        "|expect-text:two|expect-text:+1|key:x|wait:200|expect-text:two"
        "|tap:780,40|wait:200|expect-no-text:two|expect-notes:2,1,0|quit",
    # With the sheet on top no card goes up. Back on the terminal one
    # note says how many arrived. F12 takes a live card down unread.
    "notes-away":
        "key:esc|wait:400|expect:home|session:up|wait:3500"
        "|key:f12|wait:300|expect-stack:session,menu"
        "|feed:\\e]9;one\\a\\e]9;two\\a|wait:300|expect-no-text:two"
        "|expect-notes:2,2,0|key:esc|wait:300|expect-stack:session"
        "|expect-text:2 notifications - F12 to read|wait:3500"
        "|feed:\\e]9;three\\a|wait:200|expect-text:three|key:f12|wait:300"
        "|expect-no-text:three|key:esc|wait:300|expect-no-text:three"
        "|expect-no-text:F12 to read|expect-notes:3,3,0|quit",
    # The sheet shows the title the remote set, and "not set" before. Its
    # Notifications part counts the unread entries and opens the history.
    # The page lists them, newest first. Leaving it marks all read: the
    # part then shows the count, and the terminal gets no return note.
    "notes-sheet":
        "key:esc|wait:400|expect:home|session:up|wait:300|key:f12|wait:300"
        "|expect-stack:session,menu|expect-text:Title|expect-text:not set"
        "|expect-text:none|feed:\\e]0;deck@lab: ~/src\\a|wait:300"
        "|expect-text:deck@lab: ~/src|expect-no-text:not set"
        "|feed:\\e]9;one\\a\\e]777;notify;Build;done\\a|wait:300"
        "|expect-text:2 new|key:right|key:enter|wait:300"
        "|expect-stack:session,menu,notes"
        "|expect-text:Session / Notifications|expect-text:Build"
        "|expect-text:done|expect-text:one|expect-notes:2,2,0"
        "|key:esc|wait:300|expect-stack:session,menu|expect-notes:2,0,0"
        "|expect-no-text:new|key:esc|wait:300|expect-stack:session"
        "|expect-no-text:F12 to read|quit",
    # The page says how many notifications a burst lost; the note does not
    # follow the person out. Enter goes back: Clear needs an arrow key
    # first. Clear empties the history and the missed count.
    "notes-clear":
        "key:esc|wait:400|expect:home|session:up|wait:300"
        "|feed:\\e]9;a\\a\\e]9;b\\a\\e]9;c\\a\\e]9;d\\a\\e]9;e\\a\\e]9;f\\a"
        "|wait:300|expect-notes:4,4,2|key:f12|wait:300|key:right|key:enter|wait:300"
        "|expect-stack:session,menu,notes"
        "|expect-text:2 more came too fast to keep.|expect-text:Clear"
        "|key:enter|wait:300|expect-stack:session,menu"
        "|expect-notes:4,0,2|expect-no-text:came too fast"
        "|key:enter|wait:300|expect-stack:session,menu,notes"
        "|key:right|key:enter|wait:300|expect-notes:0,0,0"
        "|expect-text:Cleared"
        "|expect-text:No notifications in this session."
        "|key:esc|wait:300|expect-stack:session,menu|expect-text:none"
        "|expect-no-text:Cleared|quit",
    # Popup time "stay": the card has no timer. It is up after the longest
    # timed setting would have taken it down. F12 takes it down, and so
    # does a tap. The setting reaches settings.ini.
    "notes-stay":
        HUB + "|key:down|key:right|key:right|key:enter|wait:300"
        "|expect-text:Setup / System|expect-text:Popup time"
        "|key:down|key:down|key:down|key:right|key:right"
        "|key:right|key:enter|wait:300|key:esc|wait:300|key:esc|wait:500"
        "|expect:home|session:up|wait:3500|feed:\\e]9;stayhere\\a"
        "|wait:16500|expect-text:stayhere|key:f12|wait:300"
        "|expect-stack:session,menu|key:esc|wait:300"
        "|expect-stack:session|expect-no-text:stayhere"
        "|feed:\\e]9;tapme\\a|wait:16500|expect-text:tapme"
        "|tap:780,10|wait:200|expect-no-text:tapme|quit",
    # Quiet, set from inside the session: no card and no return note.
    # The history and the sheet count the entry. The setting reaches
    # settings.ini.
    "notes-quiet":
        "key:esc|wait:400|expect:home|session:up|wait:3500"
        "|feed:\\e]9;cardup\\a|wait:200|expect-text:cardup|key:f12"
        "|wait:300|key:down|key:enter|wait:500|key:down|key:right"
        "|key:right|key:enter|wait:300|expect-text:Setup / System"
        "|key:down|key:down|key:right|key:enter|wait:300"
        "|key:esc|wait:300|key:esc|wait:300|key:esc|wait:300"
        "|expect-stack:session|feed:\\e]9;quietone\\a|wait:300"
        "|expect-no-text:quietone|expect-notes:2,2,0|key:f12|wait:300"
        "|expect-text:2 new|feed:\\e]9;covered\\a|wait:300"
        "|expect-text:3 new|key:esc|wait:300|expect-stack:session"
        "|expect-no-text:F12 to read|expect-no-text:covered"
        "|expect-notes:3,3,0|quit",
    # The deck reads the popup time from settings.ini at start. A 4 s
    # card is gone when the default 8 s card would still be up.
    "notes-load":
        "key:esc|wait:400|expect:home|session:up|wait:3500"
        "|feed:\\e]9;shortcard\\a|wait:300|expect-text:shortcard"
        "|wait:5200|expect-no-text:shortcard|expect-notes:1,1,0|quit",
    # The card slides in from the right edge and back out. 80 ms after
    # the arrival the end of the body is still past the edge. A card
    # whose time is up stays in sight on its way out. The policy took
    # the second card down 50 ms before the check.
    "notes-card-motion":
        "key:esc|wait:400|expect:home|session:up|wait:3500"
        "|feed:\\e]9;finished, 3 warnings\\a|wait:80"
        "|expect-no-text:warnings|expect-text:warnings"
        "|wait:5000|expect-no-text:warnings"
        "|feed:\\e]9;second\\a|wait:4050|expect-text:second"
        "|expect-no-text:second|expect-notes:2,2,0|quit",
    # "Lock deck" from inside the session takes the session off the stack.
    # The gate pad is alone, and the history is gone.
    "notes-lock-deck":
        PAD_MAKE + "|key:esc|wait:300|key:esc|wait:500|expect:home"
        "|session:up|wait:3500|feed:\\e]9;one\\a|wait:300"
        "|expect-notes:1,1,0|key:f12|wait:300|key:down|key:enter"
        "|wait:500|key:left|key:down|key:down|key:enter|wait:300"
        "|expect-text:Lock deck|key:enter|wait:500|expect-stack:unlock"
        "|expect-notes:0,0,0|quit",
    # A notification inside the passthrough wrapper of tmux arrives: the
    # first ESC of the payload ends the DCS string. Plain DCS data does
    # not make one.
    "notes-wrapped":
        "key:esc|wait:400|expect:home|session:up|wait:3500"
        "|feed:\\x1bPnot a note\\x1b\\x5c|wait:300|expect-notes:0,0,0"
        "|feed:\\x1bPtmux;\\x1b\\x1b]777;notify;Build;wrapped\\x07"
        "|feed:\\x1b\\x5c|wait:300|expect-notes:1,1,0"
        "|expect-text:Build|expect-text:wrapped|expect-no-text:tmux|quit",
    # A dropped session reconnects: the history stays, and the new session
    # says what arrived in between. HOME ends the history.
    "notes-reconnect":
        "key:esc|wait:400|expect:home|session:up|wait:300"
        "|feed:\\e]9;one\\a|wait:200|expect-notes:1,1,0|session:drop"
        "|wait:400|expect-stack:connecting|expect-notes:1,1,0"
        "|feed:\\e]9;two\\a|wait:200|session:up|wait:300"
        "|expect-stack:session|expect-text:1 notification - F12 to read"
        "|expect-notes:2,2,0|session:drop|wait:400"
        "|expect-stack:connecting"
        "|key:esc|sleep:300|wait:700|expect:home|expect-notes:0,0,0|quit",
    # A drop under the history page ends the session, as under the sheet.
    # The history goes with the session.
    "notes-drop":
        "key:esc|wait:400|expect:home|session:up|wait:300"
        "|feed:\\e]9;one\\a|wait:200|key:f12|wait:300|key:right|key:enter"
        "|wait:300|expect-stack:session,menu,notes|expect-notes:1,1,0"
        "|session:drop"
        "|sleep:300|wait:700|expect:home|expect-notes:0,0,0|quit",
    # Setup > System turns notifications off: the history keeps nothing,
    # and the sheet and the page say so.
    "notes-off":
        HUB + "|key:down|key:right|key:right|key:enter|wait:300"
        "|expect-text:Setup / System|expect-text:Notifications"
        "|key:down|key:down|key:enter|wait:300"
        "|key:esc|wait:300|key:esc|wait:500|expect:home|session:up|wait:300"
        "|feed:\\e]9;one\\a|wait:200|expect-notes:0,0,0|key:f12|wait:300"
        "|expect-text:off|key:right|key:enter|wait:300"
        "|expect-stack:session,menu,notes"
        "|expect-text:Notifications are off: Setup, System.|quit",
    # The history stays through the retries of a connect. A lock ends it.
    "notes-lock":
        PAD_MAKE + "|key:esc|wait:300|key:esc|wait:500|expect:home"
        "|tap:130,64|wait:300|expect:connecting|feed:\\e]9;one\\a|wait:200"
        "|expect-notes:1,1,0|wait:20000|expect:connecting"
        "|expect-notes:1,1,0|wait:165000|sleep:300|wait:700|expect:saver"
        "|expect-notes:0,0,0|quit",
    # One tap on a tile connects. The fixture edit points it at a closed
    # loopback port. Esc cancels; the SSH thread needs real time to stop.
    "tap-connect":
        "key:esc|wait:500|expect:home|tap:130,64|wait:150"
        "|expect:connecting|key:esc|sleep:300|wait:700|expect:home|quit",
    # A digit is the Nth tile of the page. Digits past the list and arrows
    # past the last row or page do nothing. Paging itself needs more hosts
    # than the app holds; the lab frames and tests/ui cover it.
    "home-digit-and-edges":
        "key:esc|wait:500|expect:home|key:9|key:down|key:down|key:down"
        "|key:right|key:right|key:left|key:up|key:up|key:up|wait:200"
        "|expect:home|key:1|wait:150|expect:connecting|key:esc|sleep:300"
        "|wait:700|expect:home|quit",
    "pad-create":
        PAD_OPEN + "|expect-text:Choose a new code|type:1234|key:enter"
        "|wait:300|expect-text:Enter the new code again|type:1234"
        "|sleep:2500|wait:700|expect:menu|expect-text:Lock deck|quit",
    "pad-lock-unlock":
        PAD_MAKE + "|key:up|key:enter|wait:400|expect:unlock|expect-text:Deck locked"
        "|key:esc|wait:200|expect:unlock|type:1234|sleep:2500|wait:700"
        "|expect:home|quit",
    # A keyboard types the code with HIDKEY events, not the old byte events.
    # One run uses main-row digits and an erase, one the keypad with Num Lock.
    "pad-unlock-keyboard":
        PAD_MAKE + "|key:up|key:enter|wait:400|expect:unlock|chord:1|chord:2"
        "|chord:9|chord:Backspace|chord:3|chord:4|sleep:2500|wait:700"
        "|expect:home|quit",
    "pad-unlock-keypad":
        PAD_MAKE + "|key:up|key:enter|wait:400|expect:unlock|kbd:num"
        "|chord:KP1|chord:KP2|chord:KP3|chord:KP4|sleep:2500|wait:700"
        "|expect:home|quit",
    "pad-unlock-tap-drops":
        PAD_MAKE + "|key:up|key:enter|wait:400|expect:unlock|type:1234"
        "|sleep:2500|wait:100|expect:home|tap:130,64|wait:200|expect:home"
        "|wait:700|tap:130,64|wait:150|expect:connecting|key:esc|sleep:300"
        "|wait:700|quit",
    "pad-unlock-held-touch-drops":
        PAD_MAKE + "|key:up|key:enter|wait:400|expect:unlock|type:1234"
        "|press:130,64|sleep:2500|wait:800|expect:home|tap:130,64|wait:200"
        "|expect:home|tap:130,64|wait:150|expect:connecting|key:esc"
        "|sleep:300|wait:700|quit",
    "pad-wrong-code":
        PAD_MAKE + "|key:up|key:enter|wait:400|expect:unlock|type:9999|sleep:2500"
        "|wait:700|expect:unlock|expect-text:wrong code|quit",
    "pad-mismatch":
        PAD_OPEN + "|type:1234|key:enter|wait:300|type:1235|sleep:200|wait:300"
        "|expect:unlock|expect-text:The codes do not match"
        "|expect-text:Choose a new code|quit",
    "pad-short":
        PAD_OPEN + "|type:12|key:enter|wait:300"
        "|expect-text:At least 4 characters|quit",
    # Points (8x16 grid): 316,152 key 1; 396,152 key 2; 476,152 key 3;
    # 316,232 key 4; 476,392 OK; 40,24 header back.
    "pad-touch":
        PAD_OPEN + "|tap:316,152|tap:396,152|tap:476,152|tap:316,232"
        "|wait:300|tap:476,392|wait:300|expect-text:Enter the new code again"
        "|tap:40,24|wait:400|expect:menu|expect-text:Create keystore|quit",
    "pad-cancel":
        PAD_OPEN + "|key:esc|wait:400|expect:menu|expect-text:Create keystore"
        "|key:esc|wait:400|expect:menu|key:esc|wait:500|expect:home|quit",
    # Space opens the host page. Enter or a digit would connect.
    "host-page":
        "key:esc|wait:400|expect:home|key: |wait:400|expect:host"
        "|expect-text:example|expect-text:Connect|expect-text:192.168.1.10"
        "|expect-text:not pinned yet|key:esc|wait:400|expect:home|quit",
    # Delete is two keys right of Connect. It asks first; Cancel is the
    # default. The second pass confirms.
    "host-delete":
        "key:esc|wait:400|expect:home|expect-text:me@192.168.1.10"
        "|expect-text:ops@10.0.0.5|key: |wait:400"
        "|expect:host|key:right|key:right|key:enter|wait:400|expect:ask"
        "|expect-text:Delete example?|key:enter|wait:400|expect:host"
        "|key:enter|wait:400|expect:ask|key:right|key:enter|wait:500"
        "|expect:home|expect-no-text:me@192.168.1.10"
        "|expect-text:ops@10.0.0.5|quit",
    # Down from Connect reaches Move later (Move earlier is off on the
    # first host). Then the first HOME tile is the other host.
    "host-move":
        "key:esc|wait:400|expect:home|key: |wait:400|expect:host"
        "|expect-text:192.168.1.10|key:down|key:enter"
        "|wait:400|expect:host|expect-text:192.168.1.10|key:esc|wait:400"
        "|expect:home|key: |wait:400|expect:host|expect-text:10.0.0.5|quit",
    "connect-panel":
        "key:esc|wait:500|expect:home|tap:130,64|wait:150|expect:connecting"
        "|expect-text:Connecting to example|expect-text:Wi-Fi  HomeAP"
        "|expect-text:me@127.0.0.1 port 1|expect-text:Cancel"
        "|tap:20,20|wait:200|expect:connecting|key:left"
        "|sleep:4000|wait:700|expect-text:Retrying example"
        "|expect-text:Next try in|key:esc|sleep:300|wait:700|expect:home|quit",
    "connect-cancel-tap":
        "key:esc|wait:500|expect:home|tap:130,64|wait:150|expect:connecting"
        "|tap:264,280|wait:200|expect-text:Cancelling"
        "|sleep:300|wait:700|expect:home|quit",
    "connect-cancel-enter":
        "key:esc|wait:500|expect:home|tap:130,64|wait:150|expect:connecting"
        "|key:left|key:enter|wait:200|expect-text:Cancelling"
        "|sleep:300|wait:700|expect:home|quit",
    "connect-failed":
        "key:esc|wait:500|expect:home|tap:130,64|wait:300|expect:connecting"
        "|expect-text:No session on example"
        "|expect-text:Key 'id_missing' cannot be read"
        "|expect-text:me@127.0.0.1 port 22|expect-text:Back"
        "|expect-text:Try again|expect-text:Edit host|key:esc|wait:300"
        "|expect:home|quit",
    "connect-failed-back-tap":
        "key:esc|wait:500|expect:home|tap:130,64|wait:300|expect-text:Try again"
        "|tap:256,280|wait:300|expect:home|expect-text:me@127.0.0.1|quit",
    "connect-failed-again":
        "key:esc|wait:500|expect:home|tap:130,64|wait:300|expect-text:Try again"
        "|key:left|key:enter|wait:300|expect:connecting"
        "|expect-text:Key 'id_missing' cannot be read"
        "|tap:372,280|wait:300|expect:connecting"
        "|expect-text:Key 'id_missing' cannot be read|quit",
    "connect-failed-edit":
        "key:esc|wait:500|expect:home|tap:130,64|wait:300|expect-text:Edit host"
        "|tap:508,280|wait:300|expect:profile|expect-text:Edit example"
        "|key:esc|wait:300|expect:home|expect-text:me@127.0.0.1|quit",
    "connect-failed-edit-discard":
        "key:esc|wait:500|expect:home|tap:130,64|wait:300|expect-text:Edit host"
        "|key:left|key:right|key:enter|wait:300|expect:profile|type:2"
        "|key:esc|key:esc|wait:300|expect:ask|key:right|key:enter|wait:400"
        "|expect:home|expect-text:example|quit",
    "connect-failed-idle-locks":
        PAD_MAKE + "|key:esc|wait:300|key:esc|wait:500|expect:home"
        "|tap:130,64|wait:300|expect-text:Try again|wait:170000"
        "|expect-text:Try again|wait:15000|expect:saver|key:esc|wait:400"
        "|expect:unlock|expect-text:Deck locked|quit",
    "idle-locks-host-page":
        PAD_MAKE + "|key:esc|wait:300|key:esc|wait:500|expect:home"
        "|hold:130,64|wait:500|expect:host|wait:185000|expect:saver|key:esc|wait:400"
        "|expect:unlock|expect-text:Deck locked|quit",
    "idle-locks-setup":
        PAD_MAKE + "|wait:185000|expect:saver|key:esc|wait:400"
        "|expect:unlock|expect-text:Deck locked|quit",
    "idle-locks-retry-loop":
        PAD_MAKE + "|key:esc|wait:300|key:esc|wait:500|expect:home"
        "|tap:130,64|wait:300|expect:connecting|wait:185000|sleep:300"
        "|wait:700|expect:saver|key:esc|wait:400|expect:unlock|quit",
    "idle-locks-import":
        PAD_MAKE + "|key:esc|wait:300|expect:menu|key:up|key:up|key:left"
        "|key:enter|wait:300|expect-text:Setup / Hosts|key:right|key:enter"
        "|wait:400|expect:sshimport|wait:185000|expect:saver|key:esc|wait:400"
        "|expect:unlock|quit",
    "idle-no-store-keeps-passwords":
        "key:esc|wait:400|expect:home|wait:185000|expect:saver|key:esc"
        "|wait:400|expect:home|key: |wait:400|expect:host"
        "|expect-text:password, stored|quit",
    # Each saver comes up by name and runs. A key after the grace wakes
    # the deck onto HOME.
    "saver-styles":
        "key:esc|wait:400|expect:home|saver:fire|wait:2500"
        "|expect-saver:fire|saver:life|wait:2500|expect-saver:life"
        "|saver:sparks|wait:2500|expect-saver:sparks|saver:snow|wait:2500"
        "|expect-saver:snow|saver:rain|wait:2500"
        "|expect-saver:rain|key:esc|wait:400|expect:home|quit",
    # A deck with no time yet: every saver runs with no clock to draw.
    "saver-no-clock":
        "key:esc|wait:400|expect:home|clock:off|saver:fire|wait:4000"
        "|saver:life|wait:12000|saver:sparks|wait:4000|saver:snow"
        "|wait:32000|expect-saver:snow|saver:rain"
        "|wait:4000|expect-saver:rain|key:esc|wait:400|expect:home|quit",
    # Setup > Saver ticks the savers. Fire goes on, then the rain goes
    # off. The file keeps the list, and the idle deck shows the fire.
    "saver-tick":
        "key:esc|wait:400|expect:home|key:up|key:right|key:enter"
        "|wait:500|expect:menu|key:down|key:down|key:right|key:enter"
        "|wait:300|expect-text:Setup / Saver|expect-text:paints the clock"
        "|key:down|key:down|key:left|key:left"
        "|key:right|key:enter|wait:300|key:left|key:enter|wait:300"
        "|key:esc|wait:300|expect:menu|key:esc|wait:500|expect:home"
        "|wait:185000|expect:saver|expect-saver:fire|quit",
    # An untick of the only ticked saver changes nothing.
    "saver-last-stays":
        "key:esc|wait:400|expect:home|key:up|key:right|key:enter"
        "|wait:500|expect:menu|key:down|key:down|key:right|key:enter"
        "|wait:300|expect-text:Setup / Saver|key:down|key:down|key:left"
        "|key:left|key:enter|wait:300"
        "|expect-text:one saver stays on|key:esc|wait:300|key:esc"
        "|wait:500|expect:home|wait:185000|expect:saver"
        "|expect-saver:rain|quit",
    # A saver switched off in settings.ini stays down over an idle HOME.
    "saver-off-load":
        "key:esc|wait:400|expect:home|wait:185000|expect:home|quit",
    # The deck reads the list from settings.ini at start.
    "saver-on-load":
        "key:esc|wait:400|expect:home|wait:185000|expect:saver"
        "|expect-saver:life|quit",
    # A list with no name a saver has gives the rain.
    "saver-on-unknown":
        "key:esc|wait:400|expect:home|wait:185000|expect:saver"
        "|expect-saver:rain|quit",
    # Two savers on take turns of two minutes. The savers that are off
    # get no turn. The second the deck goes idle picks the first one.
    # The virtual clock makes that second the same in every run.
    "saver-turns":
        "key:esc|wait:400|expect:home|wait:185000|expect:saver"
        "|expect-saver:fire|wait:121000|expect-saver:snow"
        "|wait:120000|expect-saver:fire|wait:120000"
        "|expect-saver:snow|key:esc|wait:400|expect:home|quit",
    "idle-no-store-stays":
        "key:esc|wait:400|expect:home|key: |wait:400|expect:host"
        "|wait:185000|expect:host|quit",
    "editor-key-keep":
        EDIT_DROPS_KEY + "|key:right|key:enter|wait:400|expect:host"
        "|expect-text:host saved|quit",
    "editor-key-delete":
        EDIT_DROPS_KEY + "|key:right|key:right|key:enter|wait:400"
        "|expect:host|expect-text:host saved, key deleted|quit",
    "editor-key-back":
        EDIT_DROPS_KEY + "|key:enter|wait:400|expect:profile|key:esc"
        "|wait:400|expect:ask|expect-text:Discard the changes?|quit",
    "host-delete-key":
        "key:esc|wait:400|expect:home|key: |wait:400|expect:host"
        "|key:right|key:right|key:enter|wait:400|expect:ask"
        "|expect-text:The entry and its SSH key files go.|quit",
    "host-delete-shared-key":
        "key:esc|wait:400|expect:home|key: |wait:400|expect:host"
        "|key:right|key:right|key:enter|wait:400|expect:ask"
        "|expect-text:The entry goes. Its key stays in use.|quit",
    # The release after a hold must not connect.
    "hold-opens-host":
        "key:esc|wait:400|expect:home|hold:130,64|wait:400|expect:host"
        "|release:130,64|wait:400|expect:host|expect-text:Connect"
        "|key:esc|wait:400|expect:home|quit",
    # Points (8x16): 40,24 back bar; 400,300 empty; 100,90 tile; 100,448 Forget.
    "wifiprov-esc":
        WIFI_OPEN + "|expect-text:Add network (phone)|expect-text:Join this Wi-Fi:"
        "|expect-text:CYBERDECK-SIM|expect-text:Proof code:|expect-text:1A2B3C4D"
        "|expect-text:Waiting for the phone|expect-text:scan with the app"
        "|key:esc|wait:400|expect:home|quit",
    "wifiprov-back-tap":
        WIFI_OPEN + "|tap:400,300|wait:300|expect:wifiprov"
        "|tap:40,24|wait:400|expect:home|quit",
    "import-phone":
        HUB + "|key:enter|wait:300|expect-text:Setup / Hosts|key:right"
        "|key:enter|wait:400"
        "|expect:sshimport|expect-text:Import from phone"
        "|expect-text:Join this Wi-Fi:|expect-text:DECK-SETUP-SIM"
        "|expect-text:Wi-Fi password:|expect-text:Open in a browser:"
        "|expect-text:Waiting for a browser|expect-text:scan to join"
        "|key:esc|wait:400|expect:home|quit",
    "import-pc-back-tap":
        HUB + "|key:enter|wait:300|key:right|key:right|key:enter|wait:400"
        "|expect:sshimport|expect-text:Import from PC"
        "|expect-text:Open on your PC:|expect-text:Proof code:"
        "|expect-text:Plain HTTP. Use it on a network you trust."
        "|expect-text:scan to open|tap:400,300|wait:300|expect:sshimport"
        "|tap:40,24|wait:400|expect:home|quit",
    # Setup > Hosts lists the stored hosts. A row opens the host page; Back
    # lands on the same row; Delete returns here with the row gone.
    "setup-hosts-list":
        HUB + "|key:enter|wait:300|expect-text:Setup / Hosts|expect-text:+ New"
        "|expect-text:me@192.168.1.10|expect-text:ops@10.0.0.5|quit",
    "setup-hosts-open":
        HUB + "|key:enter|wait:300|key:down|key:right|key:enter|wait:400"
        "|expect:host|expect-text:10.0.0.5|key:esc|wait:400|expect:menu"
        "|expect-text:Setup / Hosts|key:enter|wait:400|expect:host"
        "|expect-text:10.0.0.5|quit",
    "setup-hosts-delete":
        HUB + "|key:enter|wait:300|key:down|key:right|key:enter|wait:400"
        "|expect:host|key:right|key:right|key:enter|wait:400|expect:ask"
        "|expect-text:Delete server?|key:right|key:enter|wait:500"
        "|expect:menu|expect-text:Setup / Hosts|expect-text:192.168.1.10"
        "|expect-no-text:10.0.0.5|quit",
    # The save of profiles.ini fails. The profile and its key file stay.
    # FIXTURE_KEEPS checks the key after the run.
    "host-delete-save-fails":
        "key:esc|wait:400|expect:home|key: |wait:400|expect:host"
        "|key:right|key:right|key:enter|wait:400|expect:ask"
        "|expect-text:The entry and its SSH key files go.|key:right"
        "|key:enter|wait:400|expect:host|expect-text:delete failed"
        "|expect-text:127.0.0.1|quit",
    # A connect from Setup > Hosts takes the whole stack. The session's
    # F12 can then push the menu.
    "setup-hosts-connect-stack":
        HUB + "|key:enter|wait:300|key:down|key:right|key:enter|wait:400"
        "|expect:host|expect-text:127.0.0.1|expect-stack:home,menu,host"
        "|key:enter|wait:150|expect:connecting|expect-stack:connecting"
        "|key:esc|sleep:300|wait:700|expect:home|expect-stack:home|quit",
    "setup-hosts-new":
        HUB + "|key:enter|wait:300|key:enter|wait:400|expect:profile"
        "|expect-text:New host|key:esc|wait:400|expect:menu"
        "|expect-text:Setup / Hosts|quit",
    "setup-hosts-empty":
        HUB + "|key:enter|wait:300|expect-text:Setup / Hosts"
        "|expect-text:No hosts yet.|expect-no-text:(default)|quit",
    # Setup > Wi-Fi: the link facts, then the saved networks. A row opens the
    # network page. Move later reorders and Forget asks first.
    "setup-wifi-facts":
        WIFI_SECTION + "|expect-text:Network|expect-text:HomeAP"
        "|expect-text:Address|expect-text:127.0.0.1|expect-text:Gateway"
        "|expect-text:192.168.1.1|expect-text:-55 dBm|expect-text:good"
        "|expect-text:Reconnect|expect-text:Add from phone|quit",
    "setup-wifi-weak":
        WIFI_SECTION + "|wifi:rssi:-80|wait:1500|expect-text:-80 dBm"
        "|expect-text:weak|quit",
    "setup-wifi-down":
        WIFI_SECTION + "|wifi:down|wait:500|expect-text:reconnecting..."
        "|expect-no-text:127.0.0.1|expect-no-text:dBm|wifi:up|wait:500"
        "|expect-text:127.0.0.1|quit",
    "setup-wifi-list":
        WIFI_SECTION + "|expect-text:HomeAP|expect-text:joined"
        "|expect-text:Workshop|expect-text:phone-hotspot|expect-text:saved|quit",
    "setup-wifi-empty":
        WIFI_SECTION + "|expect-text:No saved networks.|expect-text:off"
        "|expect-no-text:joined|quit",
    "setup-wifi-open":
        WIFI_SECOND + "|expect-text:Wi-Fi / Workshop|expect-text:2 of 3"
        "|expect-text:Password|expect-text:saved|key:esc|wait:400|expect:menu"
        "|expect-text:Setup / Wi-Fi|key:enter|wait:400|expect:wifinet"
        "|expect-text:Workshop|quit",
    "setup-wifi-move":
        WIFI_SECOND + "|key:down|key:right|key:enter|wait:400"
        "|expect-text:3 of 3|key:esc|wait:400|expect:menu|key:right|key:enter"
        "|wait:400|expect:wifinet|expect-text:Wi-Fi / Workshop"
        "|expect-text:3 of 3|key:esc|wait:400|key:left|key:enter|wait:400"
        "|expect-text:Wi-Fi / phone-hotspot|expect-text:2 of 3|quit",
    "setup-wifi-forget":
        WIFI_SECOND + "|key:down|key:down|key:enter|wait:400|expect:ask"
        "|expect-text:Forget Workshop?|expect-text:The network and its password go."
        "|key:enter|wait:300|expect:wifinet|key:enter"
        "|wait:400|expect:ask|key:right|key:enter|wait:500|expect:menu"
        "|expect-text:Setup / Wi-Fi|expect-no-text:Workshop"
        "|expect-text:phone-hotspot|quit",
    "setup-wifi-forget-joined":
        WIFI_SECTION + "|key:down|key:enter|wait:400|expect:wifinet"
        "|expect-text:1 of 3|expect-text:joined|key:down|key:down|key:enter"
        "|wait:400|expect:ask|expect-text:Forget HomeAP?"
        "|expect-text:The deck leaves this network.|key:esc|wait:300"
        "|expect:wifinet|quit",
    "setup-wifi-join":
        WIFI_SECTION + "|key:down|key:right|key:right|key:enter|wait:400"
        "|expect:wifinet|expect-text:Wi-Fi / phone-hotspot|expect-text:3 of 3"
        "|key:enter|wait:600|expect-text:1 of 3|expect-text:joined"
        "|key:esc|wait:400|expect:menu|expect-text:phone-hotspot|quit",
    # Add by hand: a short password turns Save off and shows the alert. Tab
    # skips Save while it is off. A good password saves and the list shows it.
    "setup-wifi-add":
        WIFI_HAND + "|expect-text:Add network|expect-text:Network"
        "|expect-text:Show"
        "|expect-no-text:Password needs|type:NewNet|key:tab|type:abc"
        "|expect-text:Password needs 8 to 63 characters"
        "|key:tab|key:tab|type:Z|expect-text:NewNetZ|key:bs|key:tab|type:defgh"
        "|expect-no-text:Password needs|key:tab|key:tab|key:enter|wait:500"
        "|expect:menu|expect-text:Setup / Wi-Fi|expect-text:NewNet|quit",
    # wifi.ini drops a trailing space on load, so the form refuses one.
    "setup-wifi-add-trailing-space":
        WIFI_HAND + "|type:Net |expect-text:The name cannot end in a space"
        "|key:bs|expect-no-text:cannot end in a space|key:tab|type:secret12 "
        "|expect-text:The password cannot end in a space|key:bs"
        "|expect-no-text:cannot end in a space|key:tab|key:tab|key:enter"
        "|wait:500|expect:menu|expect-text:Setup / Wi-Fi|expect-text:Net|quit",
    "setup-wifi-add-esc":
        WIFI_HAND + "|key:esc|wait:400|expect:menu|expect-text:Setup / Wi-Fi"
        "|key:enter|wait:400|expect:wifiadd|type:Net"
        "|key:esc|key:esc|wait:300|expect:ask|expect-text:Discard the network?"
        "|key:esc|wait:300|expect:wifiadd|expect-text:Net|key:esc|wait:300"
        "|expect:ask|key:right|key:enter|wait:400|expect:menu"
        "|expect-text:No saved networks.|quit",
    # Setup > Keyboard. The fake deck holds two bonds, Keychron K2 first.
    # A tile per bond opens its page. Forget and Forget all ask first.
    "kbd-section-list":
        KBD_SECTION + "|expect-text:Keyboard|expect-text:Address|expect-text:idle"
        "|expect-text:Pair keyboard|expect-text:Keychron K2"
        "|expect-text:Logitech K380|expect-text:paired|expect-text:Forget all"
        "|expect-no-text:A0:00:00:00:00:00|kbd:up|wait:500"
        "|expect-text:A0:00:00:00:00:00|expect-text:connected|quit",
    "kbd-open":
        KBD_SECTION + "|kbd:up|wait:500|key:down|key:enter|wait:400"
        "|expect:kbddev|expect-text:Keyboard / Keychron K2|expect-text:Name"
        "|expect-text:A0:00:00:00:00:00|expect-text:State|expect-text:connected"
        "|expect-text:Forget|key:esc|wait:400|expect:menu"
        "|expect-text:Setup / Keyboard|key:right|key:enter|wait:400"
        "|expect:kbddev|expect-text:Keyboard / Logitech K380"
        "|expect-text:A1:00:00:00:00:00|expect-text:paired|quit",
    "kbd-forget-one":
        KBD_SECOND + "|key:enter|wait:400|expect:ask"
        "|expect-text:Forget Logitech K380?|expect-text:Pair it again to use it."
        "|expect-no-text:It disconnects now.|key:enter|wait:300|expect:kbddev"
        "|key:enter|wait:400|expect:ask|key:right|key:enter|wait:500"
        "|expect:menu|expect-text:Setup / Keyboard|expect-no-text:Logitech K380"
        "|expect-text:Keychron K2|quit",
    "kbd-forget-connected":
        KBD_SECTION + "|kbd:up|settle|key:down|key:enter|wait:400"
        "|expect:kbddev|key:enter|wait:400|expect:ask"
        "|expect-text:Forget Keychron K2?|expect-text:It disconnects now."
        "|key:right|key:enter|wait:500|expect:menu|expect-text:Setup / Keyboard"
        "|expect-no-text:A0:00:00:00:00:00|expect-text:Logitech K380"
        "|expect-text:idle|quit",
    "kbd-forget-all":
        KBD_SECTION + "|key:down|key:down|key:enter|wait:400|expect:ask"
        "|expect-text:Forget every paired keyboard?|key:right|key:enter|wait:500"
        "|expect:menu|expect-text:Setup / Keyboard|expect-text:No paired keyboards."
        "|expect-no-text:Keychron K2|expect-no-text:Logitech K380|quit",
    "pair-esc":
        PAIR_OPEN + "|expect-text:Pair keyboard|expect-text:Scanning for keyboards"
        "|expect-text:Put the keyboard in pairing mode.|wait:3300"
        "|expect-text:2 found. Tap yours.|expect-text:Keychron K2"
        "|expect-text:public address|expect-text:random address"
        "|key:esc|wait:400|expect:home|quit",
    "pair-pill-tap":
        "key:esc|wait:400|expect:home|tap:590,23|wait:300|expect:pairing"
        "|expect-text:Pair keyboard|tap:40,24|wait:400|expect:home|quit",
    "pair-back-tap":
        PAIR_OPEN + "|wait:3300|expect-text:2 found|tap:40,24|wait:400"
        "|expect:home|quit",
    "pair-tap-device":
        PAIR_OPEN + "|wait:3300|expect-text:2 found|tap:100,90|wait:400"
        "|expect:home|expect-text:pairing Keychron K2|quit",
    "pair-enter-device":
        PAIR_OPEN + "|wait:3300|expect-text:2 found|key:enter|wait:400"
        "|expect:home|expect-text:pairing Keychron K2|quit",
    "pair-forget":
        PAIR_OPEN + "|wait:3300|expect-text:2 found|key:down|key:enter|wait:300"
        "|expect:ask|expect-text:Forget every paired keyboard?"
        "|key:enter|wait:300|expect:pairing|expect-text:Scanning for keyboards"
        "|wait:3300|expect-text:2 found|tap:100,448|wait:300|expect:ask"
        "|key:left|key:right|key:enter|wait:300|expect:pairing"
        "|expect-text:bonds cleared|expect-text:Scanning for keyboards|quit",
    "pair-timeout":
        PAIR_OPEN + "|wait:3300|expect-text:2 found|wait:20000"
        "|expect-text:closes in|wait:11000|expect:home|quit",
    "kbd-chip-announces":
        "key:esc|wait:400|expect:home|settle|kbd:up|wait:300"
        "|expect-text:Keychron K2|kbd:caps|wait:300|expect-no-text:caps lock"
        "|settle|kbd:down|wait:300|expect-text:disconnected|quit",
    "status-boot":
        "expect:home|expect-text:HomeAP 127.0.0.1|wait:6000"
        "|expect-no-text:HomeAP|expect-text:▂▄▆▁|quit",
    "status-lost-still-page":
        "key:esc|wait:400|expect:home|settle|key: |wait:400|expect:host"
        "|wifi:down|wait:300|expect-text:link lost|expect:host|wait:5000"
        "|expect-no-text:link lost|expect-text:▁▁▁|wifi:up|wait:300"
        "|expect-text:HomeAP 127.0.0.1|wait:5000|expect-no-text:HomeAP"
        "|expect:host|quit",
    "status-failed-page-toast":
        "key:esc|wait:500|expect:home|settle|tap:130,64|wait:300"
        "|expect-text:Try again|wifi:down|key:left|key:enter|wait:300"
        "|expect-text:wifi not connected yet|expect:connecting|wait:3500"
        "|expect-no-text:wifi not connected yet|expect-text:Try again|quit",
    "status-connect-refused":
        "key:esc|wait:500|expect:home|settle|wifi:down|tap:130,64|wait:300"
        "|expect:home|expect-text:wifi not connected yet|wait:3500"
        "|expect-no-text:wifi not connected yet|expect:home|quit",
    # Program status through the real parser. OSC 9;4 maps onto the root
    # record. The first OSC 7501 report takes the root over. A blocked
    # record outranks a working one. A new prompt drops running records,
    # RIS drops all, and a new session starts empty.
    "pstatus-feed":
        "key:esc|wait:400|expect:home|expect-status:none"
        "|feed:\\e]9;4;1;50\\a|expect-status:working,50,0"
        "|feed:\\e]9;4;4\\a|expect-status:working,50,0"
        "|feed:\\e]7501;state=blocked:kind=auth\\a"
        "|expect-status:blocked/auth,-1,0"
        "|feed:\\e]7501;state=working:id=a:progress=7\\a"
        "|expect-status:blocked/auth,-1,1"
        "|feed:\\e]9;4;1;90\\a|expect-status:blocked/auth,-1,1"
        "|feed:\\e]133;A\\a|expect-status:none"
        "|feed:\\e]7501;state=done:id=b\\a|expect-status:done,-1,0"
        "|feed:\\ec|expect-status:none"
        "|feed:\\e]7501;state=error\\e\\\\|expect-status:error,-1,0"
        "|session:up|wait:300|expect-status:none|quit",
    # The progress bar follows the most urgent record while the session
    # is in front. Paused and blocked stand still. A result shows for
    # 4 s. Any page on top hides the bar, and so does the session's end.
    "pbar-feed":
        "key:esc|wait:400|expect:home|session:up|wait:3500|expect-bar:off"
        "|feed:\\e]9;4;1;50\\a|wait:100|expect-bar:run,500"
        "|feed:\\e]9;4;4\\a|wait:100|expect-bar:pause,500"
        "|feed:\\e]7501;state=working\\a|wait:100|expect-bar:run,moving"
        "|feed:\\e]7501;state=blocked:progress=60\\a|wait:100"
        "|expect-bar:wait,1000|key:f12|wait:300|expect-stack:session,menu"
        "|expect-bar:off|key:esc|wait:300|expect-bar:wait,1000"
        "|feed:\\e]7501;state=error\\a|wait:100"
        "|expect-bar:fail,1000|feed:\\e]7501;state=done\\a|wait:100"
        "|expect-bar:done,1000|wait:4600|expect-bar:off"
        "|feed:\\e]7501;state=working:progress=20\\a|wait:100"
        "|expect-bar:run,200|session:drop|wait:300|expect-bar:off|quit",
    # A result goes once seen: a key in the session after 1.5 s.
    "pbar-seen":
        "key:esc|wait:400|expect:home|session:up|wait:3500"
        "|feed:\\e]7501;state=done\\a|wait:100|expect-bar:done,1000"
        "|key:x|wait:100|expect-bar:done,1000|wait:2000|key:x|wait:100"
        "|expect-bar:off|expect-status:none|quit",
    # Setup > System turns the bar off, and settings.ini keeps it.
    "pbar-setting":
        HUB + "|key:down|key:right|key:right|key:enter|wait:300"
        "|expect-text:Setup / System|expect-no-text:Progress bar"
        "|key:down|key:down|key:down|key:down|key:enter"
        "|wait:300|expect-text:Setup / Status|expect-text:Tree peek"
        "|key:enter|wait:300|key:esc|wait:300|expect-text:Setup / System"
        "|key:enter|wait:300|expect-text:Setup / Status|key:esc|wait:300"
        "|key:esc|wait:300|key:esc|wait:500|expect:home"
        "|session:up|wait:3500|feed:\\e]9;4;1;50\\a|wait:100"
        "|expect-bar:off|expect-status:working,50,0|quit",
    # The status page from the sheet: the tree with the deck's prefixes,
    # and the count. Clear finished drops the results only.
    "status-page":
        "key:esc|wait:400|expect:home|session:up|wait:300"
        "|feed:\\e]7501;state=blocked:kind=permission:app=agent\\a"
        "|feed:\\e]7501;state=working:id=job:progress=40:app=rsync\\a"
        "|feed:\\e]7501;state=done:id=job/a\\a|wait:300|key:f12|wait:300"
        "|expect-text:1 need you|key:enter|wait:300"
        "|expect-stack:session,menu,status|expect-text:Session / Status"
        "|expect-text:3 records|expect-text:ALLOW|expect-text:agent"
        "|expect-text:40 %|expect-text:DONE|expect-text:Clear finished"
        "|expect-text:Settings|expect-no-text:Needs you"
        "|key:right|key:right|key:up|key:enter|wait:300"
        "|expect-no-text:DONE|expect-text:2 records"
        "|expect-no-text:Clear finished|key:esc|wait:300"
        "|expect-stack:session,menu|quit",
    # Result: Silent, picked on the page, reaches settings.ini and keeps
    # results off the bar. Live work still shows.
    "status-setting":
        "key:esc|wait:400|expect:home|session:up|wait:300|key:f12|wait:300"
        "|key:enter|wait:300|expect-stack:session,menu,status"
        "|expect-text:No program has reported a status."
        "|key:right|key:right|key:enter|wait:300"
        "|expect-stack:session,menu|expect-text:Setup / Status"
        "|key:down|key:down|key:down|key:down|key:right|key:right|key:enter"
        "|wait:300|key:esc|wait:300|expect-stack:session,menu,status"
        "|key:esc|wait:300|key:esc|wait:300|expect-stack:session"
        "|feed:\\e]7501;state=done\\a|wait:200|expect-bar:off"
        "|feed:\\e]7501;state=working:id=w\\a|wait:200"
        "|expect-bar:run,moving|quit",
    # A drop under the status page ends the session, as under the sheet.
    "status-drop":
        "key:esc|wait:400|expect:home|session:up|wait:300|key:f12|wait:300"
        "|key:enter|wait:300|expect-stack:session,menu,status"
        "|session:drop|sleep:300|wait:700|expect:home|quit",
    # A swipe down from the top edge opens the status page over the
    # session; Esc goes back. A short drag stays a tap. Off the session
    # (HOME here) the swipe is not armed.
    "status-swipe":
        "key:esc|wait:400|expect:home|drag:400,4,400,120|wait:300"
        "|expect:home|session:up|wait:300|drag:400,4,400,30|wait:300"
        "|expect-stack:session|drag:400,4,400,120|wait:300"
        "|expect-stack:session,status|expect-text:Session / Status"
        "|key:esc|wait:300|expect-stack:session|quit",
    # 25 records run past one page. PgDn turns to the last page, which
    # holds the last record and not the first. A clear from the remote
    # empties the store, and the page falls back to the first.
    "status-paging":
        "key:esc|wait:400|expect:home|session:up|wait:300"
        "|feed:\\e]7501;state=done:id=d00:app=d00\\a"
        "|feed:\\e]7501;state=done:id=d01:app=d01\\a"
        "|feed:\\e]7501;state=done:id=d02:app=d02\\a"
        "|feed:\\e]7501;state=done:id=d03:app=d03\\a"
        "|feed:\\e]7501;state=done:id=d04:app=d04\\a"
        "|feed:\\e]7501;state=working:id=j05:app=j05\\a"
        "|feed:\\e]7501;state=working:id=j06:app=j06\\a"
        "|feed:\\e]7501;state=working:id=j07:app=j07\\a"
        "|feed:\\e]7501;state=working:id=j08:app=j08\\a"
        "|feed:\\e]7501;state=working:id=j09:app=j09\\a"
        "|feed:\\e]7501;state=working:id=j10:app=j10\\a"
        "|feed:\\e]7501;state=working:id=j11:app=j11\\a"
        "|feed:\\e]7501;state=working:id=j12:app=j12\\a"
        "|feed:\\e]7501;state=working:id=j13:app=j13\\a"
        "|feed:\\e]7501;state=working:id=j14:app=j14\\a"
        "|feed:\\e]7501;state=working:id=j15:app=j15\\a"
        "|feed:\\e]7501;state=working:id=j16:app=j16\\a"
        "|feed:\\e]7501;state=working:id=j17:app=j17\\a"
        "|feed:\\e]7501;state=working:id=j18:app=j18\\a"
        "|feed:\\e]7501;state=working:id=j19:app=j19\\a"
        "|feed:\\e]7501;state=working:id=j20:app=j20\\a"
        "|feed:\\e]7501;state=working:id=j21:app=j21\\a"
        "|feed:\\e]7501;state=working:id=j22:app=j22\\a"
        "|feed:\\e]7501;state=working:id=j23:app=j23\\a"
        "|feed:\\e]7501;state=working:id=j24:app=j24\\a"
        "|wait:300|drag:400,4,400,120|wait:300|expect-stack:session,status"
        "|expect-text:d00|expect-no-text:j24|key:sbdn|key:sbdn|key:sbdn"
        "|key:sbdn|wait:300|expect-text:j24|expect-no-text:d00"
        "|feed:\\e]7501;state=clear\\a|wait:300"
        "|expect-text:No program has reported a status.|quit",
    # An older settings.ini has only bar=1. Result keeps its default,
    # Brief, so a done record leaves the bar after 4 s.
    "status-old-ini":
        "key:esc|wait:400|expect:home|session:up|wait:300"
        "|feed:\\e]7501;state=done\\a|wait:300|expect-bar:done,1000"
        "|wait:4500|expect-bar:off|quit",
    # Needs you: Silent, picked on a page the swipe opened. The page
    # opened by touch, so the first arrow only shows the focus. A blocked
    # record leaves the bar to the job still running.
    "status-wait-silent":
        "key:esc|wait:400|expect:home|session:up|wait:300"
        "|drag:400,4,400,120|wait:300|expect-stack:session,status"
        "|key:right|key:right|key:right|key:enter|wait:300"
        "|expect-text:Setup / Status|key:down|key:down|key:down|key:right"
        "|key:right|key:enter|wait:300|key:esc|wait:300|key:esc|wait:300"
        "|expect-stack:session|feed:\\e]7501;state=working:id=w\\a"
        "|feed:\\e]7501;state=blocked:kind=auth\\a|wait:300"
        "|expect-bar:run,moving|expect-status:blocked/auth,-1,1|quit",
    # A swipe that starts on a notification card opens the page; it is
    # no tap on the card. The page takes the card down, as F12 does.
    "status-swipe-card":
        "key:esc|wait:400|expect:home|session:up|wait:3500"
        "|feed:\\e]9;cardup\\a|wait:300|expect-text:cardup"
        "|drag:700,10,700,140|wait:300|expect-stack:session,status"
        "|key:esc|wait:300|expect-stack:session|expect-no-text:cardup"
        "|quit",
    # The island: top centre. A tap on live work hides it until the
    # record changes; the percent is no change.
    "island-tap":
        "key:esc|wait:400|expect:home|session:up|wait:3500|feed:\\e[5;1H"
        "|feed:\\e]7501;state=working:id=j:progress=40:app=rsync\\a"
        "|wait:300|expect-island:centre,19,wide"
        "|expect-text:RUN 40%|expect-text:rsync|tap:400,10|wait:300"
        "|expect-island:off|expect-status:working,40,0"
        "|feed:\\e]7501;state=working:id=j:progress=50:app=rsync\\a"
        "|wait:300|expect-island:off"
        "|feed:\\e]7501;state=working:id=j:app=rsync:msg=bW9yZQ==\\a"
        "|wait:300|expect-island:centre,21,wide|quit",
    # A tap on a result sees it: the record goes.
    "island-done":
        "key:esc|wait:400|expect:home|session:up|wait:3500"
        "|feed:\\e]7501;state=done:app=make\\a|wait:300"
        "|expect-text:DONE|expect-text:make|tap:400,10|wait:300"
        "|expect-island:off|expect-status:none|quit",
    # A long press on the island opens the status page, not the menu.
    "island-long":
        "key:esc|wait:400|expect:home|session:up|wait:3500"
        "|feed:\\e]7501;state=blocked:kind=permission:app=agent\\a|wait:300"
        "|expect-text:ALLOW|hold:400,10|wait:300"
        "|expect-stack:session,status|quit",
    # Unfolded at first; the cursor on the top row folds it and moves it
    # aside. It tries the centre again 2 s later, folded by then (4 s).
    "island-dodge":
        "key:esc|wait:400|expect:home|session:up|wait:3500"
        "|feed:\\e]7501;state=working:app=rsync:msg=c3luYw==:progress=40\\a"
        "|feed:\\e[5;1H|wait:300|expect-island:centre,25,wide"
        "|feed:\\e[1;50H|wait:300|expect-island:right,19,compact"
        "|feed:\\e[5;1H|wait:600|expect-island:right,25,wide|wait:2000"
        "|expect-island:centre,19,compact|quit",
    # A card goes under the island; a tap on the card still takes it.
    "island-card":
        "key:esc|wait:400|expect:home|session:up|wait:3500|feed:\\e[5;1H"
        "|feed:\\e]7501;state=working:app=rsync:msg=c3luYw==:progress=40\\a"
        "|feed:\\e]9;cardup\\a|wait:600|expect-text:RUN 40%"
        "|expect-text:cardup|expect-island:centre,25,wide|quit",
    # Top line Off: nothing shows; Always shows an idle record too.
    "island-off":
        "key:esc|wait:400|expect:home|session:up|wait:3500"
        "|feed:\\e]7501;state=working:app=rsync\\a|wait:300"
        "|expect-island:off|quit",
    # Needs you: it stays unfolded past the 4 s until a key press.
    "island-hold":
        "key:esc|wait:400|expect:home|session:up|wait:3500|feed:\\e[5;1H"
        "|feed:\\e]7501;state=blocked:kind=permission:app=ag:msg=Z28=\\a"
        "|wait:5000|expect-island:centre,18,wide|expect-text:ag: go"
        "|type:x|wait:300|expect-island:centre,14,compact|quit",
    # Top line Off picked on the page: saved, and the island stays down.
    "island-line-pick":
        "key:esc|wait:400|expect:home|session:up|wait:3500|key:f12|wait:300"
        "|key:enter|wait:300|expect-stack:session,menu,status"
        "|key:right|key:right|key:enter|wait:300|expect-text:Setup / Status"
        "|key:down|key:left|key:left|key:enter|wait:300|key:esc|wait:300"
        "|key:esc|wait:300|key:esc|wait:300|expect-stack:session"
        "|feed:\\e]7501;state=working:app=rsync\\a|wait:300"
        "|expect-island:off|expect-bar:run,moving|quit",
    "island-always":
        "key:esc|wait:400|expect:home|session:up|wait:3500"
        "|feed:\\e]7501;state=idle:app=shell\\a|wait:300"
        "|expect-text:IDLE|quit",
    # The tree peek: a second record unfolds it under the island, and it
    # folds after 3 s. An older settings.ini without peek= keeps it On.
    "peek-open":
        "key:esc|wait:400|expect:home|session:up|wait:3500|feed:\\e[10;1H"
        "|feed:\\e]7501;state=working:id=a:app=rsync\\a|wait:300"
        "|expect-peek:off"
        "|feed:\\e]7501;state=working:id=b:app=make\\a|wait:300"
        "|expect-peek:2|expect-text:rsync|expect-text:make"
        "|wait:3000|expect-peek:off|quit",
    # A key press folds it; a tap on its rows opens the status page.
    "peek-key":
        "key:esc|wait:400|expect:home|session:up|wait:3500|feed:\\e[10;1H"
        "|feed:\\e]7501;state=working:id=a:app=rsync\\a|wait:300"
        "|feed:\\e]7501;state=working:id=b:app=make\\a|wait:300"
        "|expect-peek:2|type:x|wait:300|expect-peek:off|quit",
    "peek-tap":
        "key:esc|wait:400|expect:home|session:up|wait:3500|feed:\\e[10;1H"
        "|feed:\\e]7501;state=working:id=a:app=rsync\\a|wait:300"
        "|feed:\\e]7501;state=working:id=b:app=make\\a|wait:300"
        "|expect-peek:2|tap:400,36|wait:300|expect-stack:session,status|quit",
    # The cursor where the rows would go: no peek, and none later.
    "peek-cursor":
        "key:esc|wait:400|expect:home|session:up|wait:3500|feed:\\e[3;51H"
        "|feed:\\e]7501;state=working:id=a:app=rsync\\a|wait:300"
        "|feed:\\e]7501;state=working:id=b:app=make\\a|wait:300"
        "|expect-peek:off|feed:\\e[10;1H|wait:300|expect-peek:off|quit",
    "peek-off":
        "key:esc|wait:400|expect:home|session:up|wait:3500|feed:\\e[10;1H"
        "|feed:\\e]7501;state=working:id=a:app=rsync\\a|wait:300"
        "|feed:\\e]7501;state=working:id=b:app=make\\a|wait:300"
        "|expect-peek:off|quit",
    # More than 5 records: the rows around the latest, c to g. A percent
    # on a takes the island, but the rows hold still: b stays out.
    "peek-window":
        "key:esc|wait:400|expect:home|session:up|wait:3500|feed:\\e[12;1H"
        "|feed:\\e]7501;state=working:id=a:app=ja\\a"
        "|feed:\\e]7501;state=working:id=b:app=jb\\a"
        "|feed:\\e]7501;state=working:id=c:app=jc\\a"
        "|feed:\\e]7501;state=working:id=d:app=jd\\a"
        "|feed:\\e]7501;state=working:id=e:app=je\\a"
        "|feed:\\e]7501;state=working:id=f:app=jf\\a"
        "|feed:\\e]7501;state=working:id=g:app=jg\\a"
        "|wait:300|expect-peek:5|expect-no-text:jb"
        "|feed:\\e]7501;state=working:id=a:app=ja:progress=50\\a"
        "|wait:100|expect-no-text:jb|expect-text:jg|expect-text:jc|quit",
    # A tap on the folded pill unfolds it, with the peek over a tree. The
    # row below it counts as the pill. One record only unfolds.
    "peek-tap-folded":
        "key:esc|wait:400|expect:home|session:up|wait:3500|feed:\\e[10;1H"
        "|feed:\\e]7501;state=working:id=a:app=rsync\\a|wait:300"
        "|feed:\\e]7501;state=working:id=b:app=make\\a|wait:5000"
        "|expect-peek:off|expect-island:centre,18,compact"
        "|tap:400,22|wait:300|expect-peek:2|quit",
    "island-tap-folded":
        "key:esc|wait:400|expect:home|session:up|wait:3500|feed:\\e[10;1H"
        "|feed:\\e]7501;state=working:id=a:app=rsync:msg=c3luYw==\\a"
        "|wait:4500|expect-island:centre,15,compact"
        "|tap:400,10|wait:300|expect-island:centre,21,wide"
        "|expect-status:working,-1,0|quit",
    # Peek Off picked on the page: saved.
    "peek-pick":
        "key:esc|wait:400|expect:home|session:up|wait:3500|key:f12|wait:300"
        "|key:enter|wait:300|expect-stack:session,menu,status"
        "|key:right|key:enter|wait:300"
        "|key:esc|wait:300|key:esc|wait:300|expect-stack:session|quit",
    # Shift+Tab is CSI Z. Ctrl+/ is 0x1f, Ctrl+2 is NUL, Ctrl+[ is ESC,
    # Ctrl+8 is DEL; Alt adds an ESC prefix. A release sends nothing.
    "keys-legacy":
        "key:esc|wait:400|expect:home|session:up|wait:300|expect-sent:"
        "|chord:Shift+Tab|expect-sent:\\e[Z|chord:Ctrl+Slash|expect-sent:\\x1f"
        "|chord:Ctrl+2|expect-sent:\\x00|chord:Ctrl+LBracket|expect-sent:\\e"
        "|chord:Ctrl+8|expect-sent:\\x7f|chord:Alt+A|expect-sent:\\ea"
        "|chord:Ctrl+Backspace|expect-sent:\\x08|chord:Shift+A|expect-sent:A"
        "|quit",
    # The keypad: num lock off navigates (5 is CSI E), on types digits.
    # DECKPAM (ESC =) makes digits SS3 codes; DECKPNM (ESC >) undoes it.
    "keys-keypad":
        "key:esc|wait:400|expect:home|session:up|wait:300|expect-sent:"
        "|chord:KP8|expect-sent:\\e[A|chord:KP5|expect-sent:\\e[E"
        "|chord:KPEnter|expect-sent:\\r|chord:KPStar|expect-sent:*"
        "|kbd:num|chord:KP8|expect-sent:8|feed:\\e=|chord:KP8|expect-sent:\\eOx"
        "|chord:KPEnter|expect-sent:\\eOM|feed:\\e>|chord:KP8|expect-sent:8"
        "|quit",
    # A lone F12 opens the menu after 0.5 s. Two within 0.5 s send F12 to
    # the remote and open nothing.
    "keys-f12":
        "key:esc|wait:400|expect:home|session:up|wait:300|expect-sent:"
        "|chord:F12|wait:700|expect-stack:session,menu|expect-sent:"
        "|key:esc|wait:300|expect-stack:session"
        "|chord:F12|chord:F12|wait:700|expect-stack:session"
        "|expect-sent:\\e[24~|quit",
    # Super+S opens the status page from a session; the remote sees none
    # of it. Shift+PgUp goes to the remote until scrollback exists.
    "keys-shortcuts":
        "key:esc|wait:400|expect:home|session:up|wait:300|expect-sent:"
        "|chord:Super+S|wait:300|expect-stack:session,status|expect-sent:"
        "|key:esc|wait:300|expect-stack:session"
        "|chord:Shift+PgUp|expect-sent:\\e[5;2~"
        + "|feed:\\n\\n\\n\\n\\n\\n\\n\\n\\n\\n" * 5
        + "|chord:Shift+PgUp|expect-sent:|quit",
    # Legacy mode, with real modifier edges around a deck shortcut. The
    # Shift edges reach the session. They send nothing and keep the view.
    "keys-shortcut-mod-edges":
        "key:esc|wait:400|expect:home|session:up|wait:300|expect-sent:"
        + "|feed:\\n\\n\\n\\n\\n\\n\\n\\n\\n\\n" * 5
        + "|mod-down:1|chord:Shift+PgUp|mod-up:1|wait:300"
        "|expect-scrolled:on|expect-sent:|chord:A|expect-scrolled:off"
        "|expect-sent:a|quit",
    # neovim asks for Tc and RGB with XTGETTCAP when COLORTERM is unset;
    # an unknown name gets no reply.
    "term-xtgettcap":
        "key:esc|wait:400|expect:home|session:up|wait:300|expect-sent:"
        "|feed:\\eP+q5463;524742\\e\\x5c"
        "|expect-sent:\\eP1+r5463\\e\\x5c\\eP1+r524742\\e\\x5c"
        "|feed:\\eP+q6b6d6f7573\\e\\x5c|expect-sent:|quit",
    # kitten show-key's start and exit codes, with and without the alt
    # screen: CSI ? r shows the cursor again and pops the key flags.
    "term-kitten-exit-alt":
        "key:esc|wait:400|expect:home|session:up|wait:300|expect-sent:"
        "|feed:\\e7\\e[?s\\e[?25h\\e[?1049h\\e[H\\e[2J\\e[>31u\\e[?25l"
        "|expect-cursor:off|feed:\\e[<u\\e[?1049l\\e[?r\\e8|wait:200"
        "|expect-cursor:on|chord:A|expect-sent:a|quit",
    "term-kitten-exit-inline":
        "key:esc|wait:400|expect:home|session:up|wait:300|expect-sent:"
        "|feed:\\e[?s\\e[?25h\\e[>31u\\e[?25l|expect-cursor:off"
        "|feed:\\e[<u\\e7\\e[?r\\e8|wait:200|expect-cursor:on"
        "|chord:A|expect-sent:a|quit",
    # A held Shift+PgUp: its repeats page on and send nothing; letting go
    # of Shift first leaves plain PgUp repeats, still the deck's.
    "keys-shortcut-page-held":
        "key:esc|wait:400|expect:home|session:up|wait:300|expect-sent:"
        + "|feed:\\n\\n\\n\\n\\n\\n\\n\\n\\n\\n" * 8
        + "|mod-down:1|down:Shift+PgUp|rep:Shift+PgUp|rep:Shift+PgUp"
        "|mod-up:1|rep:PgUp|up:PgUp|wait:300|expect-scrolled:on|expect-sent:"
        "|mod-down:1|down:Shift+PgDn|rep:Shift+PgDn|rep:Shift+PgDn"
        "|rep:Shift+PgDn|rep:Shift+PgDn|rep:Shift+PgDn|up:Shift+PgDn"
        "|mod-up:1|wait:300|expect-sent:|quit",
    # The F12 wait ignores another key's late release: a second F12
    # still sends F12 to the remote.
    "keys-f12-release":
        "key:esc|wait:400|expect:home|session:up|wait:300|expect-sent:"
        "|down:A|down:F12|up:A|up:F12|chord:F12|wait:700|expect-stack:session|expect-sent:a\\e[24~|quit",
    # A full-screen program owns Shift+PgUp, even with history behind it.
    "keys-alt-page":
        "key:esc|wait:400|expect:home|session:up|wait:300"
        + "|feed:\\n\\n\\n\\n\\n\\n\\n\\n\\n\\n" * 5
        + "|feed:\\e[?1049h|expect-sent:|chord:Shift+PgUp"
        "|expect-sent:\\e[5;2~|quit",
    # kitty flag 1: Ctrl+C and Esc become CSI u, Enter stays CR, and the
    # query answers. Super+R (Reset terminal) clears the flags: the way
    # out after a program dies with them on.
    "keys-kitty":
        "key:esc|wait:400|expect:home|session:up|wait:300|expect-sent:"
        "|feed:\\e[>1u|feed:\\e[?u|expect-sent:\\e[?1u"
        "|chord:Ctrl+C|expect-sent:\\e[99;5u|chord:Esc|expect-sent:\\e[27u"
        "|chord:Enter|expect-sent:\\r|chord:Ctrl+Shift+Up"
        "|expect-sent:\\e[1;6A|chord:Super+R|wait:300|expect-sent:"
        "|chord:Ctrl+C|expect-sent:\\x03|quit",
    # Flag 2: a release rides in the modifier field. A key still down
    # when the menu opens gets its release then. The deck drops the real
    # release later.
    "keys-kitty-events":
        "key:esc|wait:400|expect:home|session:up|wait:300|expect-sent:"
        "|feed:\\e[>3u|down:Ctrl+A|expect-sent:\\e[97;5u"
        "|up:Ctrl+A|expect-sent:\\e[97;5:3u|down:Ctrl+B"
        "|expect-sent:\\e[98;5u|chord:F12|wait:700"
        "|expect-stack:session,menu|expect-sent:\\e[98;5:3u|up:Ctrl+B"
        "|key:esc|wait:300|expect-stack:session|expect-sent:|quit",
    # Flag 8: text keys, Enter and lone modifiers as escape codes;
    # flag 16 adds the text.
    "keys-kitty-all":
        "key:esc|wait:400|expect:home|session:up|wait:300|expect-sent:"
        "|feed:\\e[>11u|mod-down:1|expect-sent:\\e[57441;2u"
        "|mod-up:1|expect-sent:\\e[57441;1:3u|chord:A"
        "|expect-sent:\\e[97u\\e[97;1:3u|chord:Enter"
        "|expect-sent:\\e[13u\\e[13;1:3u|feed:\\e[=24u"
        "|chord:Shift+A|expect-sent:\\e[97;2;65u|quit",
    # The alternate screen has its own stack.
    "keys-kitty-alt":
        "key:esc|wait:400|expect:home|session:up|wait:300|expect-sent:"
        "|feed:\\e[>1u\\e[?1049h|chord:Ctrl+C|expect-sent:\\x03"
        "|feed:\\e[?1049l|chord:Ctrl+C|expect-sent:\\e[99;5u|quit",
    # modifyOtherKeys 2, its query, and RIS clearing it.
    "keys-mok":
        "key:esc|wait:400|expect:home|session:up|wait:300|expect-sent:"
        "|feed:\\e[>4;2m|feed:\\e[?4m|expect-sent:\\e[>4;2m"
        "|chord:Shift+A|expect-sent:\\e[27;2;65~|chord:Ctrl+Up"
        "|expect-sent:\\e[1;5A|feed:\\ec|chord:Ctrl+A|expect-sent:\\x01"
        "|quit",
    # [keys] rebinds the menu; F12 then goes to the remote.
    "keys-rebind":
        "key:esc|wait:400|expect:home|session:up|wait:300|expect-sent:"
        "|chord:Super+M|wait:700|expect-stack:session,menu"
        "|key:esc|wait:300|chord:F12|wait:700|expect-stack:session"
        "|expect-sent:\\e[24~|quit",
}

# Per-scenario edits to the fixture's profiles.ini (old text, new text).
SECOND_HOST = ("#[server]\n#host=server.local\n#port=22\n#user=me\n"
               "#auth=key\n#key_id=id_deck",
               "[server]\nhost=10.0.0.5\nport=22\nuser=ops\n"
               "auth=password\npassword=secret")
LOOPBACK_CLOSED = [("host=192.168.1.10", "host=127.0.0.1"),
                   ("port=22", "port=1")]
KEY_MISSING = [("host=192.168.1.10", "host=127.0.0.1"),
               ("auth=password\npassword=changeme",
                "auth=key\nkey_id=id_missing")]
FIXTURE_EDITS = {
    "connect-panel": LOOPBACK_CLOSED,
    "connect-cancel-tap": LOOPBACK_CLOSED,
    "connect-cancel-enter": LOOPBACK_CLOSED,
    "connect-failed": KEY_MISSING,
    "connect-failed-back-tap": KEY_MISSING,
    "connect-failed-again": KEY_MISSING,
    "connect-failed-edit": KEY_MISSING,
    "connect-failed-edit-discard": KEY_MISSING,
    "status-failed-page-toast": KEY_MISSING,
    "connect-failed-idle-locks": KEY_MISSING,
    "host-delete-key": KEY_MISSING,
    "editor-key-keep": KEY_MISSING,
    "editor-key-delete": KEY_MISSING,
    "editor-key-back": KEY_MISSING,
    "idle-locks-retry-loop": LOOPBACK_CLOSED,
    "notes-lock": LOOPBACK_CLOSED,
    "notes-reconnect": LOOPBACK_CLOSED,
    "host-delete-shared-key": [
        ("auth=password\npassword=changeme", "auth=key\nkey_id=id_deck"),
        ("#[server]\n#host=server.local\n#port=22\n#user=me\n"
         "#auth=key\n#key_id=id_deck",
         "[server]\nhost=10.0.0.5\nport=22\nuser=ops\nauth=key\nkey_id=id_deck")],
    "editor-signin-step": [("auth=password\npassword=changeme",
                            "auth=key\nkey_id=id_b")],
    "tap-connect": [("host=192.168.1.10", "host=127.0.0.1"),
                    ("port=22", "port=1")],
    "title-feed": [("host=192.168.1.10", "host=127.0.0.1"),
                   ("port=22", "port=1")],
    "notes-feed": [("host=192.168.1.10", "host=127.0.0.1"),
                   ("port=22", "port=1")],
    "home-digit-and-edges": LOOPBACK_CLOSED,
    "hold-opens-host": [("host=192.168.1.10", "host=127.0.0.1"),
                        ("port=22", "port=1")],
    "host-delete": [SECOND_HOST],
    "host-move": [SECOND_HOST],
    "setup-hosts-list": [SECOND_HOST],
    "setup-hosts-open": [SECOND_HOST],
    "setup-hosts-delete": [SECOND_HOST],
    "setup-hosts-connect-stack": [
        (SECOND_HOST[0], SECOND_HOST[1].replace("host=10.0.0.5\nport=22",
                                                "host=127.0.0.1\nport=1"))],
    "host-delete-save-fails": [
        ("host=192.168.1.10", "host=127.0.0.1"),
        ("auth=password\npassword=changeme", "auth=key\nkey_id=id_solo")],
    "setup-hosts-empty": [("[example]\nhost=192.168.1.10\nport=22\nuser=me\n"
                           "auth=password\npassword=changeme", "")],
}

# Directories a scenario starts with. One where the atomic writer puts its
# temporary file makes that save fail.
FIXTURE_DIRS = {"host-delete-save-fails": ["profiles.ini.tmp"]}

# Files that must still exist after the run.
FIXTURE_KEEPS = {"host-delete-save-fails": ["keys/id_solo.pem"]}

# Files a scenario starts with, by name. Three saved networks, or none.
# The seeded flag stops the Kconfig fallback from adding one.
THREE_NETS = ("[net0]\nssid=HomeAP\npassword=changeme\n\n"
              "[net1]\nssid=Workshop\npassword=secret1\n\n"
              "[net2]\nssid=phone-hotspot\npassword=secret2\n")
FIXTURE_FILES = {
    n: {"wifi.ini": THREE_NETS}
    for n in ("setup-wifi-list", "setup-wifi-open", "setup-wifi-move",
              "setup-wifi-forget", "setup-wifi-forget-joined",
              "setup-wifi-join")
}
FIXTURE_FILES["setup-wifi-empty"] = {"wifi.ini": "",
                                     "settings.ini": "[wifi]\nseeded=1\n"}
FIXTURE_FILES["setup-wifi-add"] = FIXTURE_FILES["setup-wifi-empty"]
FIXTURE_FILES["setup-wifi-add-esc"] = FIXTURE_FILES["setup-wifi-empty"]
FIXTURE_FILES["setup-wifi-add-trailing-space"] = FIXTURE_FILES["setup-wifi-empty"]
FIXTURE_FILES["host-delete-save-fails"] = {"keys/id_solo.pem": "not a key\n"}
FIXTURE_FILES["editor-signin-step"] = {"keys/id_a.pem": "not a key\n",
                                       "keys/id_b.pem": "not a key\n"}
FIXTURE_FILES["notes-load"] = {"settings.ini": "[notify]\npopup_s=4\n"}
FIXTURE_FILES["status-old-ini"] = {"settings.ini": "[status]\nbar=1\n"}
FIXTURE_FILES["island-off"] = {"settings.ini": "[status]\nline=0\n"}
FIXTURE_FILES["island-always"] = {"settings.ini": "[status]\nline=2\n"}
FIXTURE_FILES["peek-open"] = {"settings.ini": "[status]\nbar=1\n"}
FIXTURE_FILES["peek-off"] = {"settings.ini": "[status]\npeek=0\n"}
FIXTURE_FILES["notes-card-motion"] = FIXTURE_FILES["notes-load"]
FIXTURE_FILES["saver-on-load"] = {"settings.ini": "[saver]\non=life\n"}
FIXTURE_FILES["saver-off-load"] = {"settings.ini": "[saver]\nenabled=0\n"}
FIXTURE_FILES["saver-on-unknown"] = {"settings.ini": "[saver]\non=bogus,mix\n"}
FIXTURE_FILES["saver-turns"] = {"settings.ini": "[saver]\non=fire, snow\n"}
FIXTURE_FILES["keys-rebind"] = {"settings.ini": "[keys]\nmenu=Super+M\n"}

# Lines a scenario must leave in a section of settings.ini.
FIXTURE_WROTE = {
    "notes-stay": ("notify", "popup_s=0"),
    "config-saver": ("saver", "enabled=0"),
    "notes-quiet": ("notify", "mode=1"),
    "notes-off": ("notify", "mode=0"),
    "saver-tick": ("saver", "on=fire"),
    "pbar-setting": ("status", "bar=0"),
    "status-setting": ("status", "result=2"),
    "status-wait-silent": ("status", "wait=2"),
    "island-line-pick": ("status", "line=0"),
    "peek-pick": ("status", "peek=0"),
}


def ini_has(path, section, line):
    """True when @p line is in @p section of the INI file at @p path."""
    here = None
    if not path.exists():
        return False
    for raw in path.read_text(encoding="utf-8").splitlines():
        text = raw.strip()
        if text.startswith("["):
            here = text.strip("[]")
        elif here == section and text.replace(" ", "") == line:
            return True
    return False


def run(sim, name, script, window):
    """Run one scenario on its own storage copy. Returns (ok, output)."""
    try:
        with tempfile.TemporaryDirectory(prefix="deck-regress-") as tmp:
            fixture = Path(tmp) / "storage"
            shutil.copytree(ROOT / "sim_storage.example", fixture)
            ini = fixture / "profiles.ini"
            text = ini.read_text(encoding="utf-8")
            for old, new in FIXTURE_EDITS.get(name, []):
                if old not in text:
                    return False, f"fixture lacks '{old}'"
                text = text.replace(old, new, 1)
            ini.write_text(text, encoding="utf-8")
            for fname, body in FIXTURE_FILES.get(name, {}).items():
                (fixture / fname).write_text(body, encoding="utf-8")
            for dname in FIXTURE_DIRS.get(name, []):
                (fixture / dname).mkdir()
            mode =([] if window else ["--headless"]) + (
                ["--fake-ble"] if name.startswith(("pair-", "kbd-")) else [])
            r = subprocess.run(
                [str(sim), *mode, "--storage-dir", str(fixture),
                 "--drive", script],
                timeout=timeout_s(script, window), cwd=tmp,
                capture_output=True, text=True, errors="replace",
            )
            out = r.stdout + r.stderr
            gone = [k for k in FIXTURE_KEEPS.get(name, [])
                    if not (fixture / k).exists()]
            if gone:
                return False, out + f"\ndrive: files gone after the run: {gone}"
            if r.returncode == 0 and name in FIXTURE_WROTE:
                section, line = FIXTURE_WROTE[name]
                if not ini_has(fixture / "settings.ini", section, line):
                    return False, out + (
                        f"\ndrive: settings.ini lacks {line} in [{section}]")
            return r.returncode == 0, out
    except subprocess.TimeoutExpired:
        return False, "timed out"


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("sim", nargs="?", default=str(SIM_DEFAULT))
    ap.add_argument("-k", metavar="PATTERN", default="",
                    help="run the scenarios whose name matches")
    ap.add_argument("-j", metavar="N", type=int, default=8,
                    help="scenarios side by side (default 8)")
    ap.add_argument("--window", action="store_true",
                    help="show each run in a window, at real speed")
    args = ap.parse_args()

    sim = Path(args.sim).resolve()
    if not sim.exists():
        print(f"simulator not found: {sim} (build it first)")
        return 2
    names = [n for n in SCENARIOS if re.search(args.k, n)]
    if not names:
        print(f"no scenario matches '{args.k}'")
        return 2

    jobs = 1 if args.window else max(1, args.j)
    with ThreadPoolExecutor(jobs) as pool:
        results = list(pool.map(
            lambda n: run(sim, n, SCENARIOS[n], args.window), names))

    failed = []
    for name, (ok, out) in zip(names, results):
        print(f"{'PASS' if ok else 'FAIL'}  {name}")
        if not ok:
            failed.append(name)
            # The simulator names the failed step on a "drive:" line.
            lines = [l for l in out.splitlines() if "drive:" in l]
            for line in lines[-3:] or out.splitlines()[-3:]:
                print(f"      {line}")

    print(f"\n{len(names) - len(failed)}/{len(names)} scenarios pass")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
