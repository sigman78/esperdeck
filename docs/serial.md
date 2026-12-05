# Serial terminal: a wired transport beside SSH

Status: proposal, nothing built. Written 2026-12-04.

A serial terminal talks to a device over a UART (Universal Asynchronous
Receiver-Transmitter) line instead of the network. It reaches routers,
switches, single-board computers and microcontrollers that have no
network yet, or whose network is broken. This note covers which ports
the board can give, what the firmware needs, and a staged plan.

Board facts come from the Waveshare wiki and product pages for the
ESP32-S3-Touch-LCD-7. Pin numbers marked "check" are not confirmed:
read the schematic before wiring.

## Why the deck wants it

- **Console cables.** Network gear and boards boot to a serial console.
  A deck that speaks serial is a field tool with no laptop needed.
- **No network needed.** It works where there is no Wi-Fi, and it works
  before the target has an IP address.
- **Cheap to add.** The terminal engine already takes bytes from any
  source (see "What stays").

## Line levels

"Serial" covers three electrical standards. They must not be mixed.

| Standard | Voltage | Typical target | On the deck |
|---|---|---|---|
| TTL (transistor-transistor logic) UART | 0 / 3.3 V | Debug headers on boards and routers | Direct to an ESP32-S3 UART |
| RS-232 | about ±5 to ±12 V | DB9 ports, Cisco RJ45 console | Needs a level shifter such as a MAX3232 |
| RS-485 | Differential pair, half duplex | Industrial gear, Modbus | Only through the board's RS-485 transceiver |

Wiring RS-232 straight to a 3.3 V pin destroys the pin.

## Hardware routes

The RGB panel owns most GPIOs (general-purpose input/output pins). Only
the ports below are free.

### A. UART header or the CH343 USB-C port

- The board has a USB-to-UART port (CH343 bridge chip) and a separate
  UART header. A switch picks which one is connected; both share one
  ESP32-S3 UART. The pins are probably GPIO43/44 (UART0) (check).
- Gives 3.3 V TTL. With a MAX3232 board on the header it gives RS-232.
- **Catch:** the ESP-IDF log console runs on UART0 today
  (`CONFIG_ESP_CONSOLE_UART_NUM=0`, with USB-Serial-JTAG as the
  secondary console). A serial session must own the port. Either move
  the primary console to USB-Serial-JTAG, or stop logging to UART0
  while a session runs. Boot ROM messages still go out on UART0 at
  reset; the target sees them as noise.
- **Catch:** flashing over the CH343 port uses the same UART. With the
  switch on the header, flashing needs the switch moved back.

### B. RS-485 terminal

- GPIO15 / GPIO16 through an on-board RS-485 transceiver. The board's
  TXD/RXD labels follow the transceiver's view, which is the reverse of
  the ESP32-S3's view.
- Useful only for RS-485 devices. It cannot do TTL or RS-232 because the
  transceiver is soldered in.

### C. Native USB in host mode

- GPIO19 / GPIO20, shared with the CAN transceiver. A switch on the IO
  expander (the CH422G) picks USB or CAN.
- ESP-IDF has a USB host stack with a CDC-ACM (Communications Device
  Class, Abstract Control Model) driver and vendor drivers for FTDI,
  CP210x and CH34x adapters. Any USB-serial cable would then work.
- **Catch:** the port may not supply 5 V bus power in host mode (check
  the schematic). A powered hub or a Y cable may be needed.
- **Catch:** host mode takes the pins from USB-Serial-JTAG. That loses
  the secondary console, the USB input backend (`input_uart.c`) and
  flashing over native USB. Flashing over the CH343 port still works.
- The USB host stack costs flash and RAM, and its RAM must be measured
  against the internal heap budget (see the memory map).

### D. I2C UART bridge (SC16IS752)

- A dual-UART chip on the existing I2C (Inter-Integrated Circuit) bus,
  GPIO8 / GPIO9 on the PH2.0 header. That bus already carries the GT911
  touch controller. It needs **no new GPIOs**, like the PN532 plan in
  [feat-ideas.md](feat-ideas.md).
- Two UARTs with 64-byte FIFOs (first-in, first-out buffers) and
  hardware flow control. Add a MAX3232 for RS-232.
- 400 kHz I2C moves roughly 30 to 40 KB/s. 115200 baud is about
  11.5 KB/s, so one port at that rate fits. The bus is shared with
  touch, so reads must not starve the touch poll.
- The chip's IRQ (interrupt request) line needs a GPIO the board does
  not have. Poll instead: 64 bytes at 115200 baud fill in about 5.5 ms,
  so poll every 2 to 4 ms while a session runs, or use a lower rate.
- Needs a small driver (register map, FIFO read/write, baud divisor).

### E. Reverse: the deck as a PC's console

- The PC runs a login prompt (`agetty`) on the deck's USB-Serial-JTAG
  port (`/dev/ttyACM0` on Linux). The deck shows that login as a
  terminal.
- `input_uart.c` already reads this port. Only the path from the port
  into vterm is missing.
- The cheapest route to try, and it tests the whole software side with
  no new hardware.
- **Catch:** this port is also the secondary log console. Logs would
  appear in the PC's login stream; turn the secondary console off for
  this mode.

### Not SPI

SPI (Serial Peripheral Interface) has no terminal protocol. It would
still need a UART bridge chip, and it costs about four GPIOs the board
does not have. The I2C bridge (route D) is the same idea at no pin cost.

## How it fits the deck

### What stays

- tsm, vterm and the render path. `ssh_session.c` passes bytes to
  `vterm_feed()` and `vterm_flush()` through an `ssh_sink_t`, and
  terminal replies come back through `vterm_set_response_cb()`.
  Neither cares where the bytes come from.
- The keyboard encoder `vtkeys`, scrollback, the title and host
  messages.

### New: the `serial` component

Portable code with no OS headers. The sim's port goes in `idfsim`.

| Part | What | Notes |
|---|---|---|
| `serial_port` | Open, configure, read, write, break, close | One backend per route: ESP-IDF `uart` driver (A, B), USB CDC host (C), SC16IS752 over I2C (D), `usb_serial_jtag` driver (E). |
| `serial_session` | Receive task, feed vterm, send keys and replies | Same shape as `ssh_session`: sink callbacks into vterm, flush on idle or a size threshold. |

### A transport interface

The same interface the mosh proposal asks for
([mosh.md](mosh.md), "A transport interface in the session code"):
send bytes, resize, poll, end. Serial is the simplest backend. Resize
does nothing, because a serial line has no window-size message; the
user runs `stty rows R cols C` or `resize` on the target. Build the
interface once and both proposals use it.

### Profiles

A host profile gains `transport = ssh | serial`. Serial profiles add:

- `port`: which route (`uart0`, `rs485`, `usb`, `bridge0`, `bridge1`).
- `baud`: default 115200.
- `framing`: data bits, parity, stop bits. Default `8N1`.
- `flow`: `none`, `rtscts` or `xonxoff`. Default `none`.
- `newline`: what Enter sends, `cr` or `crlf`. Default `cr`.
- `echo`: local echo, default off.

No credentials, no host-key pins, no keystore unlock.

### Session states

A serial line has no connection. A session is "open" or "closed".
There is nothing to detect a vanished target with, so show the time
since the last byte arrived in the NET chip instead of a link state.

### Break

Cisco ROMMON and the Linux magic SysRq key need a BREAK (the line held
low longer than one character). ESP-IDF has
`uart_write_bytes_with_break()`; the SC16IS752 has a break bit in its
line control register. Give it a deck shortcut (see
[keyboard.md](keyboard.md)).

### Interrupts and flash

The display interrupt already runs through flash writes
(`CONFIG_LCD_RGB_ISR_IRAM_SAFE`). Turn on `CONFIG_UART_ISR_IN_IRAM` so
received bytes are not lost while the deck saves settings.

## Memory and tasks

- UART driver ring buffers: 2 to 4 KB receive, 1 KB send. Internal RAM
  for the driver; the session task stack can go in PSRAM, as the input
  task's does.
- One receive task at the priority of the SSH task.
- The USB host stack (route C) is the only large cost. Measure it
  before choosing that route.

## Simulator

`idfsim` gains a `driver/uart.h` stand-in. Two backends: a loopback
with a scripted peer for tests, and a real host COM port for manual
use. The `serial` component itself stays OS-free.

## Security

- A serial line has no encryption and no authentication. Anyone on the
  wire sees everything. That is normal for console ports; the UI should
  not suggest otherwise.
- Serial profiles hold no secrets. Do not offer to store a target's
  login password in them.

## Stages

1. **Transport interface.** Split the ssh-to-vterm link into the
   interface above. No behaviour change. Shared with mosh.
2. **Route E, USB-Serial-JTAG.** The deck as a PC's console. Proves
   the session, profile and UI path with no new hardware.
3. **Route A, UART header.** Move the primary log console off UART0,
   add baud and framing, add BREAK. Test with a 3.3 V target, then with
   a MAX3232 board.
4. **Route D or C**, depending on the answer to the open questions.

## Open questions

1. Which targets matter: 3.3 V debug headers, RS-232 console ports,
   RS-485 gear? This decides between routes A, C and D.
2. Is losing native-USB flashing and the USB console acceptable for
   USB host mode (route C)?
3. Where should the primary log console go once UART0 is taken:
   USB-Serial-JTAG, or nowhere during a session?
4. Should the deck auto-detect the baud rate, or is a profile setting
   enough?
5. Should a serial session log to the SD card when that exists?
