# Architecture

This document explains how the firmware is built, for people changing the
code. The [`README`](../README.md) is the overview.
[`USER_GUIDE.md`](USER_GUIDE.md) explains how to use the device.

Cyberdeck is one C codebase that builds two ways:

- **Device** — ESP-IDF firmware for the Waveshare ESP32-S3-Touch-LCD-7.
- **Simulator** — a native Windows/SDL2 program, used for fast UI work.

Everything above the hardware seam is shared code. The two builds differ
only in a few platform backends: LCD vs SDL, LittleFS vs host filesystem,
NimBLE vs SDL keyboard, ESP WiFi vs a stub.

Contents:

- [Two targets, one codebase](#two-targets-one-codebase)
- [Repository layout — where everything lives](#repository-layout--where-everything-lives)
- [The render pipeline — no framebuffer](#the-render-pipeline--no-framebuffer)
  - [Glyph tables & the row cache — compressed tables, decode once per row](#glyph-tables--the-row-cache--compressed-tables-decode-once-per-row)
- [Runtime data flow — two one-way pipes](#runtime-data-flow--two-one-way-pipes)
  - [Threading model (device) — render on core 1, network on core 0](#threading-model-device--render-on-core-1-network-on-core-0)
  - [Terminal locking — two tasks, one mutex](#terminal-locking--two-tasks-one-mutex)
- [The shell (`cyberdeck_app`) — a platform-neutral state machine](#the-shell-cyberdeck_app--a-platform-neutral-state-machine)
- [Component boundaries — what each edge actually carries](#component-boundaries--what-each-edge-actually-carries)
- [Memory model — placement is load-bearing](#memory-model--placement-is-load-bearing)
- [Storage & configuration — settings are data, not firmware](#storage--configuration--settings-are-data-not-firmware)
- [Security — host keys on the wire, credentials at rest](#security--host-keys-on-the-wire-credentials-at-rest)

---

## Two targets, one codebase

The `BUILD_SIMULATOR` define selects the platform backends at build time.
A component that needs a backend keeps its shared logic in one file. The
platform half lives in a `*_sim.c` / `*_dev.c` sibling:

| Component | Shared | Device backend | Sim backend |
|-----------|--------|----------------|-------------|
| `display` | `display_render.c` + `render_*.c` (glyph→pixel core) | `lcd_driver.c` (RGB DMA ISR) | `display_sdl.c` (SDL texture) |
| `storage` | `storage.c` (INI parse, key blobs) + `keystore.c` (PIN-unlocked key vault, both builds) | `storage_dev.c` (LittleFS) | `storage_sim.c` (host FS) |
| `wifi`    | — | `wifi_manager.c` + `wifi_provision.c` + `ssh_import.c` | `wifi_manager_sim.c` + `wifi_provision_sim.c` + `ssh_import_sim.c` |
| `input`   | `input_hal.c` (event queue) | `ble_keyboard.c`, `touch_input.c`, `input_uart.c` | SDL keyboard/mouse in `sim/main.c` |

Platform code is assembled in exactly two places, the composition roots:

- **`main/main.c`** — device. It brings up NVS (non-volatile storage),
  netif, display, WiFi, input, and SSH. It then hands control to the
  shell on a dedicated task.
- **`sim/main.c`** — host. It initializes SDL, translates keys and mouse
  events, and runs the same shell.

Both roots are thin. Everything the user experiences lives in the
**`cyberdeck_app`** shell. The shell includes no FreeRTOS or SDL headers.
It receives timestamps and input events from the root, and calls back into
the components.

---

## Repository layout — where everything lives

```
main/               device composition root (main.c, splash, Kconfig)
sim/                 host composition root (SDL event loop)
components/
  board/             header-only panel constants (DISPLAY_WIDTH/HEIGHT)
  cyberdeck_app/     THE SHELL — boot→picker→session FSM (finite-state
                     machine), one module per screen
                     (app_home/menu/connect/unlock/saver/...)
  ui/                the UI kit — overlay TUI (text UI) primitives, the
                     baked style table, touch-first parts; display + font
                     only, so host tools and tests link it without the shell
  display/ + font/   bounce-buffer render core, CRT effects (display_fx),
                     Terminus font in 8x16 / 10x20 / 12x24 with a bold face;
                     glyph tables are compressed (crop + PackBits row-RLE +
                     row palette, bold synthesized with stored exceptions —
                     see terminus_font.h) and decoded per character row into
                     the render column cache
  tsm/               VT100/220/xterm parser + terminal state (cells, SGR)
  vterm/             bridge: tsm grid → display cell buffer
  pstatus/           program status store (OSC, Operating System Command,
                     7501 and 9;4): records,
                     lifetimes, urgency; fed by vterm, no OS headers
  keys/              a key event to terminal bytes (legacy xterm encoding),
                     the US layout, shortcut chords; no OS headers
  ssh/               libssh2 client (connect, host-key check, PTY, read task,
                     exec of one command); ssh_session = the session the app
                     sees, over SSH or mosh
  mosh/              mosh client: AES-OCB (Offset Codebook mode) on the
                     PSA (Platform Security Architecture) crypto API, zlib,
                     protobuf, datagrams and fragments, SSP (State
                     Synchronization Protocol) states, the UDP task,
                     the start-up command and its MOSH CONNECT scan
                     (docs/mosh.md)
  wifi/              profile-driven STA (client) + SoftAP (own hotspot) provisioning
  storage/           INI profiles, known-hosts, BLE registry, key blobs,
                     PIN-unlocked keystore (see storage_auth.md)
  input/             BLE HID keyboard, GT911 touch, USB-serial, phone-presence
  esp_hid/           vendored IDF v6.0.1 BLE HID host with local patches
                     (CYBERDECK_PATCHES.md in that directory is the ledger)
  esp_lcd/           vendored IDF v6.0.1 LCD driver; one patch aligns the
                     RGB bounce buffers for the SIMD renderer (same ledger name)
  libssh2_esp/       vendored wrapper; libssh2 cloned+patched by CMake at
                     configure time (mbedTLS backend on device and in the sim)
  monocypher/        vendored Monocypher 4.0.2 — keystore crypto +
                     libssh2's ed25519 (one copy image-wide)
idfsim/              host-compilable ESP-IDF stubs (esp_err, heap_caps, ...)
tests/               host suites: tsm, font, input, keys, keystore, storage_kv,
                     theme, esp_hid (report-map parser), idfsim
                     (compat-layer contract), render_simd (scan/dispatch),
                     ssh_txbuf (SSH TX FIFO), mosh (transport codecs, SSP,
                     start-up scan; e2e.py drives the sim through SSH);
                     tests/sim is a Python check of the sim storage dir
cmake/               cyberdeck_component_register() — IDF/sim dual registration
docs/                this and the other guides — see the doc index in README
```

---

## The render pipeline — no framebuffer

There is no pixel framebuffer anywhere. An 800×480 RGB565 buffer would
cost ~750 KB, and the ESP32-S3 does not have that to spare. Instead the
display is a grid of **8-byte cells**, rasterized to pixels on demand. The
grid is 100×30, 80×24 or 66×20 cells, depending on the selected font size
(Terminus 8×16 / 10×20 / 12×24). The selected font is copied from flash to
DRAM at boot.

The diagram shows the two cell buffers feeding one shared render core,
and the core serving each build's scan-out path:

```
         cell buffer (cols×rows × 8 B)       overlay buffer (shell chrome)
                  │                                    │
                  ▼                                    ▼
        ┌──────────────────────── display_render_chunk() ───────────────────┐
        │ one shared glyph→pixel core, IRAM-resident, per bounce-buffer band │
        └───────────────────────────────────────────────────────────────────┘
                  │                                    │
        device:   ▼   RGB LCD DMA bounce-buffer        sim: ▼  full SDL frame
        the ISR asks for the next band (one char       display_render_frame()
        row, or half of one for tall fonts);           fills an SDL texture.
        the core fills it and DMA scans it out.
```

`display_render_chunk()` is the single implementation of "turn cells into
pixels for one horizontal band." On the device it runs inside the LCD
peripheral's DMA (direct memory access) interrupt — the render ISR
(interrupt service routine). Every band is therefore composed live at the
panel's 39 Hz. Because the simulator calls the same function, sim and
hardware render *identical* output by construction.

The render core is four single-concern modules; `render_internal.h` is the
map:

- **`display_render.c`** — pipeline skeleton and public API.
- **`render_cache.c`** — the per-row column cache.
- **`render_scan.c`** — the hot per-size scan loop. One plain-C body in
  `render_scan.inc` is instantiated per font width, the C analog of a size
  template.
- **`render_fx_pass.c`** — effect application.

Optional CRT effects (`display_fx`: scanlines, glow, wobble, static,
transitions) hook into the same band loop and fit inside the ISR's cycle
budget. The renderer reads a per-frame **snapshot** of the effect config,
so a toggle always lands on a frame boundary. There is no mid-frame seam
and no torn read.

**Cell layout** (`display.h` / `tsm.h`) is 8 bytes, binary-compatible
between `tsm` and the display:

```
offset 0  cp       uint16  BMP (Basic Multilingual Plane) codepoint
offset 2  fg       uint16  foreground RGB565 (pre-converted at SGR parse time)
offset 4  bg       uint16  background RGB565
offset 6  attrs    uint8   BOLD | UNDERLINE | INVERSE | BLINK | DIM | ...
offset 7  attrs2   uint8   OVERLINE | PROTECTED | WIDE | WIDE_RIGHT
```

A wide character (CJK, most emoji) takes a `WIDE` cell and the
`WIDE_RIGHT` cell after it. `vterm` draws the font's glyph in the left
cell when the font has one, and otherwise a box across both cells. Code points above U+FFFF are
stored as U+FFFD after their width is taken. See
[`wide-chars.md`](wide-chars.md).

`vterm` copies **dirty row-spans** from `tsm`'s grid into the
internal-DRAM bridge buffer that the ISR reads. The grid lives in PSRAM —
the external RAM pool — and its rows sit in a scroll **ring**, so
consecutive logical rows are not contiguous; `tsm_row()` resolves them.
The copy doubles as the frame snapshot: withholding it is how DEC `?2026`
synchronized output presents atomically.

**Overlay layer.** The shell draws all of its own chrome — profile picker,
menus, modals, status header — into a second **overlay** buffer,
composited on top of the terminal cells (`display_set_overlay_buffer`). A
transparent cell lets the terminal show through. A per-frame scrim flag,
published with the buffer, dims the live session behind a modal. Overlay
cells carry a palette
index into an app-registered style table, not colors or style bits — the
rationale and vocabulary live in [`overlay-style.md`](overlay-style.md).
The kit's layout, interaction model and widgets are recorded in
[`ui-kit.md`](ui-kit.md).
Because chrome lives in the overlay, it never corrupts the `vterm` cell
buffer: a full-screen remote app (vim, htop) stays intact behind a menu.

**Terminal cursor.** Two parties touch the cursor. The session task
reports its position, width (two cells on a wide character) and shape
on every flush (`display_set_cursor`), even while a menu covers the
session. The shell owns a separate gate
(`display_cursor_gate`). Each screen declares a cursor policy:
`NAV_CURSOR_HIDE` (the default), `NAV_CURSOR_SHOW` (SESSION) or
`NAV_CURSOR_UNDER` (the menu). The nav layer walks the stack down from
the top until a screen shows or hides, on every screen change and every
frame. So the F12 menu over a session shows the live cursor through its
scrim, blinking at its own rate, and the same menu over HOME hides it.
The terminal cannot reopen the gate. An earlier scheme parked
the cursor off-screen from each modal's render. The session task
re-armed it on the next flush, and the block blinked under the
in-session menu. Under an open gate, an opaque overlay cell (a toast)
still hides the cursor, as it hides the text
(`render_cache_overlay_covers`).

### Glyph tables & the row cache — compressed tables, decode once per row

The Terminus glyph tables are **compressed** ("format v2"). Rows are
cropped, identical glyphs are stored once, rows are run-length coded, and
10×20 and 12×24 add a shared row palette. Braille is drawn by a rule, and
a compact index maps each code point to its record. Bold is mostly
computed by smearing the regular glyph one pixel, left or right per
glyph; only 80 / 49 / 30 glyphs are stored. The result is 12,090 /
14,203 / 15,646 B per size, against 31,160 / 76,864 / 92,088 B flat. At boot the selected size is copied into
internal DRAM. The tables are generated `.c` files, committed. The
format, the generator, the tests and a worked example are in
[font-format.md](font-format.md).

The records are variable-length, so the ISR cannot point at a glyph — it
must **decode**. `font_decode_glyph()` expands a record into plain rows.
It lives in IRAM (always-mapped instruction RAM) and is compiled `-O2`
against the project's `-Os`; that alone halves decode time.

The band loop never decodes per pixel. `build_row_cache()` decodes each
column's glyph **once per character row** into a flat DRAM cache. The
cache is rebuilt synchronously on a row's first band and reused by the
second (tall fonts render two bands per row).

Above the row cache sits a **decoded-glyph cache** (`font_renderer.c`):
256 entries, 2-way set-associative, keyed on `(bold, codepoint)`, filled
lazily. It sits in internal DRAM because the ISR reads it while the flash
cache is disabled. The sizing math:

- **Why 256 entries:** a realistic TUI screen — ASCII plus box drawing,
  blocks and accents — uses roughly 130–190 distinct glyphs including
  bold. 256 entries leave headroom. Caching all ~1470 Terminus glyphs
  would cost 70 KB at 12x24.
- **Why 2-way, not direct-mapped:** with ~150 live items in 256
  direct-mapped slots, the birthday bound predicts ~44% of them would
  share a slot. Two ways drop the overflow probability (3+ items in one
  set) to ~12% of sets. 4-way would add tag compares to every hit, to
  improve a miss cost already under 1% of the band.
- **Why round-robin replacement, advanced only when a line is filled:**
  true LRU (least-recently-used) would need a recency store on every hit —
  3000 ISR-context stores per frame — to improve that same under-1% case.
- **Overflow is graceful**, not cliff-edged. A set that overflows costs
  one decode for the loser, not a cascade, amortized over 3000 cells.

Measured effect and the `t:mixNNN` sizing sweep:
[`performance.md`](performance.md) § "Glyph cache — decode removed".

**Decision — measured, not assumed.** Setup: dense 100%-painted stress
screen, `CONFIG_DISPLAY_ISR_BENCH`; numbers are the worst chunk in µs vs
the chunk period:

| row-cache strategy       | 10x20 (534 µs)   | 12x24 (640 µs)   |
|--------------------------|------------------|------------------|
| double-banked look-ahead | 311 (58%)        | 341 (53%)        |
| sync rebuild (current)   | 389 (73%)        | 408 (64%)        |
| no reuse, rebuild per band | 395 + 24% avg  | 409 + 19% avg    |

The double-banked look-ahead split the next row's rebuild across the
current row's two bands. It was written when the `-Os` decoder overran the
10x20 period (607 µs worst). With the `-O2` decoder the synchronous
rebuild fits with ≥27% headroom, so the banking's ~60 lines of ISR state
machine and ~4.4 KB of DRAM were retired. Dropping the cache entirely
costs 19–24% *average* ISR time for zero simplification, so the per-row
cache stays.

To re-run the numbers after render or decoder work: enable
`CYBERDECK_BENCH_STRESS` (+ `DISPLAY_ISR_BENCH`), flash, and read the
5-second `bench_stress` log lines.
[`bench-methodology.md`](bench-methodology.md) is the full recipe, and
lists the caveats that invalidate a comparison.

Two follow-up smoothing ideas were measured on branch
`research/prebuild-task`:

- **Splitting the rebuild within a row** (band 1 decodes only the rows it
  scans, band 2 completes) is a measured dead end. Terminus glyph content
  is top-heavy and the per-glyph fixed costs don't split, so band 1's
  floor is 382/399 µs — at most 3% below the spike. The row-limit branch
  alone also slowed the `-O2` decode loop ~20%.
- **A lock-step prebuild task** removes the burst from the ISR entirely.
  A core-1 task, priority above `main_task`, builds the next row's whole
  cache into a spare bank on an ISR doorbell. The ISR flips banks, or
  falls back to a sync rebuild. Measured worst chunks: 399/241/272 µs at
  8x16/10x20/12x24 (47/45/43% of period), average equals max within 2%,
  zero fallbacks in steady state, −23% average ISR CPU. Cost: ~4.3 KB DRAM
  plus the task handshake. It is kept unmerged at the tip of that branch.
  It strictly dominates the retired banking — if ISR headroom is ever
  needed, land *that*; don't resurrect the look-ahead.

---

## Runtime data flow — two one-way pipes

The terminal is a one-way pipe from the remote, plus a one-way pipe from
the keyboard. On the device the two pipes run on separate cores. The
diagram traces both pipes; the bullets below it restate each one in words.

```
  remote host ──► libssh2 ──► ssh_read_task ──► sink: vterm_feed ──► tsm parse
   (SSH/PTY)                    (core 0)              │            │
                                                      │      cells + dirty rows
                                                      │            │ vterm_flush
                                                      │            ▼
                                              terminal replies   LCD DMA ISR (IRAM,
                                              (DA/DSR/CPR) ──┐    core 1) renders
                                                             │    bands
  BLE / touch / UART ──► input_hal queue ──► main_task ──► cyberdeck_app_tick
                                              (core 1)     + _handle_input
                                                             │
                                        in SESSION: key bytes ▼
                                                     ssh_session_send ──► remote
```

- **Remote → screen.** `ssh_read_task` drains the libssh2 channel until
  EAGAIN, budgeted per wake. It hands raw bytes to the registered byte
  sink (`ssh_sink_t`); `ssh_session.c` wires that sink to `vterm_feed()`,
  which drives `tsm`. `tsm` updates cells and tracks per-row dirty spans.
  One sink flush per batch copies dirty rows to the display cell buffer;
  the copy is withheld while DEC `?2026` synchronized output is active, to
  avoid tearing — for at most 500 ms: a hold whose end never arrives is
  force-closed and logged (`vterm: ?2026 hold open`), because otherwise one
  lost ESU freezes the picture for the rest of the session. The ISR renders
  whatever is currently in the cell buffer.
  The pipeline is instrumented: in-session `vterm_bench`/`render_bench`
  log lines appear every 30 s ([`performance.md`](performance.md) has the
  tuning history).
- **Terminal replies.** When `tsm` must answer the host (Device
  Attributes, cursor-position report), it calls a response callback.
  `ssh_session` registers one that targets `ssh_client_queue_reply()`,
  which *buffers* the reply instead of writing mid-parse. The reason:
  the sink parse runs inside `ssh_read_task`, which is inside libssh2,
  so a direct write would re-enter the library.
- **Under mosh** the server keeps the terminal. The `mosh` task applies
  each server state to its own `tsm` and hands vterm a snapshot through
  `vterm_load()`. The response callback is off: the server answers
  queries itself. Bell and title come through `vterm_host_bell()` and
  `vterm_host_msg()`. The app sees one session either way: it calls
  `ssh_session_*` for keys, redraw, end and state, never a transport.
- **Host messages.** The remote can also name the session (the window
  title) and raise a notification. `tsm` reports both through a message
  callback, which runs inside the parse on `ssh_read_task`. `vterm` only
  stores them: the title, and a ring of four pending notifications. The
  shell polls from `main_task` — one lock-free counter read per tick,
  then a copy under the terminal lock when the counter moved. No shell
  state is touched from the SSH task. A new session clears both
  (`vterm_session_begin()`); "Reset terminal" keeps them. The accepted
  sequences and the reasons are in [`host-messages.md`](host-messages.md).
  Program status (OSC 7501, OSC 9;4) takes the same callback into a
  `pstatus` store that `vterm` owns; a new session and "Reset terminal"
  both empty it ([`program-status.md`](program-status.md)).
- **Keyboard → remote.** The BLE HID backend posts every key edge to the
  `input_hal` queue as a HID usage, the modifier byte, the action (press,
  repeat, release) and the lock state; it decides nothing about what a
  key types. The UART posts raw bytes. `main_task` drains the queue into
  the shell, where every key passes the shortcut table first
  (`app_shortcut.c`): a bound chord runs a deck action and the remote
  never sees that key. Releases and lone modifiers stop there too. On the
  session screen the rest is encoded by `keys_encode()` against the
  terminal's DECCKM and DECKPAM state and sent with `ssh_session_send()`:
  `ssh_client_send()` for SSH, the `mosh` task's key queue under mosh.
  Touch long-press opens the overlay menu. The rules and defaults are in
  [`keyboard.md`](keyboard.md).

### SSH uplink and liveness — one TX buffer, one silence clock

These rules live in `components/ssh/ssh_client.c`.

- **One TX buffer.** Keystrokes (`ssh_client_send()`, UI task) and
  terminal replies (`ssh_client_queue_reply()`, read task) go into one
  ordered 1 KB FIFO (`ssh_txbuf`). libssh2 keeps a half-sent write inside
  the channel. On the retry it credits the byte count of the first try.
  So each retry must present the same head bytes, and two writers with
  their own buffers break that. Both tasks flush the FIFO under
  `s_session_lock`. The reply path only appends. It runs in the read task
  with the lock held, and a blocking write there could park that task.
  A full FIFO drops the tail: the uplink is jammed and the session is
  about to end.
- **No call is abandoned on EAGAIN.** A libssh2 call that returns EAGAIN
  stays pending. The read task repeats the same call until it completes.
  The redraw request is such a pending step. It is two pty-size requests,
  one column narrower and then the real size, because sshd raises
  SIGWINCH only on a size change. A redraw in flight is not restarted.
- **Keepalive starts after auth.** A keepalive is an
  `SSH_MSG_GLOBAL_REQUEST`, which the protocol allows only after user
  authentication. OpenSSH answers a stray one with `REQUEST_FAILURE`. A
  Go `x/crypto/ssh` server reads it as a userauth request and drops the
  connection (seen as `LIBSSH2_ERROR_SOCKET_RECV` from the publickey
  probe). The pinned libssh2 starts the keepalive clock inside the
  config call, so the first keepalive leaves one full interval after auth.
- **Dead-server detection.** Keepalives ask for a reply (`want_reply=1`),
  and RFC 4254 (the SSH connection protocol) makes a live server answer.
  libssh2 consumes the reply itself, so the read task records when the
  socket was last readable. After three keepalive intervals plus 5 s
  without a byte, the client reports "Server not responding" and drops
  the session. The 5 s covers a reply that trails its request by one
  round trip.
- **Connect.** The TCP connect is non-blocking with a 10 s budget. The
  client polls it in 200 ms slices, so Cancel takes effect within one
  slice. Name resolution is not cancellable.
- **Disconnect.** `ssh_cleanup()` puts the session in blocking mode with
  a 1.5 s timeout, so the close handshake completes and libssh2 frees the
  session. If the peer is gone, the client shuts the socket down and
  frees the session anyway.

### Threading model (device) — render on core 1, network on core 0

| Context | Core | Stack | Job |
|---------|------|-------|-----|
| `main_task` | 1 | 12 KB **internal DRAM** | shell tick + input pump; writes flash (profiles, known-hosts) |
| `ssh_read_task` | 0 | PSRAM (static) | remote drain → byte sink (vterm via `ssh_session`) |
| `mosh` | 0 | PSRAM (static) | a mosh session: UDP, SSP timers, screens → `vterm_load` ([`mosh.md`](mosh.md)) |
| NimBLE host | 0 | (NimBLE) | BLE HID keyboard |
| LCD DMA ISR | 1 | IRAM | rasterize bands from the cell + overlay buffers (~55% of the core) |

The LCD interrupt is deliberately on core 1. The panel is brought up from
a transient core-1 task (`lcd_driver.c`), so `esp_intr_alloc` pins the
interrupt there. That keeps the render tax off the core that runs WiFi,
NimBLE, and the SSH drain.

`main_task`'s stack *must* be internal DRAM. It performs flash I/O
(LittleFS profile saves, NVS bond persistence), and flash I/O is forbidden
from an external-RAM stack. `ssh_read_task` runs from PSRAM by necessity:
once WiFi, NimBLE, and the render path have taken their share, internal
DRAM cannot fund an 8 KB read-task stack. (That was the historical "Failed
to create ssh_read_task" failure.)

The simulator collapses all of this into one SDL loop. `ssh_read_task`
exists as a host thread, and `display_render_frame()` is called once per
iteration.

### Terminal locking — two tasks, one mutex

`tsm` has no locking of its own, and two tasks mutate it: `ssh_read_task`
(feed and flush) and `main_task` (scrollback paging from the shell).
Unserialized, the paging path can clamp the view offset against a history
length that a concurrent feed is about to zero — the remote controls that
event (RIS, Reset to Initial State, or an alt-screen entry). The stale
clamp leaves the offset past the history length, and the next repaint
indexes below the scrollback ring: an out-of-bounds read. Lesser variants
garble on-screen cells (two tasks interleaving writes into the display
cell buffer) or lose the feed's view-anchoring offset bump.

So every tsm-touching entry point in `vterm.c` takes one mutex — a plain
FreeRTOS mutex, the same primitive `ssh_client` uses for its session
lock. The simulator compiles the identical code against the
`idfsim/freertos` stubs: `idfsim/` is the project's single header-level
compatibility layer, so OS specifics never enter the components.

Lock order is fixed and acyclic: `ssh_read_task` already holds
`ssh_client`'s session lock when the sink calls `vterm_feed()`, so the
global order is session lock → vterm lock. Nothing under the vterm lock
calls back into ssh — the reply path only buffers bytes
(`ssh_client_queue_reply`).

Deliberately outside the lock:

- **The render ISR.** It reads the cell buffer lock-free, as always: a
  torn cell lasts one frame and the next flush repaints it.
- **The single-value getters** (`vterm_scroll_offset/len/capacity`,
  `vterm_app_cursor_keys`). Each is one aligned 32-bit read — atomic on
  both targets — and the last one runs on the NimBLE host task, which
  must not block behind a parse in progress.

The cost is noise: an uncontended FreeRTOS mutex pair is a few hundred
cycles, and the drain loop pays ~5 pairs per 10 ms wake against its 5 ms
CPU budget (< 0.2%). A lock-free rewrite would not even be cheaper per
operation on this build: `CONFIG_STDATOMIC_S32C1I_SPIRAM_WORKAROUND`
compiles the firmware with `-mdisable-hardware-atomics` (the S3's
compare-and-swap instruction misbehaves on PSRAM), so C11 atomics fall
back to critical-section library calls of comparable cost.

---

## The shell (`cyberdeck_app`) — a platform-neutral state machine

The shell is a platform-neutral state machine plus an overlay TUI
(`components/ui`). The root calls three entry points:

```c
cyberdeck_app_init(cfg, now_ms);      // load profiles, start WiFi, show boot
cyberdeck_app_tick(now_ms);           // every main-loop iteration (>=10 Hz)
cyberdeck_app_handle_input(ev, now);  // one key or touch event
```

Flow: **BOOT** → (**UNLOCK**, when a keystore exists) → **HOME** (profile
picker) → **CONNECTING** → **SESSION**, with MENU, PROFILE, PAIRING,
HOSTKEY, WIFIPROV, SSHIMPORT, POWEROFF, HOST (per-host page from a HOME
hold) and ASK (a question page) as modal screens along the way.

Screens are **registered, not enumerated** (`app_nav.h`): each module
exports a hook table — `enter(arg)`, `resume`, `exit`, `tick`, `input`,
`render`, and a chrome flag — and gets an id at init. Navigation is a
small (screen, arg) stack: cross-screen jumps push or replace with an
intent argument (profile index, unlock flavor, ...), and "back" is
`nav_pop` — the revealed screen resumes with its original intent. The
**shell owns the frame**: clear → `render(now)` → shared chrome (arrives
with the UI kit) → present, once per tick and only when a screen
invalidated — screens never clear or present themselves. Per-screen
state is file-static in its owning module; `app_internal.h` holds only
the cross-cutting core. `tools/sim_regress.py` walks the main flows
through the simulator's `--drive` hook and asserts the active screen and
published overlay contents, as well as clean exits.

Design choices inside the shell:

- **Region-based UI.** Each part registers a hit region while it draws
  (`ui_hot`), so touch and arrow-key navigation resolve against the
  same layout (one tap connects). See `docs/ui-kit.md`.
- **Asynchronous SSH connect** (`ssh_client_connect_start`). The UI stays
  live and cancellable during DNS, TCP, handshake, and auth.
- **Capability services.** The shell reaches optional platform
  capabilities through named ops structs the composition root registers
  in the config's service list — `cyberdeck_ble_ops_t` under
  `CYBERDECK_SVC_BLE_KEYBOARD`, `cyberdeck_presence_ops_t`
  (walk-away auto-lock: the deck watches for an enrolled phone's BLE
  advertisements) under `CYBERDECK_SVC_PRESENCE` — so it has no NimBLE
  dependency; `cyberdeck_service(name)` returns NULL where a platform
  registered nothing, and the sim registers none. States cross the seam
  as shell-side enums (`cyberdeck_ble_state_t`,
  `cyberdeck_enroll_state_t`), static-asserted against input's enums in
  `main/main.c`.

---

## Component boundaries — what each edge actually carries

The CMake `REQUIRES` lists declare who depends on whom. This section
records what actually crosses each edge, so widening a contract is a
decision, not an accident. First audited against the full include graph
on 2026-08-25; since 2026-08-27 the table is *enforced* —
`tools/check_boundaries.py` diffs the in-tree include graph against it
after every link (device and simulator) and fails the build on an edge
the table does not sanction, a cross-component include of a private
header, or a stale table entry. No debt edges remain as of item 7
(2026-08-28); the history lives in [`extensibility.md`](extensibility.md).

| Edge | What crosses it | Verdict |
|------|-----------------|---------|
| `vterm → tsm`, `vterm → display` | the render data plane: cells, cursor, bell, two fx nudges; host messages from `tsm` (title, notifications) stop in `vterm` | fused by design |
| `vterm → pstatus` | program status reports from `tsm`, stored under the terminal lock | sound |
| `vterm → font` | `font_has_glyph()`: a wide character the font can draw shows its glyph, otherwise the box | sound |
| `display → font` | glyph decode, active cell size | sound |
| `display → board`, `font → board` | panel constants; render geometry and font-cache bounds derive from them | sound — header-only board definition |
| `ssh → vterm` | the session controller (`ssh_session.c`) wires the terminal; the transport is sink-only | sound |
| `ssh → storage` | the controller resolves keys, secrets, and known hosts | sound |
| `ssh → mosh` | the controller starts mosh-server over SSH, then runs the UDP session (`docs/mosh.md`) | sound |
| `mosh → tsm` | the client keeps each server state as a `tsm` grid and a snapshot (`tsm_save`, `tsm_load`); local echo draws on a copy (`tsm_snap_*`) | sound |
| `cyberdeck_app → storage ssh wifi display vterm font ui` | full consumer of every service API; draws through the kit | sound |
| `cyberdeck_app → pstatus` | the progress bar policy reads status records | sound |
| `cyberdeck_app → keys` | the shortcut table matches chords; the session encodes key edges at the point of send | sound |
| `ui → display`, `ui → font` | overlay cells + style table; cell size for touch pixel→cell mapping | sound |
| `wifi → storage` | profile types + wifi.ini persistence | sound |
| `input → storage` | the BLE bond registry (`storage_ble_*`) | sound |
| `input → display` | the `DISPLAY_WIDTH` constant (touch edge strip) | tolerable |
| `storage → monocypher` | keystore crypto (Argon2id, AEAD, wipe) | sound — pinned component |
| `input → esp_hid` | the BLE HID host API | sound — vendored SDK component |
| `display → esp_lcd`, `input → esp_lcd` | the SDK driver API: RGB panel, touch panel IO over I2C | sound — vendored SDK component |

The sound edges, in one breath: `tsm`, `pstatus`, `keys` and `board` depend on nothing;
`font → board` supplies only panel constants for cache bounds;
`vterm → tsm/display` is the deliberate data-plane fusion — the render
ISR reads the very cells `tsm` produces, byte-compatible by static
assert, and an abstraction here would cost per-cell translation at 39 Hz.
The shell consumes every service but no platform: no FreeRTOS, SDL, or
`input` headers — BLE, presence, and the touch-scroll edge are injected
ops structs, and input events arrive as `cyberdeck_input_t`, a field
mirror of `input_event_t` translated by each composition root. `wifi`
and `input` reaching into `storage` is the proportionality rule working
as intended: a feature owns its persistence through the public API.

(Four former debt edges: `ssh → vterm/display` — the transport fused to
presentation — was split by item 7 (2026-08-28): the drain loop hands
bytes to a registered `ssh_sink_t`, PTY geometry rides `ssh_config_t`,
terminal replies go through `ssh_client_queue_reply()`, and the new
session controller (`ssh_session.c`) does the wiring — file transfer
and capture sinks can now consume the transport without a terminal. `storage → display` for the fx settings struct
and `storage → libssh2_esp` for vendored monocypher were removed by
extensibility phase 1 — settings now go through the generic kv API in
`storage_kv.h` with feature-owned field tables, and monocypher is its own
pinned component. `input → vterm` — the driver querying DECCKM (DEC
cursor-key mode) per keystroke to encode arrows the shell then *decoded
back* — was removed by item 6: special keys cross the input queue as
USB HID usage + modifier byte, and the session screen encodes them at
the point of send, where the terminal mode lives.)

One structural note: **`storage.h` is the domain-type home.**
`conn_profile_t`, `wifi_profile_t`, and `ble_device_info_t` are defined
there, which is why `wifi_manager.h`, `ble_keyboard.h`, and
`cyberdeck_app.h` all include it from their own public headers.
Deliberate — a types-only component would be pure ceremony. The shared
credential scratch buffer lives in opt-in `storage_cred.h`, not in
`storage.h` — it is an internal staging contract, not general API.

---

## Memory model — placement is load-bearing

The device build lives or dies by *where* memory sits.

- **IRAM/DRAM on the render path.** The render core is IRAM. The cell and
  overlay buffers and the boot-time font copy are internal DRAM. The ISR
  therefore never reads through the PSRAM or flash caches, which makes it
  fully flash-cache-safe. With `LCD_RGB_ISR_IRAM_SAFE=y` it keeps
  rendering while a flash write (profile save, NVS) has the cache
  disabled. Saves no longer glitch the picture. The discipline is
  *enforced*: `tools/check_iram.py` runs after every device link and fails
  the build if an ISR-path function (or an ISR-read table) lands in flash.
- **PSRAM for the big allocations.** libssh2's heap, the SSH read task's
  stack, and `tsm`'s two cell grids live in octal PSRAM. `tsm`'s *hot*
  state — the embedded parser, print buffer, dirty spans — is
  internal-first, because every parsed byte touches it.
- **Internal DRAM for flash-writing tasks.** Any task that touches flash
  needs an internal stack. `main_task` allocates its stack from
  `MALLOC_CAP_INTERNAL` explicitly.

See `sdkconfig.defaults` for the load-bearing settings; the reasoning is
inline there. Measured sizes, and a plan to free internal RAM, are in
[memmap.md](memmap.md).

---

## Storage & configuration — settings are data, not firmware

Connection details are *data, not firmware* (`storage` component). On the
device they live in a LittleFS partition (`partitions.csv`); in the sim,
in a `sim_storage/` directory. The INI format is the same both ways:

- **`profiles.ini`** — SSH profiles (host, port, user, password or key +
  passphrase, transport, an optional remote `command`). The `command`
  and the `mosh_*` keys stay out of `conn_profile_t`; the connect reads
  them for the one profile in use (`storage_profile_command()`)
- **`wifi.ini`** — WiFi networks, tried in file order
- **`known_hosts.ini`** — pinned host keys, one `host:port=<hex SHA256>
  <key type>` line per host (see below)
- **`keys/*.pem`** — private keys for public-key auth (encrypted ed25519
  supported)
- **`settings.ini`** — one section per concern: `[fx]` CRT effects
  (toggles apply live; written once, on leaving the EFFECTS page),
  `[font]` terminal font size (applied on reboot), `[saver]` idle
  timeout and the list of savers that are on, `[touch]` gesture toggles.
- **`keystore.kv1`** — the PIN-unlocked wrapped key store. Once the user
  creates an access code, private keys and secrets are encrypted at rest
  under a key derived from it (Argon2id). The deck then boots and wakes
  locked. [`storage_auth.md`](storage_auth.md) is the full design: threat
  model, formats, lock triggers, backoff, roadmap.
- **BLE bonds** live in NVS (not LittleFS) — the NimBLE bond store owns
  them.

Settings ride the generic key=value API (`storage_kv.h`): the owning
feature keeps one field table per `settings.ini` section, driving both
load and save, plus the defaults — `components/cyberdeck_app/
app_settings.c` holds the shell's tables. The sectioned save is
read-modify-write and preserves foreign sections verbatim (single-writer:
every settings write runs on the shell task). Owners register their files
with `storage_reset_register()`, so factory reset covers them without
storage hardcoding anyone's schema.

Profiles and keys are editable three ways:

- **On-device editor** — from the menu.
- **Web manager** — started from the menu ("Web (PC)"), served over the
  LAN.
- **SoftAP phone flow** — the deck hosts its own temporary WiFi hotspot
  for first-time setup (`wifi/ssh_import.c`).

Kconfig `WIFI_*` / `SSH_DEFAULT_*` (or sim argv) provide a `(default)`
profile only when storage is empty, so a fresh flash still connects
somewhere.

WiFi can also be onboarded from a phone. `wifi_provision` stands up a
temporary SoftAP + QR flow, tests the credentials, and writes them to
`wifi.ini`. SoftAP (not BLE) is used on purpose: it leaves the HID
keyboard's NimBLE stack untouched. The provisioning manager is deinited
the moment it finishes, to reclaim internal RAM.

---

## Security — host keys on the wire, credentials at rest

Two independent mechanisms: host keys on the wire, and credentials at
rest.

**Trust on first use (host keys).** Host keys are pinned TOFU-style. The
first connect to a host stops after the handshake with
`SSH_ERR_HOSTKEY_UNKNOWN`. The shell shows the server's SHA256 fingerprint
and, on acceptance, pins it in `known_hosts.ini`. A later mismatch returns
`SSH_ERR_HOSTKEY_MISMATCH`, is flagged in red, and blocks the connection
*before any credentials are sent*. The fingerprint check happens inside
`ssh_client_connect()`, between handshake and auth.

A server holds several host keys (RSA, ECDSA, ed25519) and shows one per
connection: the first type in the client's list that it has. So the pin
stores the key type with the fingerprint, and the next connect offers
that type first (`ssh_hostkey_pref()`). A key type the server adds later
then cannot look like a changed key. The list leaves out host
certificates: the pin hashes the whole key blob, and a certificate's blob
changes on every reissue (serial, validity), which made each renewal look
like a new key. The deck does not check certificates against a
certificate authority. A pin from before key types holds only the
fingerprint. It matches on that alone, and gains its type on the first
connect that gets past the check. The hex leads the value, so older
firmware still reads a typed line.

Pins follow the profiles. Every profile save drops the pins that no saved
profile targets: a deleted profile, or an edited host or port. An empty
save keeps them, because the built-in `(default)` host exists only while
`profiles.ini` is empty. The list holds two entries per profile slot.

**Keystore (credentials at rest).** With a keystore created, SSH private
keys and secrets are wrapped: encrypted under a key derived from the
user's access code with Argon2id. The deck gates boot, saver wake, and the
"Lock deck" button behind a PIN pad, with an escalating retry backoff that
survives reboot. [`storage_auth.md`](storage_auth.md) is the authoritative
design document — what is protected from whom, formats, parameters, and
the device-binding roadmap.
