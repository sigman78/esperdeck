# File transfer and the SD card

Status: research and proposal, nothing built. Written 2026-12-04.
Decisions from the first review are recorded under "Decisions".

This note covers moving files between a remote host and the deck's
microSD (TF) card. It has three parts: the card itself, a small file
access layer for local and remote files, and a file browser screen.
Transfers run over SFTP (SSH File Transfer Protocol) on the live SSH
session, or "inline" through the terminal byte stream.

It extends [feat-ideas.md](feat-ideas.md) section 9. That section
proposed the SFTP channel and a private OSC (Operating System Command)
trigger, and left the SD pins open. This note answers the pin question,
compares the inline protocols, and adds the file layer and the browser.

Facts marked "check" are inferred or come from one source; confirm them
on the board before relying on them.

## What the person gets

- Inside a session, browse the SD card and the remote host, see the
  source files and the destination folder at once, and copy either way.
- Pull a file named in the shell (`deckget file.log`) without leaving
  the session.
- Later: receive a file a remote program sends (`sz`, `it2dl`) with a
  confirm tap.
- A place for scrollback dumps, logs and saver assets that is bigger
  than the 4.9 MB LittleFS partition.

## Decisions

From the review on 2026-12-04:

1. **Layout:** the person must see the source files and the
   destination folder at the same time. Two panes are natural but may
   be cramped, so try a hybrid first (see "The file browser").
2. **Sessions:** remote files are browsed only from inside a live SSH
   session. Outside a session the browser shows the SD card only.
3. **Formatting:** the card arrives formatted as FAT32. The deck never
   formats it.
4. **Where received files land:** not decided (open question 1).
5. **ZMODEM:** later. It moves to the last stage.
6. **LittleFS:** not shown in the browser.

## The SD card slot

### Wiring

| Signal | Pin | Note |
|---|---|---|
| MOSI | GPIO11 | SPI2 IOMUX pin, bypasses the GPIO matrix |
| SCK | GPIO12 | SPI2 IOMUX pin |
| MISO | GPIO13 | SPI2 IOMUX pin |
| CS | CH422G EXIO4 | IO expander on the I2C bus, active low |
| Card detect | none | removal shows only as I/O errors |

Sources: Waveshare docs, the NuttX board file, and Waveshare's
`03_SD_Test` IDF example. GPIO11 to 13 are unused by the firmware
today.

- **SPI, not SDMMC.** The slot uses the SD card's SPI mode (SDSPI in
  ESP-IDF), one data line. 4-bit SDMMC is not possible on this wiring.
- **Chip select through the expander.** ESP-IDF's SDSPI driver accepts
  `gpio_cs = SDSPI_SLOT_NO_CS` (in IDF 6.0.1 `sdspi_host.h`); its CS
  calls then do nothing. Waveshare's example holds EXIO4 low for good.
  The cost: no other device can share the SPI2 bus.
- **EXIO4 is already low.** `touch_input.c` writes `0x2E` to the
  CH422G output register at boot. Read as bit n = EXIOn, that sets
  EXIO1, 2, 3 and 5 and leaves EXIO4 low, so the card is selected from
  boot (check: the bit order matches Waveshare's example, which writes
  `0x0A`).
- **The expander needs an owner.** The CH422G register is written as a
  whole byte and nothing keeps a copy. Any later write (SD power cycle,
  the USB/CAN select in [serial.md](serial.md)) must resend all eight
  bits or it drops the LCD reset or the display enable. Add a small
  `ioexp` module that keeps a shadow byte, and export the I2C bus handle
  that `touch_input.c` keeps as a local today.

### Speed

- SDSPI on an ESP32-S3: about 1.7 MB/s read and 1.0 MB/s write at
  20 MHz, measured on raw sectors by others. FAT overhead lowers this.
- IDF 6.0.1 tries high-speed mode above 20 MHz in SPI mode, so 40 MHz
  is worth testing on IOMUX pins.
- Plan on about 1 MB/s writes. Over Wi-Fi with SSH encryption, the
  network is likely the slower side. No one has measured SFTP on an
  ESP32.

### Buffers and DMA

The ESP32-S3 SD stack cannot DMA (direct memory access) from PSRAM
(`SOC_SDMMC_PSRAM_DMA_CAPABLE` is not set). For a PSRAM buffer,
`sdmmc_write_sectors()` allocates a temporary DMA buffer in internal
RAM, starting large and halving until it fits. With 65 to 70 KB of
internal RAM free and a largest block near 31 KB, that grab is a risk.

- Give the host a fixed `dma_aligned_buffer` (for example 4 or 8 KB,
  internal, allocated once at mount). The stack then reuses it and
  never allocates.
- FATFS sector buffers can go to PSRAM (`FATFS_ALLOC_PREFER_EXTRAM`);
  each sector write then copies through that DMA buffer.
- The real internal-RAM cost of SPI, SDSPI and FATFS together is
  **not measured**. Stage 0 measures it.

### The file system

FATFS in IDF 6.0.1:

- **No exFAT.** `FF_FS_EXFAT` is fixed at 0. Cards of 64 GB and up ship
  as exFAT and must be reformatted as FAT32 on a computer. The deck
  never formats: mount with `format_if_mount_failed = false`, and on
  failure show "card not FAT32, format it on a computer".
- **4 GB per file** at most (FAT32).
- **Long names** are on by default (heap buffer). UTF-8 names need
  `CONFIG_FATFS_API_ENCODING_UTF_8`; the default is code page 437.
- **Names FAT refuses**: `" * / : < > ? \ |` and control characters,
  trailing dots and spaces. Names that differ only in case collide.
  Remote names need mapping (see Security).
- **No journal.** A power cut mid-write can leave a broken file or
  lost clusters. Write to a temporary name, `fsync`, then `rename`.
- **Timestamps** need wall time. The deck has SNTP time only after
  Wi-Fi is up (`app_widgets.c`). Before that, keep the remote file's
  mtime, or write the FAT epoch.
- **Hot unplug.** There is no card-detect pin. Mount on demand, unmount
  when idle, and treat an I/O error as "card gone": close handles,
  unmount, show a toast. Never retry in a loop.

The keystore and anything under the master key stay on internal flash.
The SD card is removable and unencrypted.

## Getting files from the remote

### SFTP on the live session

- libssh2 opens SFTP as a second channel on the existing session
  (`libssh2_sftp_init()`). Same socket, same login, no new handshake.
  The shell channel stays the terminal.
- The fork already compiles `sftp.c` and `scp.c`; the linker drops
  them while nothing calls them.
- Full file operations: list, stat, open, read, write, rename, delete,
  make directory.
- Needs nothing on the remote beyond sshd's `sftp` subsystem, which
  almost every server has.
- **Threading.** libssh2 is not thread-safe per session. Today every
  call runs under `s_session_lock`, and `ssh_read_task` drains the
  shell channel in 2 KB chunks with an 8 KB / 5 ms budget per wake
  (`ssh_client.c`). SFTP must run inside that same loop, as a state
  machine that takes a turn between shell reads. A blocking SFTP call
  would freeze the terminal.
- **Buffers.** libssh2's SFTP read-ahead asks for up to 4 times the
  caller's buffer, and its write pipelining wants at least 32 KB per
  call. A 64 KB buffer means about 256 KB in flight. Route libssh2's
  allocator to PSRAM, as it is now.
- **Per handle:** about 4.2 KB (the handle struct holds a 4 KB name
  field).
- **SCP** (`libssh2_scp_recv2`, `libssh2_scp_send64`) is simpler and
  streams without per-request round trips, but it cannot list, rename
  or delete, and OpenSSH treats the scp protocol as legacy. Keep it as
  a fallback, not the main path.

### Inline: through the terminal stream

The remote sends the file inside the byte stream the terminal already
receives. A layer in `ssh_session.c`'s `sink_data()` sees the bytes
before `vterm_feed()` and can divert them.

| Protocol | Remote tool | Deck work | Through tmux | Verdict |
|---|---|---|---|---|
| ZMODEM | `sz` / `rz` (lrzsz package, often not installed) | Detect `**\x18B00` (send) or `**\x18B01` (receive) in the stream, pause vterm, run the state machine. NuttX has a small Apache-licensed implementation (1 KB packet buffer). | No (tmux mangles it) | **Best inline option.** Widely known, binary with escaping, streams with little memory, works over serial too. |
| iTerm2 OSC 1337 `File=` | `it2dl` (shell script, needs only `base64`) | Stream-decode base64 inside one long OSC. Today OSC strings over 256 B are dropped, except OSC 7501, so this needs a streaming path. | With passthrough | **Cheapest download.** Upload (`RequestUpload`) wants a tar.gz reply and the script buffers it all in bash, so small files only. |
| trzsz | `trz` / `tsz` (Go binary or Python) | Base64 of zlib data, MD5 per file, JSON config. No written spec; the source is the spec. | Yes, by design | Possible later. Most work for the deck. |
| kitty OSC 5113 | `kitten transfer` (static binary, copied by hand) | Clean spec, base64 chunks of 4 KB at most, optional zlib and rsync deltas. | With passthrough | Skip for now. No terminal except kitty implements it, and the remote setup is a burden. |
| OSC 52 | none | Clipboard text only. | With passthrough | Not file transfer. Worth doing for snippets anyway. |
| base64 between markers | `base64` | Capture between two marker lines. | Yes | Last resort. Upload means typing everything back. |

### Which reaches where

The two methods reach different places, and this decides the choice.

| | SFTP | Inline |
|---|---|---|
| Reaches | The first SSH host only, as the login user | Wherever the shell is: nested `ssh`, `sudo -i`, containers, a serial console |
| Remote tool | None | lrzsz, `it2dl` or similar |
| tmux / screen | Not affected | Breaks ZMODEM; OSC needs passthrough |
| Binary safety | Native | Escaped or base64 (+33%) |
| Browse remote files | Yes | No; the remote names the file |
| Under mosh | Needs its own SSH connection ([mosh.md](mosh.md) closes SSH after start-up) | Does not work; mosh sends screen states, not bytes |
| Over serial | Not available | ZMODEM works ([serial.md](serial.md)) |

Conclusion: SFTP is the main path and powers the browser. ZMODEM comes
later, for nested hosts and serial lines. OSC 1337 download is a cheap
extra.

## Design

### The file access layer

A small interface of our own, not an ESP-IDF VFS mount. SFTP cannot be
a VFS mount here: its calls must run on the SSH task under the session
lock, and VFS calls block the caller.

- Operations: list (in chunks), stat, open, read, write, close,
  rename, delete, make directory, free space.
- Backends:
  - `local`: FATFS on the card at `/sdcard`. LittleFS is not exposed.
  - `sftp`: requests queued to the SSH task; replies come back as
    events. Exists only while a session is live.
- All calls are asynchronous: post a request, get an event. The
  browser and the copier never block.
- Simulator: `local` maps to a host directory (`sim_sd/`, or a
  `--sd-dir` flag), as `storage_sim.c` already does for LittleFS. The
  sim runs real libssh2, so `sftp` works there unchanged. Neither
  needs OS headers in the component.

### The copier

- One file task owns the card. The SSH task owns the network. They
  meet in a PSRAM ring of 64 to 256 KB.
- **Download:** the SSH task reads SFTP into the ring. The file task
  writes to the card. When the ring is full the SSH task stops asking
  for data, and the SSH window throttles the server. The shell channel
  keeps flowing, because the lock is released between turns.
- **Upload:** the reverse.
- Temporary name, `fsync`, then `rename` on success. On failure or
  cancel, delete the partial file.
- Progress goes to program status (`pstatus_progress()`), which already
  draws the top bar, the island and the status page.
- One transfer at a time at first. A queue comes later.

### Inline hook

- A detector in `sink_data()` watches for the ZMODEM start strings and
  hands the stream to the ZMODEM engine until it ends or times out.
  vterm sees nothing in between. The engine writes through the same
  file task and ring.
- ZMODEM replies go out through `ssh_client_queue_reply()`, which is
  safe under the held lock.
- OSC 1337 and the private `deckget` trigger from feat-ideas section 9
  need a streaming OSC path in `tsm` (a prefix-registered long-OSC
  sink), not the 256 B buffer.

### The file browser

The person must see the source files and the destination folder at
once.

**Space.** The panel is 800 pixels wide: 100 columns at the 8-pixel
font, 66 at the widest font. Two equal panes give 49 or 32 columns
each. At 32 columns a row holds a name of about 20 characters plus the
size, and no date. Two equal panes fit the smallest font only.

**The hybrid (try first).** One active pane and one narrow pane:

```
+-- remote: ~/logs ----------------------------+-- SD: /inbox ---------+
| ..                                           | ..                    |
| > build-2026-12-04.log        1.2 MB  12-04  | photos/               |
|   build-2026-12-03.log        1.1 MB  12-03  | notes.txt             |
| * core.dump                  48.0 MB  12-02  |                       |
|   old/                                 11-30 |                       |
|                                    3/41      |                 2/2   |
+----------------------------------------------+-----------------------+
| 2 marked, 49.2 MB   copy -> SD:/inbox        [Copy] [Swap] [Mkdir]   |
+----------------------------------------------------------------------+
```

- The active pane takes about two thirds of the width and shows name,
  size and date. It is the source.
- The narrow pane shows the destination folder: names only, so the
  person can see what is there and step into a subfolder.
- One key or a tap swaps the roles; the wide pane becomes the narrow
  one.
- The bottom line states the operation in words: what is marked, its
  size, and where it goes.
- At the smallest font, two equal panes may fit better. Mock both in
  `tools/uimock` and pick from the sketches.

**Common to both layouts:**

- Copy, rename, delete, make directory, details. Mark several files.
  Touch and full keyboard use, per the deck UI rules.
- There is no scrolling list today; lists are paged tile grids
  (`ui_grid`, `menu_list_t`). A directory can hold thousands of
  entries, so the browser needs a row list part: one line per entry,
  a position indicator, and paging.
- Large directories load in chunks of 64 to 128 entries, sorted as
  they arrive (directories first), with a cap and a "more" row.
- **Session rule.** Opened from a live session, the browser shows
  remote and SD. Opened from HOME with no session, it shows the SD card
  only (one pane), for local work: rename, delete, scrollback exports.
  It never connects on its own.
- If the session drops while the browser is open, the remote pane
  closes with a toast, and any copy in progress fails cleanly (partial
  file deleted).
- A new `SCREENS[]` entry, built on `app_ask.c` as `ui-kit.md`
  describes.

## Security

- **Remote names are hostile.** Strip `..`, leading `/` and drive
  letters. Map characters FAT refuses. Never write outside the chosen
  folder. Refuse to overwrite unless the user says so.
- **Every remote-started transfer needs a local tap.** ZMODEM, OSC
  1337 and `deckget` can all be started by anything the remote prints
  (a `cat` of a hostile file). Show the name and size, and offer
  accept, rename or refuse.
- **Size caps** against free space and the 4 GB FAT limit, checked
  before the first byte.
- **Nothing on the card is executed or auto-loaded.** Saver or theme
  assets loaded from the card are parsed as data, with bounds checks.
- **Uploads read only what the user picked.** The remote cannot ask
  for a local file by name. iTerm2's `RequestUpload` must open the
  picker, never a path the remote sent.
- **Secrets never go to the card.** No keys, no known_hosts, no
  keystore exports.

## Resources

Estimates, except where marked measured.

| Item | Flash | Internal RAM | PSRAM |
|---|---|---|---|
| SPI + SDSPI + sdmmc + FATFS | ~40 to 60 KB | DMA buffer 4 to 8 KB, SPI descriptors, FATFS state; **total not measured** | FATFS sector buffers |
| libssh2 SFTP (already compiled, now linked) | ~20 to 30 KB | none (allocator in PSRAM) | ~4.2 KB per handle + ~256 KB in flight at a 64 KB buffer |
| File layer + copier | ~10 KB | task control blocks only | ring 64 to 256 KB, task stacks |
| ZMODEM engine | ~10 to 15 KB | none | ~2 KB buffers |
| Browser screen + row list | ~15 KB | none | listing cache ~32 KB at 256 entries |
| **Total** | **~100 to 130 KB** of the 1.5 MB free in the app partition | **unknown until stage 0** | **~0.3 to 0.6 MB** of ~7.3 MB |

Flash and PSRAM are not a problem. Internal RAM is the one to watch;
see [memmap.md](memmap.md) for the budget and the plan to free about
90 KB.

## Obstacles

1. **Internal RAM** for the SD stack is unmeasured. It must fit beside
   the display buffers and Wi-Fi.
2. **Display under load.** The RGB panel reads its frame from PSRAM.
   SD DMA, Wi-Fi and SSH decryption all compete for the same memory
   bus. Watch for tearing or underruns during a transfer.
3. **The session loop.** SFTP turns must not starve the shell channel,
   and a slow card must not stall the SSH task. The ring and the
   separate file task handle this, but the scheduling needs tests.
4. **No card detect.** Removal is only seen as an error, possibly in
   the middle of a write.
5. **The shared I2C bus.** The card's chip select, the touch
   controller and any future I2C device share one bus, and the
   expander needs a single owner.
6. **exFAT cards** must be reformatted on a computer.
7. **tmux** blocks ZMODEM and needs passthrough for OSC transfers.

**Side finding:** the PN532 NFC reader planned in feat-ideas uses I2C
address 0x24, which the CH422G expander already answers on. The NFC
plan needs the PN532's UART mode or another bus.

## Stages

0. **Hardware spike.** Mount the card with a fixed DMA buffer. Measure
   the internal heap before and after, raw and FAT write speed at 20
   and 40 MHz, and the display during an SD write with Wi-Fi busy.
   Add the `ioexp` module (shadow byte, shared bus handle).
1. **Card and local browser.** Mount on demand, error handling, the
   row list part, the browser with the SD pane only. Mock the hybrid
   and the two-pane layout in `tools/uimock` first. Export scrollback
   to the card as the first real user. Sim backend on a host
   directory.
2. **SFTP.** The SFTP state machine in the SSH loop, the `sftp`
   backend, the remote pane from inside a session, the copier with
   progress. Test in the sim against a real sshd first.
3. **Remote-started pulls.** The `deckget` / `deckput` trigger from
   feat-ideas section 9, carried out over SFTP, with the confirm
   prompt.
4. **Later.** ZMODEM (receive, then send), together with or after the
   serial transport. OSC 1337 download, OSC 52, a transfer queue.

## Open questions

1. **Where do received files land by default?** Options:
   - one folder, `/sdcard/inbox`;
   - a folder per host, `/sdcard/<host>/`;
   - the last folder used with that host, starting at `/sdcard/<host>/`.

   A file pulled from the browser goes wherever the destination pane
   points, so this only matters for `deckget` and, later, ZMODEM. In
   every case the confirm prompt shows the destination and lets the
   person change it.
2. Hybrid or two equal panes: decide from the uimock sketches at all
   three fonts.
