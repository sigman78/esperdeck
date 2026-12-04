# Keyboard: extended key reporting and deck shortcuts

> **Status: stages 1, 2 and 3 BUILT 2026-12-03.** The
> owner accepted every default below the same day: see "Decisions" at
> the end. The shortcut defaults are a first guess and none has been
> play-tested. Where a built stage differs from this text, "Built so
> far" near the end says so.

**Purpose:** let a remote program tell every key apart (Ctrl+I from
Tab, Ctrl+Shift+A from Ctrl+A, Esc from Alt+key, a key's release from
its press), and let the deck keep its own shortcuts while it does.

Two jobs share one change. The remote side speaks two protocols: the
kitty keyboard protocol and xterm's modifyOtherKeys. The deck side gets
a table of its own shortcuts that you can rebind. Both need the same
thing the deck lacks today: the identity of each key must survive until
the point where the key is sent.

Acronyms: HID is Human Interface Device, the USB and Bluetooth
keyboard standard; a HID usage is the number of a physical key. CSI is
Control Sequence Introducer, `ESC [`. SS3 is `ESC O`. MOK is xterm's
modifyOtherKeys. RIS is the full reset, `ESC c`. DECSTR is the soft
reset, `CSI ! p`. DA1 is the device attributes query, `CSI c`. DECKPAM
and DECKPNM switch the numeric keypad between application and numeric
mode (`ESC =`, `ESC >`). TUI is a full-screen text program. DRAM here
means the internal RAM, which is scarce.

---

## Where the deck is today

- **The driver turns keys into bytes.** For each new key press the BLE
  driver either writes bytes (US layout, Ctrl and Alt folded in) or,
  for arrows, the navigation keys and F1 to F12, posts the HID usage
  for the session to encode. After that the key's identity is gone.
- **Lost on the way:** key releases; repeat (a repeat is the press
  posted again); a modifier pressed on its own; Caps Lock and Num Lock
  state, which never leave the deck; the GUI key (Win, Cmd), which is
  dropped.
- **The parser ignores the requests.** `tsm` drops every CSI that has a
  `<`, `=`, `>` or `?` marker, so `CSI > 1 u` (kitty) and `CSI > 4 ; 2 m`
  (MOK) do nothing. The deck answers DA1 only.
- **Deck shortcuts are hard-coded:** F12 opens the menu and steps back
  inside it; Shift+PgUp and Shift+PgDn page the scrollback. The rest is
  touch.
- **Wrong today, whatever the protocol:**
  - Shift+Tab sends a plain Tab. xterm sends `CSI Z`.
  - The numeric keypad sends nothing, except Enter.
  - Ctrl with punctuation masks the character with 0x1F: Ctrl+; sends
    Esc, Ctrl+, sends form feed, Ctrl+3 sends XOFF (0x13), and
    Ctrl+Backspace sends 0x1F where xterm sends 0x08.

## The protocols

### kitty keyboard protocol

The specification is "Comprehensive keyboard handling in terminals"
on the kitty site. A program turns features on in steps, by flags:

| Flag | Name | Effect |
|---|---|---|
| 1 | Disambiguate | Esc and Ctrl/Alt combinations become `CSI code ; mods u`. Enter, Tab and Backspace keep their legacy bytes, so `reset` can still be typed after a program dies with the mode on. |
| 2 | Event types | Repeat and release events: `CSI code ; mods:2 u`, `:3 u`. |
| 4 | Alternate keys | The shifted key and the base-layout key after the code: `CSI 97:65 ; 2 u`. |
| 8 | All keys as escapes | Plain text keys, Enter, Tab, Backspace, a modifier pressed alone, and lock state, all as escape codes. Implies 1. |
| 16 | Associated text | The text the key typed, as code points after a third `;`. Only with 8. |

- **Requests.** `CSI > flags u` pushes, `CSI < n u` pops n entries,
  `CSI = flags ; mode u` sets (mode 1 replaces, 2 adds, 3 removes), and
  `CSI ? u` asks. The answer is `CSI ? flags u`. A program detects
  support by sending `CSI ? u` and then DA1: a DA1 answer with no flags
  answer before it means no support.
- **Stacks.** The main and alternate screens keep separate stacks. The
  terminal picks the size limit. A push onto a full stack drops the
  oldest entry. A pop that empties the stack resets all flags. The
  specification says nothing about RIS or switching screens.
- **Key event.** `CSI code[:shifted[:base]] ; mods[:event] ; text u`.
  The code is the key's unshifted character (Ctrl+Shift+A is
  `CSI 97 ; 6 u`), or a number for keys with no character. `mods` is
  1 plus the bits: Shift 1, Alt 2, Ctrl 4, Super 8, Hyper 16, Meta 32,
  Caps Lock 64, Num Lock 128.
- **Keys with no character** keep their xterm forms where they have
  one (`CSI 1 ; mods A`, `CSI 15 ; mods ~`; F3 is `CSI 13 ~`, because
  `CSI R` clashes with the cursor position report). The rest use codes
  in the Unicode private use area: Caps Lock 57358 to Menu 57363,
  F13 to F35 57376 to 57398, keypad keys 57399 to 57427, media keys
  57428 to 57440, left and right modifiers 57441 to 57454.
- **Who asks for it** (the specification's own list): Neovim, Vim,
  Helix, kakoune, Emacs with the kkp package, Yazi, aerc; the fish and
  nushell shells; the crossterm, textual, bubbletea, tcell and
  notcurses libraries, which most Rust, Go and Python TUIs sit on.

### xterm modifyOtherKeys

- **Requests.** `CSI > 4 ; level m` sets the level, `CSI > 4 m`
  resets it to the default, `CSI > 4 n` disables it. `CSI ? 4 m` asks;
  xterm answers in the form of the set request.
- **Levels.** 0 is off. 1 encodes modified keys except those with a
  well-known meaning, such as Tab and Backspace. 2 encodes every
  modified key. (A level 3, for unmodified keys too, appears only in a
  summary that was not confirmed; it is not planned.)
- **Key event.** `CSI 27 ; mods ; code ~`, `mods` as above with
  Shift 1, Alt 2, Ctrl 4, Meta 8. xterm's other format
  (`CSI code ; mods u`, chosen with `CSI > 4 ; 1 f`) is not planned.
- **Who asks for it:** Vim when `TERM` names xterm (the deck sends
  `xterm-256color`); tmux, from the terminal it runs in; Emacs; Neovim
  and fish when kitty's protocol is not offered.

### What the deck does already

xterm's modified cursor and function keys (`CSI 1 ; 5 A`,
`CSI 15 ; 2 ~`) are in `vtkeys` today and stay.

## The plan in one picture

```
 BLE driver / sim / UART        shell (cyberdeck_app)               remote
 every key edge:          ┌─▶ deck shortcut table ──▶ deck action
 usage, L/R mods,  ─queue─┤     (eats press, repeat, release)
 press/repeat/release,    └─▶ key encoder ─────────────────────▶ ssh_client_send
 lock state                     legacy │ MOK │ kitty
                                 mode from tsm (stacks, level, DECCKM, DECKPAM)
```

- **One key event for every key.** The driver posts each edge: the HID
  usage, the modifier byte with left and right kept apart, the action
  (press, repeat, release), and the lock state. A modifier pressed
  alone is an event too. The driver no longer owns the layout.
- **One layout table, portable.** The US table moves out of the driver
  into a new pure component, `keys`, with the encoder. It gives the
  text a key types and the codes kitty wants (unshifted, shifted,
  base). Only US exists; the table is shaped so a second layout is a
  second table.
- **One place matches, one place encodes.** The shell first checks the
  deck's shortcut table, then hands the rest to the encoder, which
  reads the terminal's modes under the terminal lock, as DECCKM is read
  today.
- **Other backends.** The simulator posts SDL scancodes, which are HID
  usages, and drops its separate text path (so it types US, as the
  deck does). UART input stays raw bytes and is sent as it comes.
- **Releases stop at the shell's front door.** Everything that reacts
  to "any key" today (the status "seen" rule, the idle timer, the
  snap back from scrollback, every menu and form) sees presses and
  repeats only. Releases and lone modifiers go to the shortcut table
  and the session encoder and nowhere else.

## The encoder

Which form a key takes, first match wins:

1. **kitty**, when the current screen's flags include 1 or 8. With
   flag 2 alone, a press stays legacy and its repeat and release take
   kitty's form.
2. **MOK**, when the level is 1 or 2 and the key is one it covers.
3. **Legacy**, as xterm sends it by default.

Legacy fixes that come with the new table:

- Shift+Tab sends `CSI Z`.
- Ctrl follows xterm's table: Ctrl+Space and Ctrl+2 send NUL, Ctrl+A
  to Ctrl+Z send 1 to 26, Ctrl+3 to Ctrl+7 and Ctrl+[ \ ] ^ _ / send
  0x1B to 0x1F, Ctrl+8 and Ctrl+? send DEL, Ctrl+Backspace sends 0x08.
  Other punctuation is sent unchanged. (Check each row against the
  kitty specification's legacy table while building.)
- Alt still sends `ESC` before the key.
- The keypad: with Num Lock on, digits and `.`; with it off, the
  navigation keys (7 Home, 8 Up, 9 PgUp, 4 Left, 5 `CSI E`, 6 Right,
  1 End, 2 Down, 3 PgDn, 0 Insert, `.` Delete). `/ * - +` and Enter
  always type. `tsm` learns DECKPAM and DECKPNM, and in application
  mode the keypad sends xterm's SS3 forms.
- Super (the GUI key) belongs to the deck's shortcuts. A Super chord
  with no binding goes out without Super in legacy and MOK form, and
  with the Super bit in kitty form.

## Terminal state

- **Kept in `tsm`:** two kitty stacks (main, alternate) of 16 flag
  bytes each, the MOK level, and the keypad mode. About 36 bytes of
  DRAM.
- **Cleared by** a new session, RIS, DECSTR and "Reset terminal": both
  stacks, the MOK level and the keypad mode. Not at a new prompt
  (OSC 133;A): fish turns kitty's flags on at its own prompt.
- **A program that dies with the flags on** leaves Ctrl+C reaching the
  shell as `CSI 99 ; 5 u`. Enter, Tab and Backspace still work under
  flag 1, so typing `reset` works; "Reset terminal" in the session
  sheet works too.
- **Answers.** The deck answers `CSI ? u` with the current screen's
  flags and `CSI ? 4 m` with the MOK level. Both answers hold only
  numbers the deck chose. They join the OSC 7501 query in the
  exceptions to the "never answer a support query" rule in
  [host-messages.md](host-messages.md).

## Deck shortcuts

A table of named deck actions, each bound to zero or more key chords.
The shell checks it before the encoder, so a bound chord never reaches
the remote.

| Action | Default | Where |
|---|---|---|
| Menu (and Back inside it) | F12 | everywhere |
| Send F12 to the remote | F12 twice, within 0.5 s | session |
| Scrollback, a page up / down | Shift+PgUp / Shift+PgDn | session, while scrollback exists |
| Scrollback, a line up / down | Super+Up / Super+Down | session |
| Back to live | Super+End | session |
| Status page | Super+S | session |
| Notifications | Super+N | session |
| Reset terminal | Super+R | session |
| Lock | Super+L | everywhere but the lock page and a session |
| Disconnect | none | session |
| Progress bar on / off | none | session |

- **Super is the deck's modifier.** Remote terminal programs rarely
  need it. Plain Ctrl+letter chords may be bound, but no default uses
  one.
- **A taken key stays taken.** When the deck takes a press, it also
  takes that press's repeats and its release, so the remote never sees
  half a key. A repeat runs the action again only for the scroll
  actions.
- **Held keys on the way out.** When the session loses the front (the
  menu opens, a page opens), the remote gets a release for every key
  and modifier it saw pressed and has not seen released. Only matters
  with kitty flag 2.
- **F12 twice.** The first F12 waits 0.5 s before opening the menu; a
  second one in that time sends F12 to the remote instead. (F12 on its
  own then opens the menu half a second late. If that feels slow, the
  other way is Super+F12 to send F12.)
- **Stored** in `settings.ini`, section `[keys]`, one line per action:
  `status = Super+S`, several chords split by `,`, an empty value for
  none. Chord names: `Ctrl`, `Alt`, `Shift`, `Super`, then one key
  (`A`, `F12`, `PgUp`, `Up`, `Space`...). A line that does not parse
  keeps the default and logs why. Editing bindings on the deck comes
  later.

## Module shape

- **`keys` (new component, portable, host-tested).** The key event
  type, the US layout, the legacy / MOK / kitty encoder, and the chord
  parser for `[keys]`. `vtkeys` moves into it.
- **`input`.** The BLE driver posts every edge with the action and the
  lock state, and keeps auto-repeat (which now marks its events as
  repeats). The queue item grows by 2 bytes.
- **`tsm`.** The kitty and MOK requests, the two answers, the stacks
  and the keypad mode. Read through `vterm` under the terminal lock.
- **`cyberdeck_app`.** The shortcut table and its actions (pure
  matcher, its own host suite), the release filter at the front door,
  and the held-key bookkeeping. `ui_key_t` stays the menus' view of a
  key.

## Testing

- **Host suites:** the encoder against the specification's examples
  and tables, for each flag and each MOK level; the stack rules (push,
  pop, overflow, empty, per screen, the resets); the chord parser; the
  shortcut matcher (taken press takes its repeat and release).
- **Simulator:** scenarios that send key edges and check the bytes the
  session sent, for each mode. The simulator's drive script gains key
  steps with modifiers and releases.
- **On the deck:** `kitten show-key -m kitty` on the remote shows
  exactly what arrives (kitty's `kitten` is a single static binary);
  `cat -v` for legacy. Then the usual set: bash, zsh, fish, Vim,
  Neovim, tmux, Helix, htop, mc, less.

## Stages

Each stage is one pull request and leaves the deck usable.

1. **Key events, legacy fixes, shortcuts.** The new event, the `keys`
   component, the US table, the release filter, the legacy fixes
   (Shift+Tab, Ctrl table, keypad, DECKPAM), and the shortcut table
   with its defaults and `[keys]`. The remote sees legacy bytes only,
   as today, but correct ones.
2. **MOK and kitty flags 1 and 4.** The requests, the stacks, the two
   answers, the resets, and the host-messages exception.
3. **kitty flags 2, 8 and 16.** Repeats, releases, lone modifiers, lock
   state, typed text, and the held-key releases on the way out.

## Built so far

Stage 1, 2026-12-03. Where it differs from the text above:

- **Lock in a session.** The lock page replaces the whole page stack,
  and a live session would be left without its screen. So Super+L in a
  session shows "disconnect first to lock" and does nothing else.
  Locking from a session needs the session to close cleanly first; that
  is a later change.
- **Where the matcher lives.** The chord parser, the match and the
  taken-key set are in `keys` and its host suite (`tests/keys`). The
  routing that uses them (`app_shortcut.c`) has no host suite of its
  own; the simulator scenarios `keys-*` cover it.
- **Shift+PgUp / Shift+PgDn** go to the remote while the scrollback is
  empty, as the table says, and also while the alternate screen is
  active: there the deck cannot page, so the key would do nothing.
- **The F12 wait** ends early only on another key's press or on touch.
  A release or a modifier edge leaves it running, because a keyboard
  often reports the previous key's release after the F12 press.
- **The BLE report diff** moved into `input/hid_report.c`, a pure
  function with its own host suite (`tests/input`).
- **Simulator steps:** `chord:` presses and releases a key, `down:` and
  `up:` send one edge, and `expect-sent:` checks the bytes the session
  sent.
- **Num Lock** starts off on each keyboard link, so the keypad moves
  the cursor until you press Num Lock.

Stage 2, 2026-12-03. The encoder follows the published texts, not any
terminal's source code. For kitty that is the protocol specification:
its flag sections, its modifier rules and its functional key table.
There is one departure, which the owner chose: modified Enter, Tab and
Backspace (below). For modifyOtherKeys (MOK), xterm's own texts
disagree; the owner chose the per-key US PC105 table on xterm's site,
which the xterm manual links for examples. "Where xterm's texts
disagree" below lists each conflict.

Where the build differs from the text above, or the text left a choice:

- **Flags the deck does not build** are dropped when a program pushes
  or sets them. Stage 2 stored 5 for `CSI > 31 u`; since stage 3 every
  flag is built, and only bits past 16 drop (`CSI > 63 u` stores 31).
  `CSI ? u` answers what was stored, so a program learns what it got.
- **Flag 4 alone** changes nothing: alternate keys only add to the
  `CSI u` form, which flag 1 turns on. Keys stay legacy.
- **MOK level 3** (xterm's "all keys") is stored as 2.
- **Modified Enter, Tab and Backspace** under flag 1 send `CSI 13;m u`,
  `CSI 9;m u` and `CSI 127;m u`, as kitty itself and its test vectors
  do. With no modifier they keep their bytes. This departs from the
  spec sentence that these keys "still generate the same bytes as in
  legacy mode". Its legacy table gives Shift+Enter and Ctrl+Enter as
  CR, so read literally, a program could not tell them from Enter.
- **Lock bits** (Caps 64, Num 128) are reported only on keys that do
  not type text. A letter with Caps Lock on still types its letter.
  Under flag 8 every key is an escape code, so every key carries them.
- **The keypad under flag 1:** with Num Lock on, a digit or operator
  with no modifier but Shift types it; any other modifier sends its
  kitty code (57399 and up). Keypad Enter always sends `CSI 57414 u`.
  With Num Lock off the keys send their navigation codes (57417 and
  up), and 5 sends `CSI E`.
- **MOK covers** the main block, Space, Enter, Tab, Backspace and Esc.
  The keypad, the arrows and the F-keys keep their legacy forms with
  modifiers. Shift+Tab stays `CSI Z` at both levels; Ctrl+Backspace
  stays 0x08.
- **Where the code lives:** `keys/keys_proto.c` builds the two forms,
  `tsm` keeps the stacks and answers the queries, and `vterm_key_report()`
  hands the session both values under the terminal lock.
- **Simulator:** a fake session now also keeps the terminal's replies,
  so `expect-sent:` checks the query answers (scenarios `keys-kitty`,
  `keys-kitty-alt`, `keys-mok`).

Stage 3, 2026-12-03: kitty flags 2 (event types), 8 (all keys as escape
codes) and 16 (associated text), from the specification text. Where it
differs from the text above, or the specification left a choice:

- **Text keys under flag 2, below flag 8** (owner's choice, kitty's
  behaviour). The press types the text; the repeat and release go as
  `CSI 97;1:2 u` and `CSI 97;1:3 u`, with no lock bits. This follows
  kitty and its test vectors. The specification's note says events "are
  not supported" for keys that type text.
- **Enter, Tab and Backspace send no releases below flag 8,** as the
  specification's note on flag 2 says, so `reset` still works. With no
  modifier their repeat keeps its byte.
- **Flag 2 without 1 or 8,** as kitty's vectors show it: the press keeps
  its legacy form (SS3 and Ctrl bytes included), and the repeat and
  release take the form flag 1 would give. Ctrl+A sends 0x01, then
  `CSI 97;5:3 u` on release.
- **Flag 16 without flag 8** changes nothing; the specification calls it
  undefined.
- **The text field** holds the character the key types: present only
  when the key types text, never on a release, never a control code.
  With no modifier the field before it stays empty: `CSI 97;;97 u`, the
  form of the specification's `CSI 0;;229 u` example.
- **Lone modifiers** (flag 8) carry their own bit including the edge:
  Left Shift sends `CSI 57441;2 u` on press and `CSI 57441;1:3 u` on
  release. Caps Lock and Num Lock send 57358 and 57360, their lock bit
  showing the state after the toggle.
- **Scroll Lock** types no text, so under flag 1 it now sends
  `CSI 57359 u`. Stage 2 sent nothing for it.
- **Releases and lone modifiers** reach the session only while it is in
  front, and do not snap the scrollback to live. Elsewhere the deck drops
  them, as before.
- **Held keys on the way out.** The session records the keys the remote
  saw pressed (`keys_down_t` in `keys`). When the session loses the
  front, the remote gets their releases: keys first, then modifiers,
  each modifier clearing its own bit. A release or repeat of a key the
  remote never saw pressed is dropped.
- **F12 twice** now passes the second press through the session like any
  key, so its release reaches the remote too.
- **Simulator steps:** `mod-down:N` and `mod-up:N` press and release
  modifier key N alone (HID bit order: 0 Left Ctrl, 1 Left Shift, 2 Left
  Alt, 3 Left GUI, 4-7 the right ones). Scenarios `keys-kitty-events`
  and `keys-kitty-all`.

## Decisions (2026-12-03)

The owner accepted each recommendation:

| Question | Answer |
|---|---|
| Which protocols? | Both: MOK levels 1 and 2, and kitty, in two stages (flags 1 and 4, then 2, 8 and 16). Releases are in the key event from stage 1. |
| Answer the queries? | Yes, `CSI ? u` and `CSI ? 4 m`, as exceptions to the no-answers rule. |
| What clears the modes? | A new session, RIS, DECSTR, "Reset terminal". Not the prompt. |
| Deck shortcuts? | A rebindable table in `settings.ini`; Super is the deck's modifier; F12 stays the menu; F12 twice sends F12. |
| A taken key? | The deck takes its repeat and release too; held keys get releases when the session loses the front. |
| Layouts? | US only, with room for a second table. |
| Fix Shift+Tab, the keypad, Ctrl+punctuation? | Yes, in stage 1. |
| Which programs to test? | The usual set, no particular one. |

### Where xterm's texts disagree

Three xterm texts describe MOK: the control-sequence list (`ctlseqs`),
the manual's `modifyOtherKeys` resource, and the "modified keys" FAQ
with its per-key tables. The deck takes the US PC105 table each time:

| Case | Manual | ctlseqs | Table (built) |
|---|---|---|---|
| Level 1, Alt+key | Alt never encodes | encodes | encodes |
| Level 1, Ctrl+Tab, Alt+Tab | Tab is an exception | Alt+Tab encodes | both encode |
| Level 2, Shift+Tab | - | `CSI 27;2;9~` | `CSI Z` (a US keyboard's Shift+Tab is a separate key symbol) |
| Esc | FAQ prose: outside the feature | - | Alt+Esc at level 1, any modifier at level 2 |

The table's Backspace code is 8 because the X setup behind it sends
^H. The deck's Backspace sends DEL, so its code is 127.

## References

- Comprehensive keyboard handling in terminals (kitty keyboard
  protocol), kitty documentation, `docs/keyboard-protocol.rst` in the
  kitty repository.
- XTerm Control Sequences (`ctlseqs`), entries XTMODKEYS
  (`CSI > Pp ; Pv m`) and XTQMODKEYS (`CSI ? Pp m`).
- XTerm manual, resources `modifyOtherKeys`, `modifyCursorKeys`,
  `modifyFunctionKeys`, `formatOtherKeys`.
- "XTerm - Other Modified Keys" (the FAQ), invisible-island.net, and
  its per-key table for the US PC105 layout.
