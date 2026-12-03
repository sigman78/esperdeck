# Mosh: a second transport beside SSH

Status: proposal, nothing built. Written 2026-12-02.

Mosh (mobile shell) keeps a terminal session alive when the network
drops or the client changes address. It logs in with SSH, then
switches to its own protocol over UDP (User Datagram Protocol). The
server keeps the real screen and sends the client only what changed.
A client that goes silent for a minute just catches up when it comes
back. The program on the host never sees the outage.

This note covers how mosh works, what the deck would need, and a
staged plan. Protocol facts come from the mosh source (`src/network`,
`src/crypto`, `src/protobufs`, `src/terminal`, `src/frontend`). Each
fact names the file it comes from, so it can be checked again before
coding.

## Why the deck wants it

- **Wi-Fi drops.** An outage longer than a few seconds kills the SSH
  session today. In the btop case
  ([btop-freeze-investigation.md](btop-freeze-investigation.md)) the
  host program even deadlocked itself. Under mosh the PTY
  (pseudo-terminal) on the host stays up, and nothing on the host sees
  the drop.
- **Moving.** A new IP address after a Wi-Fi reconnect is followed
  automatically, with no new login.
- **Faster resume.** Coming back costs one round trip, not an SSH
  handshake plus a key unlock.

## How mosh works

### Start-up over SSH

The client logs in with SSH and runs:

```
mosh-server new -s -c 256 -l LANG=en_US.UTF-8 [-p PORT[:PORT2]] [-- COMMAND...]
```

The server prints one line, then forks into the background and the SSH
command exits (`mosh-server.cc`):

```
MOSH CONNECT <udp-port> <key>
```

- `<key>` is 22 base64 characters, which decode to a 16-byte AES-128
  key (`crypto.cc`, `Base64Key`).
- `-s` binds the UDP socket to the address SSH came in on, taken from
  `SSH_CONNECTION`.
- `-c 256` sets `TERM=xterm-256color` for the shell. Any other value
  gives `xterm`.
- `-l` sets locale variables, applied only when the host's own locale
  is not UTF-8.
- The default port range is 60001 to 60999 (`network.h`).
- `MOSH_SERVER_NETWORK_TMOUT=<seconds>` in the server's environment
  makes it exit after that long without a client. Without it, a server
  whose client is gone waits forever.

The client then closes SSH. SSH's job ends once the key arrives, and
the key is as safe as the SSH channel that carried it. Host-key
pinning, the keystore and authentication stay exactly as they are.

### A packet on the wire

From `network.cc` and `crypto.cc`:

```
| nonce 8 B | AES-128-OCB ciphertext ............................ | tag 16 B |
              | ts 2 B | ts_reply 2 B | fragment ............... |
```

- **Nonce.** The top bit is the direction (1 = to the client). The other
  63 bits are a per-session counter. For OCB (Offset Codebook mode, an
  AES mode that encrypts and authenticates in one pass), the 12-byte
  nonce is 4 zero bytes followed by these 8 bytes, big-endian.
- **Timestamps.** Two 16-bit milliseconds values, big-endian: the
  sender's clock and the last timestamp it received. They give the
  round-trip time. 0xFFFF means none.
- **Sizes.** Packets sent are 500 bytes until the path MTU (maximum
  transmission unit) is known. Packets received are at most 2048 bytes
  (`RECEIVE_MTU`).
- **Key limit.** One key encrypts at most 2^47 blocks. That is far
  beyond any session, but the counter must never repeat under one
  key.

### Fragments and instructions

From `transportfragment.cc` and `compressor.cc`: a fragment is a 10-byte
header followed by a slice of one instruction.

- Bytes 0–7: instruction id, big-endian.
- Bytes 8–9: fragment number. Bit 15 marks the last fragment.

An instruction is a protobuf message (Google's binary message format),
compressed with zlib's one-shot `compress()`, then cut into fragments.
The receiver joins the fragments, runs `uncompress()`, then parses.

### Messages

All proto2. Field numbers come from `src/protobufs`:

| Message | Fields |
|---|---|
| `TransportBuffers.Instruction` | 1 `protocol_version` u32 (= 2), 2 `old_num` u64, 3 `new_num` u64, 4 `ack_num` u64, 5 `throwaway_num` u64, 6 `diff` bytes, 7 `chaff` bytes |
| `HostBuffers.HostMessage` (in `diff`, server to client) | 1 repeated `Instruction` |
| `HostBuffers.Instruction` extensions | 2 `hostbytes` { 4 `hoststring` bytes }, 3 `resize` { 5 `width`, 6 `height` int32 }, 7 `echoack` { 8 `echo_ack_num` u64 } |
| `ClientBuffers.UserMessage` (in `diff`, client to server) | 1 repeated `Instruction` |
| `ClientBuffers.Instruction` extensions | 2 `keystroke` { 4 `keys` bytes }, 3 `resize` { 5 `width`, 6 `height` int32 } |

A proto2 extension is encoded as an ordinary field with that number,
so a small hand-written codec covers all of this. It needs varints and
length-delimited fields, nothing more.

### SSP: synchronizing state, not a byte stream

SSP (State Synchronization Protocol) carries numbered states in both
directions. Server to client, a state is the screen. Client to server,
it is the keystroke log. Each instruction says "apply `diff` to your
state `old_num` to get state `new_num`".

- **Receiving** (`networktransport-impl.h`). The receiver keeps a list of
  states. It finds `old_num` in the list, copies that state, applies
  the diff, and stores the result as `new_num`. If `old_num` is not in
  the list, the packet is **dropped silently**. States below
  `throwaway_num` are deleted. The receiver acks the newest state it
  holds.
- **Sending** (`transportsender-impl.h`). The sender is optimistic. It
  diffs against the newest state it sent recently, assuming that state
  arrived, before any ack comes back. When that guess is stale, it
  falls back to a diff from the acked state. `throwaway_num` is the
  acked state.
- **Timing** (`transportsender.h`). Frames are 20 to 250 ms apart (half
  the smoothed round-trip time, clamped to that range). The delayed ack
  is 100 ms. An empty heartbeat goes out every 3 s. Input is collected
  for 8 ms before sending.
- **Address changes** (`network.h`). The server follows the source
  address of the newest authenticated packet. A client that hears
  nothing for 10 s moves to a new local port, which gets past a lost
  NAT mapping.

### What the server's diff contains

A `hoststring` is plain VT bytes that turn screen `old_num` into screen
`new_num` (`terminaldisplay.cc`, `new_frame()`):

- CUP, EL, ECH, CR/LF/BS, plain spaces, and SGR from the renditions
  (attributes and colors).
- DECSTBM plus LFs when the screen moved up.
- `?25` (cursor), `?5` (reverse video), `?2004` (bracketed paste),
  mouse modes `?1000`–`?1006`, and `?1015`.
- The title as `OSC 0`, or as `OSC 1` plus `OSC 2`; a BEL for the bell;
  `OSC 52;c;` for the clipboard. `OSC 8` hyperlinks go out with the
  renditions.
- Never `?1049`. The alternate screen lives only on the server; the
  client sees one plain screen.
- A new or resized screen starts with `ESC [r`, `ESC [0m`, `ESC [H`,
  `ESC [2J`.

tsm already parses all of this, so **the diff can be fed to tsm
unchanged**. That is what makes the port small.

## How it fits the deck

### What stays

- tsm and the render path. A mosh screen is tsm cells like any other.
- The vterm bridge, the title and the bell.
- SSH, the keystore, host-key pinning and auth, now used only for
  start-up.
- The keyboard encoder `vtkeys`, with one mode change (see "Keys"
  below).

### New: the `mosh` component

It is portable code, tested on the PC first. It contains no OS
headers; the sim's UDP support goes in `idfsim`, the one host compat
layer.

| Part | What | Notes |
|---|---|---|
| `mosh_ocb` | AES-128-OCB (RFC 7253, OCB3) on PSA AES-ECB | Mbed TLS has no OCB. XOR the offsets into the whole packet, run one `PSA_ALG_ECB_NO_PADDING` call, then XOR again. One volatile PSA key per session. Test against the RFC 7253 vectors. Check whether mosh passes associated data (expected: none) in `ae.h` / `ocb_internal.cc`. |
| `mosh_zlib` | Inflate and deflate wrappers | Receiving: ROM tinfl on the device (in the ESP32-S3 ROM), miniz through CPM in the sim. Sending: keystrokes are tiny, so send zlib "stored" blocks (header, raw block, Adler-32 checksum) with no compressor. tdefl alone wants about 300 KB. |
| `mosh_pb` | Protobuf encode and decode for the table above | About 250 lines; round-trip tests against bytes from a real server. |
| `mosh_ssp` | Fragments, the state list, acks, timers, heartbeat, port hop, shutdown | The bulk of the work. Driven by a fake clock and a lossy fake link in the host suite. |
| `mosh_net` | UDP socket, one task, `select()` until the next timer | lwIP BSD sockets on the device; `idfsim/sys/socket.h` gains UDP. |

### tsm: copyable screens

The client must keep every state the server may diff against. Most of
the time the base is the screen on display. After a loss it can be an
older one. Real clients keep a list. The deck keeps a short ring:

- `tsm_copy(dst, src)` copies grid, cursor, SGR state, modes and the
  dirty map. No scrollback, no alternate screen; mosh never uses either
  on the client.
- At 100×30 with 8-byte cells, a screen is 24,000 bytes. A ring of 4
  is about 96 KB of PSRAM.
- When the base is the screen on display, which is the usual case, the
  diff goes through vterm as today and dirty tracking works unchanged.
  When the base is an older ring entry, apply the diff there, then load
  the result into vterm with a full repaint (`vterm_load()`, new).
- With the ring full, the oldest entry goes, as `throwaway_num` allows.
  A diff whose base is missing is dropped, as mosh does. The server
  then falls back to the acked state.

A ring of 1 also works: the server's fallback recovers. But every
packet loss then costs a full timeout, so start with 4.

### A transport interface in the session code

Today `ssh_session.c` feeds `vterm_feed()` directly, and
`app_connect.c` sends keys with `ssh_client_send()`. That direct link
is the ssh-to-vterm coupling already listed in ARCHITECTURE.md.

- A small interface: send bytes, resize, poll, end. It has two
  backends, `ssh_client` and `mosh`.
- `ssh_session` keeps the policy (arm, retry, key material, host-key
  prompts) and gains a mosh path: connect with SSH, run the start-up
  command on an exec channel with a PTY, parse `MOSH CONNECT`, close
  SSH, start `mosh`. This needs a "run a command and capture its
  output" call in `ssh_client`, next to the shell channel.
- Resize becomes a `ResizeMessage` in place of
  `libssh2_channel_request_pty_size`. The client sends its size first,
  before any keystroke, because the server's PTY starts at 80×24.

### Session states

Mosh does not drop; it goes quiet. "Dropped, retrying" does not apply.

- New state: **silent**, meaning nothing heard for longer than the 3 s
  heartbeat plus a margin. The NET chip shows how long ago the server
  was last heard.
- The session ends on three events: the user ends it (send the
  shutdown instruction, which mosh retries up to 16 times), the server
  shuts down, or a key or protocol error.
- After a Wi-Fi reconnect, open a fresh UDP socket. The server follows
  the new address. Do not wait for the 10 s port-hop timer.
- A reboot cannot resume the session. The key and the screens live in
  RAM only, and the counter must never repeat under one key. The
  server is left behind until `MOSH_SERVER_NETWORK_TMOUT` runs out, or
  forever if it is not set.

### Profiles

New keys per host profile:

- `transport = ssh | mosh`. Default `ssh`.
- The start-up command, so a host with `mosh-server` outside `PATH`
  works. Default `mosh-server`.
- The UDP port range. Default: the server's own range.
- The orphan timeout, sent as `MOSH_SERVER_NETWORK_TMOUT`. The default
  is an open question.

### Keys

A mosh client puts its terminal in application cursor-key mode once,
at start (`terminaldisplay.cc`, `Display::open()`), and never changes
it. The server then rewrites `ESC O A`–`D` to `ESC [ A`–`D` for
programs that did not ask for application mode
(`terminaluserinput.cc`). A diff never carries `?1h`.

So in mosh mode, feed `ESC [?1h` into vterm at session start. `vtkeys`
then sends SS3 for unmodified arrows, and the server fixes them as
needed. Modified arrows (always CSI) and F1–F4 (always SS3) pass
through unchanged.

### vterm replies

mosh-server's emulator answers terminal queries (cursor position,
device attributes) itself, and a diff never contains one. Turn off the
vterm response callback in mosh mode.

## What changes for the person

- **Scrollback: off in mosh mode.** The diff scrolls only when the
  server's screen moved, including inside full-screen programs. Busy
  output skips frames. Rows fed to scrollback would be partial and
  mixed with vim or btop screens. This is a known mosh limitation.
- **Notifications: gone.** mosh-server drops every OSC it does not know
  (`terminalfunctions.cc`), including OSC 9 and OSC 777. The title
  still arrives. So do the bell, OSC 52 and OSC 8, which the deck does
  not use yet.
- **?2026 synchronized output: not needed.** Every mosh frame arrives
  whole.
- **Host setup.** The host needs `mosh-server` installed, and its
  firewall must let the UDP range in.
- **Local echo.** Mosh's prediction (showing typed characters before
  the server confirms them) is client-side only. It is optional, and
  the server already supports it through EchoAck. It is the last stage
  of the plan.

## Memory and tasks

| Item | Pool | Size |
|---|---|---|
| Screen ring (4 × 100×30) | PSRAM | ~96 KB |
| Joined instruction buffer and inflate output | PSRAM | capped, e.g. 64 KB + 128 KB; a full 100×30 redraw is tens of KB |
| tinfl state | PSRAM | ~11 KB |
| Packet buffer | PSRAM | 2 KB |
| Mosh task stack | as `ssh_read_task` | measure |

The libssh2 session, including its 256 KB receive window, is freed
after start-up. So a mosh session should use less memory than an SSH
session. Only start-up holds both, for about a second. Measure on the
deck before trusting any of these numbers.

The mosh task runs on core 0, where `ssh_read_task` runs today. It
feeds vterm under the same lock. Keys queue from the main task, as
`ssh_txbuf` does now.

## Security

- The key arrives over the pinned SSH channel, goes into a volatile PSA
  key, and is wiped from the text buffer at once. It is never written
  to storage.
- Every packet is authenticated with OCB. Spoofed or replayed packets
  fail the tag, or are dropped by the state rules: a known `new_num`
  is ignored, and a missing `old_num` is ignored.
- The server follows any address that sends a valid packet. That is
  roaming working as designed, not a hole: sending a valid packet
  takes the key.
- Untrusted text arrives exactly as with SSH. The title rules in
  [host-messages.md](host-messages.md) still apply.

## Licence

mosh is GPLv3. This repo is MIT. Write the code fresh from the
protocol. Field numbers, constants and packet layouts are interface
facts; copy no mosh source. OCB comes from RFC 7253; its patents were
released for free use and later abandoned.

## A cheaper alternative, worth trying first

SSH auto-reconnect plus `tmux new -A -s deck` as the remote command
keeps the host session across a drop, with no new protocol. Auto-reconnect already
exists in `ssh_session`. This needs one per-profile "remote command"
field. It costs a full SSH handshake on every drop and gives no
roaming within a live session. If the goal is only "survive Wi-Fi
blips", this may be enough.

## Stages

Each stage is one pull request and leaves the deck usable.

1. **Crypto and codec.** `mosh_ocb`, `mosh_zlib` and `mosh_pb`, plus
   packet build and parse, with a host suite: RFC 7253 vectors, zlib
   round-trips, protobuf bytes from a real server. No UI.
2. **SSP in the sim.** `mosh_ssp`, `mosh_net`, `tsm_copy` and
   `vterm_load`. A debug path in the sim takes the port and key from
   the command line, from a `mosh-server new` started by hand. Host
   tests drive the state ring through loss and reordering.
3. **Start-up and the transport switch.** The exec channel and the
   `MOSH CONNECT` parser, the transport interface in `ssh_session` and
   `app_connect`, the profile keys, application cursor mode, and
   scrollback off. End to end in the sim.
4. **On the deck.** lwIP socket, task, memory measured. Tests: Wi-Fi
   off and on, an IP change, a long outage, and the shutdown path.
5. **Status.** The silent state, last-heard time on the NET chip, and
   the end-of-session toasts.
6. **Optional: local echo prediction.**

## Open questions

1. A lock with a live mosh session: end it (send shutdown) or keep it
   running behind the lock screen? Follow whatever a lock does to a
   live SSH session unless there is a reason to differ.
2. The default orphan timeout (`MOSH_SERVER_NETWORK_TMOUT`): none, as
   mosh does, or something like a day?
3. Is it worth trying tmux plus auto-reconnect first, before stage 1?
4. Colors: `-c 256` sets `TERM=xterm-256color`. Check whether
   mosh-server passes 24-bit SGR through with that TERM, and whether
   tsm's RGB565 path is fine with it.
5. Local echo prediction: build it in stage 6, or leave it out?
