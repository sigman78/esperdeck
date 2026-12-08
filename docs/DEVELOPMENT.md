# Development

This document covers building, testing, and provisioning, for people
working on the firmware. [`ARCHITECTURE.md`](ARCHITECTURE.md) explains
how the code is structured.

Contents:

- [Dependencies — what's vendored, fetched, and why](#dependencies--whats-vendored-fetched-and-why)
- [Device build — `app-flash` for iteration, full `flash` wipes storage](#device-build--app-flash-for-iteration-full-flash-wipes-storage)
  - [Your profiles and keys in the flash image](#your-profiles-and-keys-in-the-flash-image)
- [Tests — host-compiled Unity suites](#tests--host-compiled-unity-suites)
- [Simulator — build, drive, matching crypto](#simulator--build-drive-matching-crypto)
- [Performance — see performance.md for the log](#performance--see-performancemd-for-the-log)
- [Licenses — MIT code, OFL font](#licenses--mit-code-ofl-font)

## Dependencies — what's vendored, fetched, and why

- **`libssh2`** — cloned (pinned SHA) and patched by CMake for both
  builds; see `components/libssh2_esp/` (vendored wrapper + `patches/`).
  The fork adds ed25519 keys (including passphrase-encrypted, bcrypt
  KDF — key derivation function) and curve25519 key exchange via
  Monocypher.

  **Why:** Mbed TLS has no ed25519 (TF-PSA-Crypto 1.0 declares the
  algorithm but ships no implementation). So the project vendors
  Monocypher for the ed25519 math inside libssh2's mbedTLS backend,
  instead of forking Mbed TLS. That backend is also ported to the PSA
  Crypto API so it builds on Mbed TLS 3.6 and 4.x (ESP-IDF 6). The fork
  lives at
  [sigman78/libssh2](https://github.com/sigman78/libssh2/tree/feature/mbedtls-psa),
  branch `feature/mbedtls-psa`; the header comment in
  `components/libssh2_esp/CMakeLists.txt` describes the as-built setup
  and [`idf6-migration.md`](idf6-migration.md) the port. Still open:
  offering the PSA series upstream.
- **`esp_littlefs`** (`joltwallet/littlefs`), **`esp_lcd_touch_gt911`**,
  **`qrcode`** — pulled by the ESP-IDF component manager (device build
  only).
- **SDL2 and Unity** — fetched by CPM.cmake, a CMake package manager
  (sim and tests).

## Device build — `app-flash` for iteration, full `flash` wipes storage

The build needs a stock ESP-IDF 6.0.1; nothing in the SDK is patched. Two
SDK components are vendored with local patches and override the SDK copies:
`components/esp_hid` and `components/esp_lcd`. Each pins the exact IDF
version and fails configure on another one (the ledger is
`CYBERDECK_PATCHES.md` in each directory).

`sdkconfig.defaults` pins the load-bearing settings (S3 target, 16 MB
flash, octal PSRAM (external RAM), NimBLE, custom partition table).
Local overrides and credentials go in the gitignored `sdkconfig`.

Two flash targets matter:

- **`idf.py app-flash`** — writes only the application. **Use this for
  iteration.**
- **`idf.py flash`** — also writes the storage partition image, wiping
  profiles, imported keys, and pinned host keys saved on the device. Use
  only to deliberately reprovision — and keep your own data in
  `sim_storage/` (below) so a reprovision restores it instead of erasing
  it.

The terminal font size is a menu setting (`settings.ini` `[font]`)
applied on reboot.
Which sizes are *linked into the build* — and which one is the boot
default — are Kconfig options (`CYBERDECK_FONT_RT_8X16` / `_10X20` /
`_12X24`, plus the `CYBERDECK_FONT_DEFAULT` choice; the bold face is
`CYBERDECK_FONT_BOLD`). The sim links all three and picks one per run
(`--font 8x16|10x20|12x24`, default 8x16); `-DFONT_SIZE=<size>` at
configure time pins a single-size build.

The `tools/check_iram.py` audit proves the render ISR keeps running
while the flash cache is disabled (`LCD_RGB_ISR_IRAM_SAFE`). If the
linker placed any ISR-path function or ISR-read table in flash, the
device would hit a Cache exception during a settings save. The audit
fails the build instead and names the offending symbol. When you add
ISR-path code, keep names within the script's patterns (`render_fx_*`,
`scan_band_*`, …) or extend the patterns.

For render/ISR timing work there is a boot-into-bench mode:
`CYBERDECK_BENCH_STRESS` (Kconfig, default off) skips the shell and
repaints a worst-case dense screen. It logs per-chunk
`DISPLAY_ISR_BENCH` cycle counters every 5 s — the numbers behind the
row-cache decisions in ARCHITECTURE.md were measured with it.

### Your profiles and keys in the flash image

The storage partition image is built from **`sim_storage/`** when the
directory exists (gitignored — it holds real credentials and never
reaches the repo). Otherwise the build falls back to the tracked
`sim_storage.example/` skeleton, with a CMake warning. To make a full
flash carry *your* provisioning:

```
cp -r sim_storage.example sim_storage      # once, then edit
sim_storage/
  profiles.ini       # connection profiles (host/user/auth per section)
  wifi.ini           # WiFi credentials
  settings.ini       # [fx]/[font]/[saver]/[touch] sections (optional)
  known_hosts.ini    # pinned host keys: fingerprint + key type (optional)
  keys/              # SSH private keys (PEM) + optional .pub companions,
                     # referenced from profiles.ini by file name
```

The simulator reads the same directory live, so sim and device provision
from one source. Note the seeding is one-way: profiles created or edited
*on the device* live only in its littlefs partition. Mirror them into
`sim_storage/` by hand if they must survive a full reflash (`app-flash`
never touches them).

## Tests — host-compiled Unity suites

Host-compiled Unity suites (no ESP-IDF required) live under
`tests/`:

- **`tsm`** — the VT parser (`vtparse`) and terminal model (`termstate`),
  including scroll-ring, batched-print, and UTF-8/CSI (control-sequence)
  feed-boundary edges
- **`font`** — golden per-codepoint CRCs prove the compressed glyph
  tables still decode pixel-exact after any regeneration
- **`keystore`** — the PIN-unlock wrapped key store
  (create/unlock/backoff)
- **`input`** — the BLE keyboard's report diff (`hid_report.c`): edge
  order, modifier edges, ErrorRollOver, report lengths, the deck-owned
  Caps Lock and Num Lock
- **`keys`** — a key event to terminal bytes: the US layout, the Ctrl
  table, Enter/Tab/Backspace rules, the keypad with Num Lock and
  DECKPAM (keypad application mode), shortcut chords and taken keys;
  plus `vtkeys`, the special-key encoder (cursor modes, xterm modifiers)
- **`vthost`** — the store for host messages: the window title and the
  pending notification ring (cuts between characters, burst overflow,
  session clear)
- **`pstatus`** — the program status store: the OSC (Operating System
  Command) 7501 grammar and
  base64 text, refusals, record ids and subtree clears, OSC 9;4 mapping,
  lifetimes, the generation counter, hold times, tree order and the
  drop of one record
- **`island`** — when and where the status island shows: modes, the
  toast, dismissal until the record changes, the width cap and easing,
  and the cursor dodge with its 2 s return
- **`pbar`** — what the progress bar shows for a status record: tone,
  fill, the moving comet, the head's heat and the glint; and the prefix
  the status page shows
- **`bar`** — the progress bar's motion and shading in the render ISR:
  the eased sweep, the springs that never pass the target, the hand-off
  from a sweep to a percent, the trail and the glint
- **`notif`** — the shell's policy for notifications from the remote
  (text cleanup, repeat merging, rate limits, history ring, card state)
- **`esp_hid`** — the HID report-map parser (descriptor bytes straight
  from the BLE peer: truncated, oversized and malformed input)
- **`ssh_txbuf`** — the SSH TX FIFO (append, partial consume, EAGAIN keeps
  the head bytes, overflow)
- **`ssh_hostkey`** — the host-key method order behind the pin
  (certificates dropped, the pinned key type first) and the key-type
  parse of a host-key blob
- **`mosh`** — `test_mosh`: the transport codecs. AES-128-OCB (Offset
  Codebook mode) against the RFC 7253 vectors and OpenSSL, zlib against
  Python, protobuf against Google's runtime, fragments in any order, and
  one recorded real mosh session. `gen_vectors.py` and `capture/`
  rebuild the fixtures. `test_ssp`: the SSP (State Synchronization
  Protocol) client. It replays the recorded session, then runs a fake
  server over a lossy, reordering, duplicating link. The screen must
  match the host's, and every key must arrive. A bell rings once per
  state, even when a later diff repeats it. `test_start`: the
  start-up command line and the scan of its output (`MOSH CONNECT`, a
  missing server, the locale error, a malformed line, a noisy login
  script). On Windows the suite also builds two tools for a real
  server: `mosh_live` and `conf_cmp` (see "mosh against a real server"
  below)
- **`ui`** — the UI kit's layout and interaction logic at every grid
  (rect cuts, grids, fit-one-screen capacity, hit test, focus walk, tap
  and press)

Each suite builds the same way:

```bash
cd tests/tsm && cmake -B build && cmake --build build --config Debug
ctest --test-dir build -C Debug
```

TSM also has native MSVC/libFuzzer targets with AddressSanitizer, a generated
VT corpus, and chunk-boundary equivalence checks. See
[`tests/tsm/fuzz/README.md`](../tests/tsm/fuzz/README.md) for build, run, replay,
and crash-minimization commands. Enable them with `-DTSM_BUILD_FUZZERS=ON` in
a separate host build directory; firmware builds are unaffected.

mosh has five more, one for each parser that reads network or server
bytes, seeded from a recorded session. See
[`tests/mosh/fuzz/README.md`](../tests/mosh/fuzz/README.md). Enable them
with `-DMOSH_BUILD_FUZZERS=ON` in a separate build of `tests/mosh`.

### Host SDK adapter tests

Run in a Windows C compiler environment:

```powershell
cmake -S tests/idfsim -B build-sim/idfsim-tests -G Ninja
cmake --build build-sim/idfsim-tests
ctest --test-dir build-sim/idfsim-tests --output-on-failure
```

The suite checks task argument delivery, return/self-deletion, detached handle
cleanup, and fatal error checks in a child process. It also checks
`esp_timer_get_time()` and the UDP calls (`sendto`, `recvfrom`, `select`) on
loopback. It does not model FreeRTOS scheduling.

### mosh against a real server

`tests/mosh/capture/` holds the scripts. They run mosh-server from the
unpacked packages that `capture.sh` fetches, in a Linux environment the
Windows build can reach over UDP.

- `live.sh [PORT]` starts a server running `sh -i` and prints its
  `MOSH CONNECT` line.
- `lossy_relay.py` sits between the two and drops, delays and reorders
  datagrams, with a seed. `--log FILE` records every datagram, and
  `dg_dump KEY FILE` prints the host bytes of each server diff in it.
- `mosh_live IP PORT KEY [--cols N --rows N] [--keys TEXT] [--at MS]
  [--seconds N] [--bye] [--snap FILE]` runs `mosh_net` on the host. It
  types TEXT (`\r` is Enter, `\e` is Escape), then prints the screen
  and the counters.
- `conformance/run.sh PORT [CMD]` runs CMD (default `cases.sh`, the
  "tsm conformance" cases of [`mosh.md`](mosh.md)) in a tmux pane under
  mosh-server. `scroll.sh` and `lscolor.sh` are two more CMDs. `pane.sh`
  prints the pane. `conf_cmp SNAP PANE COLS ROWS` compares it cell by
  cell with the screen `mosh_live --snap` saved.
- `sshd.sh CLIENT_KEY_OUT` starts an unprivileged sshd on port 2222
  with key sign-in, and fake start-up commands for the error cases. It
  writes the client key and prints the host key fingerprint.
  `tests/mosh/e2e.py IP CLIENT_KEY HOST_FP [--remote PREFIX]` then runs
  the whole path in the headless sim: sign-in, the start-up command,
  UDP, Reset, both ways to end, a cancel, and each start-up error.
  With `--remote`, a command prefix that runs a shell on the server
  side, it also checks that no `mosh-server` is left behind.

## Comment lint — `unwaffle` gates new comments

Comment policy (short version: comments say WHY, docs carry the essays) is
enforced by [unwaffle](https://github.com/sigman78/unwaffle), run from PyPI
via `uvx` pinned to a known-good version — nothing is vendored. `tools/check_comments.py` owns the
scope: first-party sources only (vendored `esp_hid`, `esp_lcd`, `monocypher`,
`libssh2_esp`, dead `terminal`, and all build trees are excluded). Rule
tuning lives in `unwaffle.toml`; everything runs at tool defaults, including
the STE (Simplified Technical English) wording rules at advisory (info) tier.

```bash
python tools/check_comments.py            # gate: judge comments added vs origin/master
python tools/check_comments.py --check    # full scan of the backlog (advisory)
```

Gate mode is the check that matters: it judges only comments the branch
added, so the pre-existing backlog never blocks work. Exit 0 = clean,
1 = findings (printed in agent format with per-item fix actions).

A Claude Code hook (`.claude/settings.json`, PostToolUse on Edit|Write)
runs the same gate on every file the agent edits, against `git:HEAD`, and
feeds findings straight back — noisy comments get corrected in-session
instead of surviving to review.

## Simulator — build, drive, matching crypto

```bash
cmake --preset sim-windows
cmake --build build-sim
./build-sim/sim/cyberdeck_sim.exe [host [port [user [password]]]]
```

- **Optional argv** becomes the `(default)` profile when storage is
  empty.
- **`--storage-dir PATH`** selects host storage before the UI or keystore
  provisioning commands start. Relative paths use the launch directory.
  The directory and its `keys/` child are created if needed; the parent must
  already exist. Invalid paths fail instead of falling back to other storage.
  The root supports up to 767 bytes, subject to host OS path limits.
  Without the option, the existing `sim_storage/` discovery remains available.
- **`--font 8x16|10x20|12x24`** selects the character grid for the run
  (100x30, 80x24 or 66x20).
- **Mouse emulates touch** faithfully (tap, drag, long-press =
  right-click).
- **`--drive "tap:x,y|key:enter|expect:home|expect-text:HOME|wait:800|..."`**
  scripts input and screen/overlay assertions for demos and tests. Touch
  steps are `tap`, `hold` (long press), `press` and `release`.
  `drag:X,Y,X1,Y1` presses at X,Y, moves to X1,Y1 and lifts, through the
  same gesture logic as the mouse: the right-edge scroll and the
  top-edge swipe.
  `expect-no-text:TEXT` fails while the overlay shows TEXT.
  `expect-stack:a,b` checks the whole nav stack, bottom first, by screen name.
  `expect-cursor:on|off` checks whether the terminal cursor would draw.
  `feed:TEXT` hands TEXT to the terminal as if the remote had sent it
  (`\e` is ESC, `\a` is BEL, `\xHH` is one byte); `expect-title:TEXT`
  checks the window title the remote set, and no TEXT means none.
  `expect-term:TEXT` checks that a terminal row holds TEXT, and
  `expect-no-term:TEXT` that none does.
  `expect-notes:K,U,M` checks the notification history: entries kept,
  entries unread, and notifications missed in a burst.
  `expect-status:S,P,M` checks the most urgent program status record:
  its state (`working`, or `blocked/auth` when blocked carries a kind),
  its percent (`-1` for none) and how many more records exist; `none`
  means no record.
  `expect-bar:off|TONE,PERMILLE|TONE,moving` checks the progress bar the
  shell last set (`run`, `pause`, `wait`, `fail`, `done`).
  `expect-island:off|SLOT,WIDTH,wide|compact` checks the status island's
  target (`centre`, `right`, `left`; width in cells; unfolded or
  compact).
  `expect-peek:off|ROWS` checks the tree peek under it (its target
  rows).
  `session:up` opens a session to the first host with no transport, so
  a script reaches the session screen without a server; `session:drop`
  drops it. A step holds 63 characters at most. `FIXTURE_FILES` in
  `tools/sim_regress.py` seeds a scenario's storage, and `FIXTURE_WROTE`
  names a line the run must leave in `settings.ini`.
  `wifi:up`, `wifi:down` and `wifi:fail` set the mocked Wi-Fi link
  (connected, lost, failed). `settle` waits until no chip announcement
  is live or waiting. The boot announcement runs for about 5 s after
  HOME appears.
  `saver:NAME` puts a screensaver up at once (`rain`, `fire`, `life`,
  `sparks`, `snow`), ticked or not, with no idle wait. `expect-saver:NAME` checks which one is
  up. `clock:off` makes the deck a deck with no time yet, and `clock:on`
  gives the time back.
- **`--headless`** runs a `--drive` script with no window and on a
  virtual clock. Each loop pass counts as 16 ms of deck time and takes
  no wall time, so a `wait:` costs nothing and a run takes about a
  second. The run ends with the script. Work on another thread (an SSH
  connect) still needs real time: the `sleep:N` step waits N real
  milliseconds.
- **`--no-fx`** turns the display effects off, so a `shot:` shows the
  layout and not a wipe or a static burst in mid-flight.
- **`--mosh IP PORT KEY [--type TEXT] [--at MS] [--seconds N] [--bye]
  [--dump] [--shot FILE.bmp]`** skips the shell and shows a bare terminal
  on a mosh session started by hand. IP, PORT and KEY come from a
  `MOSH CONNECT` line. The keyboard types into the session, and closing
  the window shuts it down. `--type` sends TEXT at `--at` ms (`\r` is
  Enter, `\e` is Escape). `--seconds` ends the run, after our shutdown
  with `--bye`. `--dump` prints the last screen as text; `--shot` saves
  the display as drawn. With `--headless`, `--seconds` is required.
- **`--fake-ble`** registers a canned BLE keyboard service: two keyboards
  show up 3 s after the pairing scan starts. Without it the sim has no
  keyboard service and the pairing page is out of reach.
- **Alt+Enter** toggles window scale; **F12** opens the in-session menu.
- **MSVC toolchain.** On Windows the sim links against MSVC. Build from
  an environment where `cl` is available (a VS developer prompt, for
  example) if the default clang cannot find the Windows SDK headers.

**Crypto.** The sim's `libssh2` uses the same mbedTLS backend as the
device (Mbed TLS 4.0.0 via CPM, the fork's PSA port, the same Monocypher
ed25519). Key exchange, host-key algorithms, cipher list and known-hosts
pins therefore match between sim and device — a fingerprint accepted in
the sim is valid on the deck. What the deck needs from crypto and where
each piece comes from: [`crypto-stack.md`](crypto-stack.md).

### UI lab — kit screens without the shell

`cyberdeck_uilab` builds with the simulator. It draws example screens
through the real display path using only the `ui`, `display` and `font`
components. Design record: [`ui-kit.md`](ui-kit.md).

```bash
./build-sim/sim/cyberdeck_uilab.exe --font 12x24               # live window
./build-sim/sim/cyberdeck_uilab.exe --font 12x24 --out shots   # one BMP per screen
```

- **Live:** the mouse is the finger, right-click is a long press, arrows
  and Enter drive focus, Tab steps through the screens.
- **`--out DIR`** renders each screen in a fixed pose with animated
  effects off. Two runs give the same image. The directory must exist.
- **`--screen NAME`** limits the run to one screen.

### Simulator storage isolation tests

`tools/sim_regress.py` copies `sim_storage.example/` into a separate temporary
directory for each scenario. Test edits never use your normal simulator data.
Run from the repository root after building the simulator:

```powershell
python tests/sim/test_storage_dir.py --binary build-sim/sim/cyberdeck_sim.exe
python tools/sim_regress.py build-sim/sim/cyberdeck_sim.exe
```

The scenarios run headless and side by side. `-k PATTERN` keeps the
scenarios whose name matches, `-j N` sets how many run at once, and
`--window` shows each run in a window at real speed.

### Screenshots of shell screens

`tools/sim_shots.py` runs one `--drive` script per font, headless and
with the effects off. Each `shot:NAME` step writes `NAME-<font>.png`.
A shot takes no time, so `wait:16|shot:a|wait:16|shot:b` captures
consecutive frames of a motion.
A "layout faults" log line fails the run.

```powershell
python tools/sim_shots.py --out shots --hosts 8 "key:esc|wait:300|expect:home|shot:home"
```

`--hosts N` stores N example hosts first, `--font` limits the fonts and
`--fx` keeps the effects. A `settle` step runs before every picture, so
the bar is compact. `--live` drops it, to shoot a chip while it
announces (`wifi:down|wait:300|shot:lost`).

## Performance — see performance.md for the log

The terminal pipeline (parser, scroll, render ISR) has been profiled on
hardware and tuned in three passes; [`performance.md`](performance.md)
has the plan, the measurements, and the remaining backlog. The firmware
ships with cheap always-on counters: during an SSH session a
`vterm_bench` / `render_bench` line is logged every 30 s
(parse-vs-state split, scroll volume, render-ISR duty).

The multi-day btop soak and the picture-freeze hunt it caught are
recorded in [`btop-freeze-investigation.md`](btop-freeze-investigation.md).

## Licenses — MIT code, OFL font

First-party Cyberdeck code is **MIT** — see [`LICENSE`](../LICENSE).
Bundled and third-party components keep their own (permissive,
MIT-compatible) licenses; preserve their notices when redistributing:

| Component | License |
|-----------|---------|
| Terminus bitmap font (`components/font/`) | **SIL OFL 1.1** — [`components/font/LICENSE`](../components/font/LICENSE) |
| `libssh2` (CMake-fetched) + vendored `libssh2_esp` wrapper | BSD-3-Clause |
| `littlefs` (`joltwallet/littlefs` managed component) | MIT / BSD-3-Clause |
| `esp_lcd_touch_gt911`, `esp_lcd_touch`, `qrcode` (managed components) | Apache-2.0 |
| ESP-IDF + mbedTLS | Apache-2.0 |
| Unity (tests) | MIT |

The MIT license covers only the first-party code; the embedded font in
particular is OFL 1.1, not MIT.
