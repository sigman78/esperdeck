# Cyberdeck User Guide

How to use the device — no source code knowledge needed. If you want to
build or modify the firmware instead, start with the
[README](../README.md) and [`DEVELOPMENT.md`](DEVELOPMENT.md).

**What is this thing?** A standalone SSH (Secure Shell) terminal: a 7"
touchscreen that connects to your servers over WiFi, with a Bluetooth
keyboard for typing. No laptop involved. You store connection profiles on
the device, tap one, and you are in a remote shell.

Contents:

1. [Turning it on](#1-turning-it-on)
2. [The HOME screen](#2-the-home-screen)
3. [Getting on WiFi](#3-getting-on-wifi)
4. [Pairing a keyboard](#4-pairing-a-keyboard)
5. [Adding an SSH connection](#5-adding-an-ssh-connection)
6. [Connecting, and the host-key question](#6-connecting-and-the-host-key-question)
7. [Using the terminal](#7-using-the-terminal)
8. [Setup and the session menu](#8-setup-and-the-session-menu)
9. [Securing the deck with an access code](#9-securing-the-deck-with-an-access-code)
10. [Auto-lock and the screensaver](#10-auto-lock-and-the-screensaver)
11. [Resetting things](#11-resetting-things)
12. [Troubleshooting](#12-troubleshooting)
13. [Trying it on a PC first](#13-trying-it-on-a-pc-first)

---

## 1. Turning it on

Power on and you get a boot splash (the CYBER*DECK logo). Any key or tap
skips it.

- **No access code set** (factory state): you land directly on the HOME
  screen.
- **Access code set** (see [section 9](#9-securing-the-deck-with-an-access-code)):
  you land on a PIN pad first. The deck stays locked until you enter the
  code.

**First boot note:** a fresh device shows one placeholder profile tile
(usually `user@192.168.1.100`). It comes from build-time defaults, not from
anything real — edit or delete it and add your own
([section 5](#5-adding-an-ssh-connection)).

## 2. The HOME screen

HOME lists your hosts as tiles, two per row: the name, `user@host` (plus
`:port` when it is not 22) and the tile number. The top left shows the
CYBERDECK name and the firmware version; a crowded header drops the
version first, then the name. More than a page shows a pager at the top
right, with the page number between its two buttons.

- **Tap a tile** to connect. **Long-press it** (or press **Space**) to open
  the host page: details, Connect, Edit, Delete and Move earlier / later.
  With a keyboard: arrows + **Enter**, or a digit **1**-**9** to connect to
  that tile of the shown page. An arrow key at the edge of a page turns
  it: Down from the last row, Up from the first row, Right from the last
  tile, Left from the first.
- The buttons at the top right: **+ New**, **Setup** (the settings),
  **Lock** (once an access code exists) and **Pair** (while no keyboard
  is bonded).
- The status bar at the bottom shows WiFi (`NET`, with signal bars),
  keyboard (`KBD`, with caps and num lock) and the clock. When a link
  comes up, its chip stretches for a few seconds: `NET` shows the network
  name and address, `KBD` the keyboard name. It says "link lost" or
  "disconnected" when a link drops. The row stays on every page except
  the session and the screensaver. A `PHN` dot at the top shows an enrolled phone nearby (walk-away lock,
  [section 10](#10-auto-lock-and-the-screensaver)).

Keyboard shortcuts on HOME: **R** reloads profiles, **W** reconnects WiFi,
**N** creates a new profile, **B** opens keyboard pairing, **L** locks the
deck (when a code exists), **P** enrolls a phone (when the build includes
phone presence). Shift+PgUp / Shift+PgDn flip pages. A long-press away
from the tiles also opens keyboard pairing.

## 3. Getting on WiFi

The deck joins stored networks automatically, in the order they are
listed. To add a network without any cable:

1. Open **Setup → Wi-Fi → Add from phone**.
2. The page lists four numbered steps: get the "ESP SoftAP Provisioning"
   app, join the Wi-Fi the page names, enter the **proof code** it shows,
   and pick your network in the app. The proof code confirms you are
   talking to *this* deck and not a neighbor. A QR code sits beside the
   steps when the screen has room for it. Scan it with the app.
3. A line under the steps says what the deck is doing: waiting for the
   phone, then testing the network.
4. On success the page says "Joined <name>. Saved." and returns to HOME
   after a moment. On failure it says the password was wrong or the
   network was not found, and the steps stay on screen. Try again from the
   app.

The header bar or Esc cancels and turns the hotspot off. While the deck
tests the network, only Esc or a long press on the header bar cancels, so
a stray touch cannot break the phone's session.

**Setup → Wi-Fi** shows the link: network, address, gateway and signal
(good, fair or weak). **Reconnect** retries the stored networks (same as
pressing **W** on HOME). Your saved networks follow as tiles, in the order
the deck tries them. Tap one to open its page: Join now makes it the
first choice and reconnects, Move earlier and Move later change the
order, and Forget removes it after a question. A network marked "locked"
keeps its password in the keystore until you unlock the deck.

**Add by hand** opens a form for a network you type on the keyboard:
**Network** (its name) and **Password** (8 to 63 characters, or empty for
an open network). Save stays off until both fit, and the form says what is
wrong. The **Show** switch beside the password reveals what you typed. Esc asks before it drops a draft.
An idle deck locks and loses the draft.

## 4. Pairing a keyboard

Any Bluetooth Low Energy (BLE) keyboard should work.

1. Put the keyboard in pairing mode.
2. On the deck: tap **Pair**, press **B**, or long-press
   HOME away from the tiles.
3. The **Pair keyboard** page scans. A line under the header says
   "Scanning for keyboards", then "2 found. Tap yours." Each keyboard is a
   tile with its name and address type. Tap yours, or move to it and
   press Enter. In the last ten seconds before the idle timeout, the
   line adds "closes in 9 s". The header bar or Esc leaves without pairing.

Once paired, the keyboard reconnects by itself — the `KBD` light tells you
when it's linked. **Setup → Keyboard** shows the connected keyboard and
its address, then one tile per paired keyboard ("connected" or "paired").
Tap a tile to open its page: name, address and state, and **Forget**,
which asks first and drops only that keyboard. To unpair everything, use
**Forget all** at the bottom of the section, or the **Forget bonds**
button at the bottom of the pairing page. Both ask first on their own
page; Cancel is the default answer. After you confirm on the pairing
page, the scan starts again from clean bonds.

No keyboard at hand? The whole interface works by touch, and a USB cable
into the same port used for flashing also delivers keystrokes.

## 5. Adding an SSH connection

Three ways, pick what's convenient:

- **On the device.** Tap **+ New** on HOME, or press N. The form has
  Name, User, Host and Port. **Sign-in** is a password or a stored key:
  each press steps to the next one (password, each stored key, then
  password again), and the dim number is its place in that list.
  **Via** is ssh or mosh. The password, or a key's optional passphrase,
  has a **Show** switch beside it. **Command** is optional (see below);
  on a mosh host the **Echo** control sits beside it, and each press
  steps it off, adaptive, always. A host needs a name, an address and a
  user. The port is a number from 1 to 65535. **Save**, at the top
  right, stays grey until the form is valid. The form is the same five
  rows on every font.
- **From your phone.** **Setup → Hosts → From phone**: same
  steps-and-QR page as WiFi onboarding. Join the deck's temporary
  hotspot, enter the Wi-Fi password the page shows, open the address in a
  browser, fill in the form and save. Repeat for more hosts.
- **From your PC.** **Setup → Hosts → From PC**: the
  deck (already on your WiFi) serves a form at the address it shows,
  with the proof code beside it. **Heads-up:** this runs over plain HTTP
  on your local network. The page says "Plain HTTP. Use it on a network
  you trust", and it means it.

Both pages keep a line under the steps: "Waiting for a browser", then
"Imported nas (2 saved)" or "Removed nas (1 removed)" after each save,
or "Rejected: <reason>" in red. The header bar or Esc ends the session.
Whatever you saved is already stored.

To edit, delete, or move a profile, hold its tile on HOME (or press
Space on it) for the host page. **+ New** on HOME adds one. Delete asks
you to confirm.

**Filling in the form.** Tap a field, or press Enter on it, and type.
A letter on a focused field starts typing at once. Left and Right move
the caret and Backspace deletes before it. Enter, Esc, Up or Down end
typing. **Tab** goes to the next control and starts typing in a field,
so you can fill the whole form with text and Tab. Esc outside a field,
or the back bar, leaves the form. If you changed anything it asks
"Discard the changes?" and Cancel returns to the form. While the deck
is locked, saving a host that has a stored password asks you to unlock
first.

**mosh instead of SSH.** **Via** picks how the session runs. **ssh**
is the default. **mosh** signs in over SSH, starts `mosh-server` on the
host, and then talks to it over UDP. A mosh session survives Wi-Fi
drops and sleep. While the server is silent, a note counts the
seconds; nothing drops. The host needs `mosh-server` installed and a
UDP port open (60000-61000 by default). Other mosh options go in the
host's section of `profiles.ini`, by hand for now:

| Key | Default | What |
|---|---|---|
| `mosh_command` | `mosh-server` | The server program, for one outside `PATH` |
| `mosh_locale` | `LANG=en_US.UTF-8` | The locale the server runs under |
| `mosh_port_lo`, `mosh_port_hi` | the server's range | The UDP port, or range, to use |
| `mosh_orphan_s` | `86400` | Seconds a server left alone waits for the deck; 0 = forever |
| `mosh_truecolor` | `0` | 1 tells the host's programs that 24-bit colour works |

Saving or renaming the host on the deck keeps these keys.

**A command instead of a shell.** **Command** on the host form (and
on the From phone / From PC page) holds a command the host runs in
place of your login shell, as `ssh -t host COMMAND` does. Blank means
the login shell. The best use is tmux:

```
tmux new -A -s deck
```

The standard firmware reconnects a dropped session by itself while
the terminal is on screen. So a Wi-Fi drop costs you nothing: the deck
signs in again, and `-A` attaches to the same tmux session, with your
programs still running. After any other end, connect again by hand and
you land in the same place. Detaching from tmux (or the command
exiting) ends the session, as `exit` does. A command that fails says
so: "NO CARRIER - command exit 127" means the host found no such
program. The command runs under your login shell, so pipes, `;` and
quotes work. Over mosh it runs the same way, inside the mosh session.
The limit is 127 characters on one line. The key in `profiles.ini` is
`command=`. On the From PC / From phone page a blank **Command**
clears the stored one, so press **EDIT** on the host first to load what
it holds.

**Careful when deleting or re-keying a profile:** if no other profile
still uses its private key, the key goes with it. The pinned host
fingerprint stays; **Clear host keys** in Setup drops the pins.

## 6. Connecting, and the host-key question

Tap a tile and the deck connects. A panel shows the host, the Wi-Fi
network, `user@host port` and a live line: the seconds of this try
("Try 2, 14 s" from the second try on), or "Next try in 3 s" while it
waits to retry. **Cancel** (tap it, or press **Esc** or **Enter**) stops
the connect. A tap anywhere else does nothing.

When a connect fails for good, the panel turns red: "No session on
*name*", the reason, and three buttons. **Try again** connects once more
with the stored host. **Edit host** opens the host form; closing it
returns to HOME. **Back** (or **Esc**) returns to HOME. The deck clears the
password it held for that try as soon as the page opens. Try again reads
it from storage again, and asks for the access code first if the keys
are locked.

The first time you reach a new server, the deck stops at **New host key**
with the server's fingerprint. This is *trust on first use*: you are
being asked "is this really my server?" If you can, compare the
fingerprint with one shown on the server itself (`ssh-keygen -lf` on the
host key). **Trust and connect** pins the fingerprint and connects;
**Cancel** (or **Esc**) returns to HOME.

If a *known* server ever presents a **different** key, the page reads
**Host key changed**, with a red stripe. That either means the server
was reinstalled, or someone is intercepting the connection. **Cancel**
is the default. **Replace key** opens a second question, "Replace the
pinned key?", and Cancel is the default there too. Only **Replace**
there pins the new key. No password or key is ever sent before this
check passes.

## 7. Using the terminal

Once connected you are in a normal terminal — vim, htop, mc, tmux all
work, in color, at your chosen font size.

- **Menu:** press **F12** or long-press the screen. The menu is a sheet in the
  middle of the screen. Its first line is the **Title** the remote set
  for the session ("not set" until it sets one). Under it are four
  actions: **Notifications**, **Setup**, **Reset terminal** and a red
  **Disconnect**. The last line shows the deck's uptime and the
  session's age. The title bar, **Esc**, **F12** or a tap outside the
  sheet resume the session.
- **Reset terminal:** menu → Reset terminal. The link stays up; the
  terminal state (colors, modes, scrollback) goes back to power-on and
  the remote program is asked to repaint, like `reset` in a shell. Use it
  when the picture is wedged but the session is alive. A full-screen
  program may need restarting afterwards if its arrow keys misbehave.
- **Extended keys:** programs such as neovim, fish and kakoune can ask
  the deck to report keys in kitty's or xterm's extended form, so they
  can tell Ctrl+I from Tab and Ctrl+Shift+A from Ctrl+A. This needs no
  setting. If such a program crashes and leaves it on, Ctrl+C shows as
  `^[[99;5u`: type `reset` and Enter, or use Reset terminal.
- **Truecolor:** the deck draws 24-bit colour (shown as the panel's
  65,536 colours) and sets `COLORTERM=truecolor` for the session. The
  server keeps that only if its sshd lists it: add `COLORTERM` to
  `AcceptEnv` in `sshd_config`, or put `export COLORTERM=truecolor` in
  your shell profile. Neovim also asks the deck directly. tmux needs
  `set -as terminal-features ',xterm-256color:RGB'`.
- **Scrollback:** **Shift+PageUp / Shift+PageDown**, or drag along the
  right edge of the screen. A position marker appears while you scroll;
  any other key snaps back to live output. Shift+PageUp / Shift+PageDown
  go to the remote until there is scrollback, and while a full-screen
  program (vim, less, tmux) runs.
- **F12 twice:** two presses within half a second send F12 to the remote
  and open no menu. One press opens the menu after that half second.
- **Deck shortcuts:** the deck keeps the chords below for itself. The
  remote never sees them. **Super** is the Windows or Command key.

  | Keys | Does |
  |------|------|
  | F12 | the menu |
  | Shift+PageUp / Shift+PageDown | a page of scrollback |
  | Super+Up / Super+Down | a line of scrollback |
  | Super+End | back to live output |
  | Super+S | the status page |
  | Super+N | the notification history |
  | Super+R | Reset terminal |
  | Super+L | lock the deck (on HOME and other pages; in a session it says to disconnect first) |

  To change them, edit the `[keys]` section of `settings.ini`. Each line
  is an action and up to two chords split by a comma, such as
  `menu=F12, Super+M`. An empty value turns the shortcut off. Actions:
  `menu`, `page_up`, `page_down`, `line_up`, `line_down`, `live`,
  `status`, `notes`, `reset`, `lock`, plus `disconnect` and `bar`
  (progress bar on/off), which have no default keys. A line that does
  not parse keeps its default.
- **Keypad:** with Num Lock off the keypad moves the cursor (8 up, 2
  down, and so on); with it on, it types digits. The deck starts each
  keyboard link with Num Lock off.
- **Disconnect:** menu → Disconnect (the screen does a CRT power-off
  collapse, then HOME). If the remote side ends the session, you land back
  on HOME too.

### Title and notifications from the remote

A program on the remote can tell you two things that are not part of
the terminal picture.

**The title.** Most shells set a window title at each prompt, such as
`user@host: ~/src`. The deck shows it on the **Title** line of the menu
(**F12**). A long title ends in "…".

**A notification.** A program can raise a short alert, such as "build
finished". The deck shows it as a card at the top right of the terminal:
the host's name on the first row, then the title and up to two lines of
text. The first row is the deck's own, so text from the remote cannot
pass for a message from the deck. The card slides in from the right
edge and slides back out when it leaves.

- The card leaves after the popup time, when you tap it, or when
  **F12** opens the menu. No key takes it down: in a session every key
  but the deck shortcuts goes to the remote.
- A newer notification replaces the card, and "+N" on its first row
  counts the ones that came with it.
- A card shows only over the live terminal. If a notification arrives
  while the menu, Setup or another page covers the terminal, it goes to
  the history. Back on the terminal a note says how many arrived.
- **F12 → Notifications** opens the history: one row for each of the
  last 16 notifications, newest first, with its age. A blue mark means
  unread, and "×3" means the same text arrived three times. The part on
  the menu shows how many are unread. Leaving the page marks all read.
- **Clear** in the page's bar empties the history. With a keyboard,
  **Enter** goes back; press **→** first to reach Clear.
- A row shows one line. Long text is cut with "…", and the deck shows
  the rest nowhere.
- The history lives in memory only. It ends with the session and when
  the deck locks.

To send one from the remote shell:

```sh
printf '\033]777;notify;Build;finished, 3 warnings\a'
printf '\033]9;backup done\a'
```

The first form has a title and a text, the second a text only. For
example, `make; printf '\033]9;make is done\a'` tells you when a long
build ends while you look at something else. Text only: an emoji is
dropped.

**Setup → System** has the two settings. **Notifications**: *popup*
(card and history), *quiet* (history only, no card and no note) or
*off* (nothing is kept). **Popup time**: 4 s, 8 s, 15 s or *stay*,
which keeps the card up until you tap it or press F12. You can change
both during a session through **F12 → Setup**; *quiet* is the way out
when a program sends too many.

## 8. Setup and the session menu

Open **Setup** from HOME (the **Setup** button) or in-session (**F12 →
Setup**). Setup is a grid of eight tiles. Each tile shows its section and
the present state, such as "3 stored" or "HomeAP  -55 dBm". Tap a tile, or
move with the arrows and press **Enter**. The bar at the top, or **Esc**,
goes back one level.

Inside a section each switch and each choice has a row: its name on the
left, the control on the right. A choice shows all its options in one bar,
the chosen one underlined; tap one to choose it. A switch shows On (knob
right, green) or Off (knob left, grey) and flips when tapped. Actions run
when tapped. **A change applies at once.** An action that cannot be undone asks first on a page of its own;
**Cancel** is the default answer. A long section pages: use the arrows in
the bar or **Shift+PageUp / Shift+PageDown**. Destructive actions (red) sit
apart at the bottom of the section, on its last page.

| Section | What's there |
|---|---|
| **Hosts** | + New; From phone; From PC (import, [section 5](#5-adding-an-ssh-connection)); then your stored hosts as tiles. Tap one to open its host page: Connect, Edit, Delete, Move. Back or Delete returns to this list. During a live session the tiles and + New are grey. |
| **Wi-Fi** | Link facts; Reconnect; Add from phone; Add by hand; your saved networks as tiles ([section 3](#3-getting-on-wifi)) |
| **Keyboard** | Link facts; Pair keyboard; your paired keyboards as tiles (a page each, with Forget); Forget all, which asks first ([section 4](#4-pairing-a-keyboard)) |
| **CRT FX** | Scanlines and Bold pop (switches); Phosphor (color / green / amber) |
| **Motion FX** | Wobble, Wipe in, Collapse, Static |
| **System** | Font size (8×16 / 10×20 / 12×24; another size asks, then the deck restarts and an open session ends); Saver + lock timeout in minutes; Edge scroll switch; Notifications (off / quiet / popup) and Popup time (4 s / 8 s / 15 s / stay) ([section 7](#7-using-the-terminal)); Clear host keys and Factory reset, both ask first ([section 11](#11-resetting-things)) |
| **Keystore** | Create keystore / Change code / Remove code / Lock deck ([section 9](#9-securing-the-deck-with-an-access-code)) |
| **Saver** | One tile for each screensaver. A tap ticks it or unticks it ([section 10](#10-auto-lock-and-the-screensaver)) |

In a session, **F12** or a long press opens the **session menu**: a sheet in
the middle of the screen, over the dimmed terminal
([section 7](#7-using-the-terminal)).

## 9. Securing the deck with an access code

Out of the box, **everything on the deck is stored in plain text** —
passwords in `profiles.ini`, the WiFi password in `wifi.ini`, private keys
as plain files. Anyone who picks the device up can use it. If that
matters for your keys and networks, create a keystore.

**Setup → Keystore → Create keystore** walks you through choosing
an access code on a PIN pad (4–6 digits, auto-submits at your chosen
length; a keyboard-typed passphrase also works). From that moment:

- Stored private keys and secrets are **encrypted** with a key derived
  from your code (Argon2 — deliberately slow to brute-force; unlocking
  takes about a second).
- The deck **boots locked, wakes locked, and locks on demand** (the **Lock** button, or **L** on HOME). The PIN pad is the only way in — there is
  no skip.
- Wrong codes get punished: after 4 free tries the deck makes you wait
  30 seconds, then 60, 120... up to 15 minutes per try. **Rebooting does
  not reset the wait.**

**The code pad.** Tap the digits or type them on a keyboard. The entry
line shows one dot per character; once the code length is known, the
characters still to come show as small dots. While you choose a new code
the newest character shows for a moment. The backspace key and **OK**
are dimmed until something is typed. Typing on a keyboard never lights
the pad keys, so nobody can read the code off the screen. A wrong code
shows "wrong code" in red; after repeated failures the line also counts
down the wait. The back arrow in the header (or **Esc**) cancels, except
on the lock screen, which has no way out.

**Change code** and **Remove code** are on the same menu page. Removing
the code decrypts everything back to plain files — it asks you to prove
the code first.

> **There is no recovery.** No master key, no backdoor, no "forgot my
> code" flow. If you forget the code, the encrypted keys and secrets are
> gone for good; a factory reset gives you a working (empty) deck back.
> Pick a code you will remember, and keep copies of important private
> keys somewhere else.

## 10. Auto-lock and the screensaver

- **Setup → System → "Saver + lock"** (1/3/5/10/30 minutes)
  controls when the screensaver starts on an idle HOME
  screen — and, once a keystore exists, when the deck re-locks. Waking
  from the saver lands on the PIN pad.
- **Setup → Saver** has one tile for each screensaver. A tap ticks a
  saver ("✓ on", green stripe) or unticks it ("off"). The ticked ones
  take turns of two minutes. With one ticked, the deck always shows
  that one. The last ticked saver stays on. A new deck has the rain
  ticked.

  Each saver shows the time in its own way, and moves it to a new place
  every 30 seconds or sooner:

  | Saver | What you see |
  |---|---|
  | **rain** | Digital rain paints the time, then washes it off. |
  | **fire** | The digits burn white-hot under their flames, then fade to embers. |
  | **life** | Conway's Game of Life. Every 10 seconds the time lands on the field, holds for a moment, then boils away. |
  | **sparks** | Fireworks. The time hangs in the dark, and each burst lights the digits near it. A new minute gets a salvo. |
  | **snow** | Snow settles on the digits and on the ground. When the time changes or moves, the caps fall off. |

  Until the deck has the time (no Wi-Fi yet), each one plays with no
  clock.
- **Phone presence** (if the build includes it): press **P** on HOME and
  follow the toast — pair the deck from your phone once. Afterwards the
  `PHN` light shows whether your phone is in range, and about a minute
  after the phone disappears, the deck locks itself.
- A live SSH session is never interrupted by the saver — an open session
  keeps the deck open.

## 11. Resetting things

Both live under **Setup → System**, and both ask first on a page of their
own. **Cancel** is the default answer, so treat the red button as final.

- **Clear host keys** drops every pinned server fingerprint. The next
  connect to each server asks the trust question again ([section
  6](#6-connecting-and-the-host-key-question)).
- **Factory reset** wipes everything: profiles, WiFi networks, pinned host
  keys, keyboard bonds, effect settings, private keys, and the keystore.
  The deck is back to its out-of-the-box state (reboot advised, as the
  screen says).

## 12. Troubleshooting

- **WiFi won't connect.** `NET` stays dark: check **Setup → Wi-Fi →
  Reconnect** first; if the network is new, re-run "Add from phone".
  Remember the factory placeholder network is not real.
- **Keyboard won't pair.** Make sure it is in pairing mode and not still
  bonded to another host. Forget it under **Setup → Keyboard**, then pair again.
- **"ACCESS DENIED", then a countdown.** Wrong code, and you are inside the
  retry backoff. Waiting is the only option — the timer survives reboots.
- **Forgot the access code.** There is no recovery ([section
  9](#9-securing-the-deck-with-an-access-code)). Factory reset restores a
  usable, empty device.
- **Import page rejected my proof code.** The code expires with the
  session — restart the import from the menu and use the freshly shown
  code.
- **"Host key changed" on a server that didn't change.** Did the server
  get reinstalled or re-keyed? If genuinely yes, choose **Replace key**
  and then **Replace**, or clear host keys. If you can't explain it,
  don't connect.
- **"No session on ..." after a connect.** The page names the reason:
  "Sign in refused" (check the password or key), a transport error such
  as "Connection refused" (check the address and port), or a key file
  that cannot be read. **Edit host** fixes the entry, then **Try again**.

- **A notification does not appear.** Check these in order:
  - **Setup → System → Notifications** is *popup*. *quiet* keeps the
    history and shows no card; *off* keeps nothing.
  - The program runs inside tmux or screen. They keep a notification
    to themselves. tmux passes one on only when the program wraps it
    for tmux and tmux allows it (`set -g allow-passthrough on`); no one
    has tried that with the deck yet. The title does arrive when tmux
    forwards it (`set -g set-titles on`).
  - The tool picks its method from the terminal's name. The deck
    reports `xterm-256color`, so a tool that looks for iTerm2 or kitty
    sends nothing. Point it at "OSC 9" or "OSC 777", or add a `printf`
    line to your script. OSC (Operating System Command) is the family
    of terminal codes behind the two `printf` forms in
    [section 7](#7-using-the-terminal), and tools name them by number.
  - The same text arrived less than 10 s ago. A repeat raises no new
    card; it raises the "×N" count in the history.
  - It is a progress report (`OSC 9;4`), which some tools send in
    place of an alert. The deck ignores those.
- **Notifications are gone after a drop.** The standard firmware
  reconnects a dropped session by itself, and keeps the history, only
  while the terminal is on screen. A drop while the menu, Setup or the
  history is open ends the session, and the history with it.

## 13. Trying it on a PC first

The same firmware builds as a Windows program:

```
cyberdeck_sim.exe [host [port [user [password]]]]
```

The optional arguments become a ready-made profile. The simulator reads
its storage from a plain `sim_storage/` folder next to it (edit
`profiles.ini` and `wifi.ini` with a text editor), the mouse acts as the
touchscreen (long-press = right-click), and **F12** opens the menu, same
as the device. Differences from hardware: no Bluetooth (your PC keyboard
is the keyboard), WiFi is assumed connected, and the font size is fixed
at build time. Build instructions: [`DEVELOPMENT.md`](DEVELOPMENT.md).
