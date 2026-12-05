# Memory map, and how to free internal RAM

Status: measurement and proposal. Nothing is changed in the firmware.
Written 2026-12-04 against build 7772c53 (IDF 6.0.1). Units: 1 KB =
1,024 bytes, 1 MB = 1,024 KB.

The device has three kinds of memory:

- **Internal SRAM (static random-access memory):** fast, on the chip,
  and scarce. It holds IRAM (code run from RAM) and DRAM (data), which
  share the same 512 KB.
- **PSRAM (pseudo-static RAM):** 8 MB of external RAM on the module,
  reached through a cache.
- **Flash:** 16 MB, holding the firmware, settings and files.

The rules for what must sit where are in
[ARCHITECTURE.md § Memory model](ARCHITECTURE.md#memory-model--placement-is-load-bearing).
This note gives the numbers and a plan to move work out of internal
SRAM where speed does not need it.

**Sources:**
- the linker map, read with `esp_idf_size`;
- symbol and disassembly listings of the ELF;
- the boot heap figures in [idf6-migration.md](idf6-migration.md);
- one trial build with the options in [Measured: the trial
  build](#measured-the-trial-build).

Runtime figures were not measured again for this note.

## Summary

- **About 65–70 KB of internal RAM is free after start-up.** The
  largest free block is 31,744 B.
- **About a third of internal SRAM is code and static data** (184 KB).
- **The display's buffers take another 91–119 KB,** depending on the
  font size.
- **About 90 KB can be freed at the 8×16 font size** in three tiers,
  and about 70 KB at the other two sizes, which have no tier 2.
  - **Tier 1, low risk, about 16 KB:** three configuration options and
    moving task-only, secret-free variables to PSRAM.
  - **Tier 2, 25 KB:** half-height DMA bands at 8×16.
  - **Tier 3, about 50 KB:** running code from PSRAM (XIP). This makes
    four more moves safe.
- **PSRAM has about 7.3 MB free.**
- **Half of the flash is unused:** 8 MB lies outside the partition table.

## Internal SRAM

### Layout

| Part | Size | Notes |
|---|---|---|
| Total on-chip SRAM | 512 KB | |
| Cache | 48 KB | 16 KB instruction, 32 KB data (`sdkconfig`) |
| Code in internal RAM | 95.5 KB | 79.5 KB shares the DRAM range, 16 KB is an IRAM-only block |
| `.data` | 36.7 KB | |
| `.bss` | 51.3 KB | |
| Heap start | `0x3FCB1E10` | everything above it, up to the ROM's reserved area, is heap |

Code and data share the same memory. Every kilobyte of code that moves
out of IRAM moves the heap start down by a kilobyte and becomes free
heap. The 16 KB IRAM-only block is the exception: it is not usable as
data memory.

### Heap during start-up

Last measured on 2026-11-01 with IDF 6.0.1 (free internal bytes at each
boot stage). The log does not record the font size. 8×16 is inferred:
the display stage (111 KB) and the shell stage (24.3 KB) match the 8×16
buffer sizes below.

| Stage | Free | Used by the stage |
|---|---|---|
| Boot | 285,488 | |
| After display + vterm | 171,796 | 111.0 KB |
| After input + SSH init (BLE, Wi-Fi, system tasks) | 96,232 | 73.8 KB |
| After shell init | 71,356 | 24.3 KB, mostly the overlay buffers |

The largest free block at the end was 31,744 B. Static RAM has grown
about 4 KB since then, so today's figure is probably 65–70 KB.

The firmware already logs these stages at boot. During an SSH session
it also logs internal free memory, the largest block and the low-water
mark every 30 s, in the `net_bench` line. One boot plus a minute of
SSH would give current figures.

### Display buffers

The render ISR (interrupt service routine) reads these buffers, so they
must be internal.

| Buffer | 8×16 | 10×20 | 12×24 |
|---|---|---|---|
| Two DMA (direct memory access) bounce buffers, 800 px × band height × 2 B each | 50.0 KB | 31.3 KB | 37.5 KB |
| Terminal cell buffer, 8 B per cell | 23.4 KB | 15.0 KB | 10.3 KB |
| Overlay (shell UI layer), two buffers of 4 B per cell | 23.4 KB | 15.0 KB | 10.3 KB |
| Font tables copied from flash (regular + bold) | 17.0 KB | 19.0 KB | 20.6 KB |
| Glyph cache | 5.0 KB | 11.0 KB | 13.0 KB |
| **Total** | **118.9 KB** | **91.3 KB** | **91.8 KB** |

At 8×16 the band is a whole 16-line character row. The larger fonts use
half-row bands. That is why 8×16 costs about 27 KB more than the other
sizes.

### Static use by library

The table counts code and data together.

| Library | Internal RAM | What it is |
|---|---|---|
| BLE controller (`btdm_app`) | 17.7 KB | controller code kept in RAM |
| display | 22.6 KB | render ISR code (10.7 KB), row cache (7.1 KB), SIMD masks (4 KB) |
| flash driver (`spi_flash`, `esp_hal_mspi`) | 24.2 KB | must run while the flash cache is off |
| main | 12.1 KB | the shell task's stack |
| cyberdeck_app | 10.1 KB | shell state (`app` 4.9 KB, menus, progress, pairing) |
| hardware support, FreeRTOS, heap, PHY, system | 5–10 KB each | IDF placement defaults |
| Wi-Fi blobs (`net80211`, `pp`) | 13.0 KB | connection state (`g_cnxMgr` 3.9 KB) and others |
| storage | 4.4 KB | keystore secrets (`s_sec` 3 KB), credential scratch |
| input, wifi, ssh, font, ui | 1–3 KB each | |

Project components hold 47.6 KB of `.bss` and `.data` in total.

## PSRAM

- **Free:** about 8.0 MB at boot and about 7.3 MB after start-up. This
  comes from an older IDF 5.5 log and has not been measured since.
- **Main user:** the terminal grid with 1,000 lines of scrollback, at
  8 B per cell. That is about 805 KB at 8×16, 640 KB at 10×20 and
  526 KB at 12×24.
- **Other users:**
  - the app's task stacks (SSH read and connect, HID open, touch,
    UART, NTP);
  - Wi-Fi and lwIP buffers;
  - BLE host memory;
  - during a session, the libssh2 and TLS crypto buffers.
- **Not measured:** PSRAM use during a session.

## Flash

| Partition | Size | Used |
|---|---|---|
| App | 3 MB | 1.50 MB (50%) |
| Storage (LittleFS) | 4.94 MB | |
| NVS (non-volatile storage) + PHY data | 28 KB | |
| **Outside the partition table** | **8 MB** | |

The module is an ESP32-S3-WROOM-1-N16R8 with 16 MB of flash, and
`sdkconfig` says 16 MB. The boot log's "SPI Flash Size: 16MB" line only
repeats the image header; it does not detect the size. `partitions.csv` ends at `0x800000`, so the upper
8 MB is unused. A read-only data partition there could hold, for
example, the CJK font from [wide-chars.md](wide-chars.md).

## Freeing internal RAM

### What must stay internal

- **Code and data the render ISR uses.** That is the render core, the
  row cache, the SIMD masks, the cell and overlay buffers, the font
  tables and the glyph cache.
  - **Speed:** the ISR repaints every pixel 39 times a second.
  - **Flash writes:** the ISR keeps running while a flash write has
    the cache turned off (`LCD_RGB_ISR_IRAM_SAFE`), and PSRAM sits
    behind the same cache.
  - **Enforced:** `tools/check_iram.py` checks this after every link.
- **DMA bounce buffers.** The LCD's DMA reads them.
- **Anything used while the flash cache is off.** That covers the flash
  driver, interrupt handlers registered to run then, and the stack of
  any task that reads or writes flash.
- **Secrets.** The keystore secrets (`s_sec`), credential scratch, the
  unlock task's stack and the private-key buffer stay internal by
  policy. PSRAM is an external chip.

### What can move

Data used only by tasks can move to PSRAM even today. During a flash
operation, tasks on both cores are paused, so they never touch PSRAM
while the cache is off. Only interrupt-time code needs care.

**How to check a candidate:** scan the raw words of the IRAM sections
for addresses inside the object. A hit means IRAM code (an ISR or
something it calls) refers to it.
- The method finds `s_cc` and `s_simd_masks`, which the ISR does use.
- It finds no reference to any candidate in tier 1.

It cannot see addresses computed at run time or passed through
pointers, so each move still needs a review of who uses the object.

### Tier 1: low risk, about 16 KB

| Change | Saves | Status | Notes |
|---|---|---|---|
| Ring-buffer ISR functions to flash (`RINGBUF_PLACE_ISR_FUNCTIONS_INTO_FLASH`) | 2.3 KB | measured | No IRAM function calls them directly. The only IDF driver needing them in IRAM is the UART with `UART_ISR_IN_IRAM`, which is off. |
| I2C ISR to flash (`I2C_MASTER_ISR_HANDLER_IN_IRAM` off) | 0.7 KB | measured | Touch reads pause during a flash write, which is harmless. |
| Flash driver from ROM (`SPI_FLASH_ROM_IMPL`) | 8.0 KB | measured | Uses the chip ROM's copy of the driver instead of IDF's IRAM copy. The ROM driver may not support newer flash chips or features, and it rules out auto-suspend. Needs a hardware check of settings save, NVS writes and LittleFS writes. |
| Task-only `.bss` to PSRAM (`EXT_RAM_BSS_ATTR`, needs `SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY`) | 5.5 KB | sum of object sizes | Only objects that hold no secrets; see below. |

Every object below was checked: none is referenced from IRAM.

**Movable, no secrets (5.5 KB):**
- **cyberdeck_app, 3.2 KB:** `s_pg` (1,032 B), `s_pair`, `s_kbds`,
  `s_ann`, `s_net`, `s_nets`. These hold progress state, BLE devices,
  keyboard bonds (address and name only), status announcements and
  Wi-Fi network names.
  - `s_pg` gives the render the progress bar through
    `display_bar_set()`, which copies the fields into the display's own
    DRAM state. The ISR never reads `s_pg` itself.
- **input, 2.4 KB:** `s_scan_results` (1,824 B) and `s_registry`, the
  BLE scan and device lists.

**Held internal by the secrets policy:**
- **`app` (5,056 B).** Its `profiles[]` array carries the plaintext
  passwords that `load_profiles()` hydrates; `app_creds_wipe()` scrubs
  them. Moving the credentials out of `app` and into the keystore
  would let the other 2–3 KB of shell state move. That is a design
  change, not a placement change.
- **`s_pf` (368 B).** The profile editor's draft, including the
  password being typed.
- **`s_ss` (344 B).** The SSH session's copy of the active profile.
- **`s_profiles` (784 B).** Wi-Fi profiles with their passphrases.
- **`s_tx` (1,028 B).** The SSH send buffer, which holds keystrokes,
  including passwords typed into the remote host. This one is a
  judgement call.

Points to settle:
- **Atomics:** the build already compiles with hardware atomics off
  (`STDATOMIC_S32C1I_SPIRAM_WORKAROUND`), so atomic fields in moved
  objects stay correct.
- **Speed:** the shell's state would sit behind the PSRAM cache. It
  changes at human speed, so this should not be visible. Check UI
  latency once anyway.

### Tier 2: half-row bands at 8×16, 25 KB

Make 8×16 use 8-line bands, as the larger fonts use half-row bands
today. The two bounce buffers shrink from 51,200 B to 25,600 B.

- **Cost:** twice as many band interrupts, and the first band of each
  row pays the row-cache rebuild alone.
- **Deadline:** each band must be ready in 410 µs (328 µs at the 20 MHz
  pixel clock), instead of 820 µs.
- **Anchor:** 10×20 already runs half-row bands, at 36% of a 512.5 µs
  deadline (about 185 µs). An 8×16 half band has 20% fewer pixels but
  25% more cells to build per row. Scaling the two halves of that cost
  gives about 190 µs: roughly 45% of the deadline at 16 MHz and 58% at
  20 MHz. Today the figure is 36%.
- **Before merging:** these figures are a guess. The change must go
  through the `CYBERDECK_BENCH_STRESS` cycle at 16 and 20 MHz, with the
  shipped effects on.
- **If the margin is too thin:** the prebuild task design in
  [performance.md](performance.md) evens out the per-row spike.

### Tier 3: execute in place from PSRAM, about 50 KB

`SPIRAM_XIP_FROM_PSRAM` copies the flash code and read-only data into
PSRAM at boot, and runs the code from there. The cache is then no
longer disabled during flash operations, so code and data in PSRAM stay
usable while flash is written. Being safe during a flash write no
longer requires internal RAM.

This is stated in the IDF guide and checked in the IDF 6.0.1 source.
- **The flag:** `spi_flash_os_func_app.c` defines
  `SPI_FLASH_CACHE_NO_DISABLE` when both `SPIRAM_FETCH_INSTRUCTIONS`
  and `SPIRAM_RODATA` are set.
- **The write path:** flash operations then take a mutex instead of
  disabling the cache and the other CPU.
- **The stack check:** the assert that a task's stack is in internal
  RAM lives in the cache-disable function, so the write path never
  reaches it.
- **Not checked:** other users of that function, such as changes to
  flash memory mappings. The shell task does not map flash today.

That makes four further moves safe:

| Change | Saves | Status | Why it needs XIP |
|---|---|---|---|
| BLE controller code to flash (`BT_CTRL_RUN_IN_FLASH_ONLY`) | 16.3 KB net | measured | Without XIP, BLE interrupts cannot run during a flash erase, which risks keyboard dropouts. |
| Heap code to flash (`HEAP_PLACE_FUNCTION_INTO_FLASH`) | 5.7 KB | measured | Without XIP it is unsafe: the Wi-Fi, BLE and coexistence wrappers in IRAM call `heap_caps_*`. |
| Shell task stack to PSRAM | 12 KB | estimated | The shell task writes flash. Without XIP its stack must be internal. It may also hold credentials in passing, so check it against the secrets policy. |
| Font tables used in place, not copied | 17.0–20.6 KB | estimated | With XIP the tables are already in PSRAM. The ISR reads them only on a glyph-cache miss. |

**Measured in the trial build:** XIP itself costs 0.8 KB of internal
RAM. Flash code grows by 142 KB, mostly the BLE controller's ROM
functions replaced with flash copies.

**Costs:**
- **PSRAM:** about 1.5 MB (1.19 MB of code plus 0.32 MB of read-only
  data), out of 7.3 MB free.
- **Boot time:** a little longer while the image is copied.
- **Cache contention:** code fetches on a cache miss now compete with
  the terminal grid's PSRAM traffic. Octal PSRAM at 80 MHz is faster than
  quad flash at 80 MHz, so flash-resident code (parser, SSH, crypto) may
  even run faster.
- **Unknowns to measure:**
  - BLE timing with the controller running from PSRAM;
  - allocation speed during an SSH handshake;
  - the ISR's glyph-cache miss path reading font tables from PSRAM,
    which needs a bench-stress run.
  - If the miss path is too slow, keep the DRAM font copy and take the
    other three moves.

**Side benefit:** a flash write no longer stalls the other core.
Settings saves and NVS writes stop pausing Wi-Fi, BLE and the session
tasks.

### Parked and rejected

- **Flash auto-suspend** (`SPI_FLASH_AUTO_SUSPEND`). It would free the
  flash driver (about 10 KB) and several IDF groups that IDF 6 keeps in
  IRAM unless auto-suspend is on: hardware support, system, timer, log,
  interrupt allocation and FreeRTOS ISR functions.
  - **Chip support:** only XM25QxxC, GD25QxxE and FM25Q32 flash chips
    support it. Our module's chip has not been identified: the boot log
    does not name it, and `esptool flash-id` would.
  - **Conflict:** it also rules out the ROM flash driver from tier 1.
  - **IDF's own caution:** it advises against it on systems with
    frequent interrupts, naming LCD, Bluetooth and Wi-Fi, which are all
    three of ours.
  - **Verdict:** parked.
- **Heap code or BLE controller to flash without XIP.** Unsafe, as
  explained in tier 3.
- **4-byte terminal cells** (a 16-bit index into a table of fg/bg/attr
  styles). With truecolor, one screen can hold thousands of distinct
  styles, so the table can need as many entries as there are cells.
  Rejected.
- **Wi-Fi and lwIP IRAM options.** Already off.
- **The render core itself** (10.8 KB of IRAM). It is in IRAM for speed
  and for flash-write safety, and is not a candidate.
- **A sparse overlay** (row pointers, with transparent rows shared).
  It saves up to about 20 KB during a session but nothing on
  full-screen menus. Worth it only if something needs the room
  specifically during a session.

### Order

1. Tier 1. It changes configuration options and object attributes,
   with an IRAM-reference check before each move. The ROM flash driver
   also needs a hardware check of every kind of flash write.
2. A serial capture of boot plus SSH, to replace the estimates in this
   note.
3. Tier 2, through the bench-stress cycle.
4. Tier 3 on a branch. First a hardware soak with XIP alone, then the
   four moves one at a time, each checked against BLE keyboard latency,
   SSH throughput and bench stress.

### Guards to add

`tools/check_iram.py` checks today that ISR functions and ISR data stay
internal. Two checks would make the moves above safe to keep:

- **No IRAM reference to PSRAM objects.** Scan the IRAM sections for
  addresses inside any object placed with `EXT_RAM_BSS_ATTR`. This is
  the method used above.
- **No IRAM caller of flash-placed functions.** List the direct calls
  from IRAM code into functions that now live in flash or PSRAM.
  - **Without XIP:** a hit is a bug.
  - **With XIP:** it is only a speed question.
  - **Limit:** indirect calls through function pointers are not visible
    to this check.

## Measured: the trial build

One build of 7772c53 with these options, compared against the normal
build:

- `SPIRAM_XIP_FROM_PSRAM=y`
- `BT_CTRL_RUN_IN_FLASH_ONLY=y`
- `HEAP_PLACE_FUNCTION_INTO_FLASH=y`
- `RINGBUF_PLACE_ISR_FUNCTIONS_INTO_FLASH=y`
- `I2C_MASTER_ISR_HANDLER_IN_IRAM=n`

It linked and passed `check_iram` and `check_boundaries`. It was not
flashed.

| Library | Internal RAM change | Flash code change |
|---|---|---|
| BLE controller (`btdm_app` + `btdm_app_flash`) | −16,716 B | +133,873 B |
| heap | −5,840 B | +5,805 B |
| ring buffer | −2,307 B | +2,318 B |
| I2C driver | −701 B | +756 B |
| flash driver, BT host, hardware support, libc | −1,046 B | +481 B |
| PSRAM driver (XIP support) | +770 B | +194 B |
| Others (rounding, alignment) | +55 B | +1,729 B |
| **Total** | **−25,785 B** | **+145,156 B** |

The heap start moved from `0x3FCB1E10` to `0x3FCAB950`, which is
25,792 B (25.2 KB) more heap.

A second build added `SPI_FLASH_ROM_IMPL=y` on top. It also linked and
passed both checks.

| Library | Internal RAM change | Flash code change |
|---|---|---|
| flash driver (`spi_flash`) | −4,503 B | −153 B |
| flash HAL (`esp_hal_mspi`) | −2,786 B | 0 |
| memory mapping (`esp_mm`) | −586 B | −1,186 B |
| HAL | −312 B | 0 |
| Others | +46 B | 0 |
| **Total** | **−8,141 B** | **−1,339 B** |

The heap start moved on to `0x3FCA9910`, another 8,256 B. Together the
two builds add 34,048 B (33.3 KB) of heap.

These figures were measured with XIP on. Without XIP, the ROM driver's
saving may differ slightly, because the flash-mapping code changes with
XIP.
