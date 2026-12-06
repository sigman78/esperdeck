# Mosh: a second transport beside SSH

Status: proposal, nothing built. Written 2026-12-02. Rechecked
2026-12-04 against mosh master at commit decd9b7 (1.4.0 plus 39
commits), with the 1.3.2 and 1.4.0 tags for comparison, and against
the deck at af22cff.

Mosh (mobile shell) keeps a terminal session alive when the network
drops or the client changes address. It logs in with SSH, then
switches to its own protocol over UDP (User Datagram Protocol). The
server keeps the real screen and sends the client only what changed.
A client that goes silent for a minute just catches up when it comes
back. The program on the host never sees the outage.

This note covers how mosh works, what the deck would need, the corner
cases, and a staged plan. Protocol facts come from the mosh source
(`src/network`, `src/crypto`, `src/protobufs`, `src/terminal`,
`src/frontend`, `scripts/mosh.pl`). Each fact names the file it comes
from, so it can be checked again before coding.

## Why the deck wants it

- **Wi-Fi drops.** An outage longer than a few seconds kills the SSH
  session today. In the btop case
  ([btop-freeze-investigation.md](btop-freeze-investigation.md)) the
  host program even deadlocked itself: its frame write blocked once
  the SSH channel window and the server's TCP (Transmission Control
  Protocol) send buffer filled. mosh-server reads the PTY
  (pseudo-terminal) in its main loop whether a client is there or not
  (`mosh-server.cc`, `serve()`), so the program on the host never
  blocks and never sees the drop.
- **Moving.** A new IP address after a Wi-Fi reconnect is followed
  automatically, with no new login.
- **Faster resume.** Coming back costs one round trip, not an SSH
  handshake.

## How mosh works

### Start-up over SSH

The client logs in with SSH and runs (`scripts/mosh.pl`):

```
mosh-server new -c 256 -s -l LANG=en_US.UTF-8 [-p PORT[:PORT2]] [-- COMMAND...]
```

The real client runs this with `ssh -n -tt`, so on a PTY. The server
prints one line on stdout, forks into the background, and the SSH
command exits (`mosh-server.cc`):

```
MOSH CONNECT <udp-port> <key>
```

- `<key>` is exactly 22 base64 characters, which decode to a 16-byte
  AES-128 key. A key that does not re-encode to the same text is
  refused (`crypto.cc`, `Base64Key`).
- `-c 256` sets `TERM=xterm-256color` for the shell. Every other value
  gives `TERM=xterm` (`mosh-server.cc`). mosh never sets `COLORTERM`.
- `-s` binds the UDP socket to the address SSH came in on (the third
  word of `SSH_CONNECTION`). If that bind fails, it binds to any
  address.
- `-l` sets locale variables. They are used only when the host's own
  locale is not UTF-8. If the locale is still not UTF-8 after that,
  the server prints "mosh-server needs a UTF-8 native locale to run."
  and exits.
- The default port range is 60001 to 60999 (`network.h`).
- Exit timers (`mosh-server.cc`):
  - A server that never hears from a client exits after 60 s.
  - `MOSH_SERVER_NETWORK_TMOUT=<seconds>` makes the server exit when
    no client state has arrived for that long. The client's 3 s
    heartbeats count as client states.
  - Without the variable, a server whose client is gone waits
    forever. After 40 s of silence it forgets the client's address,
    but it still accepts the client back.

What the start-up channel carries, in order:

- On a PTY, `\r\n\n` first, then `MOSH CONNECT <port> <key>` with a
  `\r\n` line end.
- After the fork, on stderr: a version banner
  (`mosh-server (mosh 1.4.0) [build ...]`, copyright lines), then
  `[mosh-server detached, pid = N]`.
- Possibly a warning, a bind error, or output from the host's shell
  start-up files. Bash reads `.bashrc` even for a command run over SSH
  (bash manual, "Invocation").

`mosh.pl` finds the line with
`^MOSH CONNECT (\d+?) ([A-Za-z0-9/+]{22})\s*$` and ignores every other
line. A line that starts with `MOSH CONNECT ` but does not match is
fatal.

The client then closes SSH. SSH's job ends once the key arrives, and
the key is as safe as the SSH channel that carried it. Host-key
pinning, the keystore and authentication stay exactly as they are.

### A packet on the wire

From `network.cc` and `crypto.cc`:

```
| nonce 8 B | AES-128-OCB ciphertext ............................ | tag 16 B |
              | ts 2 B | ts_reply 2 B | fragment ............... |
```

- **Nonce.** The top bit is the direction (1 = to the client). The
  other 63 bits are a per-direction counter that starts at 0. For OCB
  (Offset Codebook mode, an AES mode that encrypts and authenticates
  in one pass), the 12-byte nonce is 4 zero bytes followed by these 8
  bytes, big-endian. There is no associated data.
- **Timestamps.** Two 16-bit milliseconds values, big-endian: the
  sender's clock (modulo 65536) and the last timestamp it received,
  plus how long it held it. They give the round-trip time. 0xFFFF
  means none.
- **Sizes.** A datagram is at most 1252 bytes on IPv4 (1280 minus the
  IP and UDP headers). After the nonce, timestamps, tag and fragment
  header, each datagram carries 1214 bytes of an instruction. The size
  drops to 500 only after a send fails with `EMSGSIZE`, and never goes
  back up. There is no path MTU (maximum transmission unit) discovery.
  Packets received are at most 2048 bytes (`RECEIVE_MTU`, `crypto.h`).
- **ECN.** Packets are sent marked ECN-capable (Explicit Congestion
  Notification). A congestion mark makes the receiver report a
  round-trip time 500 ms worse than it measured.
- **Key limit.** One key encrypts at most 2^47 blocks, then the
  session ends. That is far beyond any session, but the counter must
  never repeat under one key.

### Fragments and instructions

From `transportfragment.cc` and `compressor.cc`: a fragment is a
10-byte header followed by a slice of one instruction.

- Bytes 0–7: instruction id, big-endian.
- Bytes 8–9: fragment number, big-endian. Bit 15 marks the last
  fragment.

An instruction is a protobuf message (Google's binary message format),
compressed with zlib's one-shot `compress()`, then cut into fragments.
The receiver joins the fragments, runs `uncompress()`, then parses.

- The receiver joins **one instruction at a time**. A fragment with
  any other id throws away the partial one. One lost fragment loses
  the whole instruction.
- Practically every send gets a new id, because each instruction
  carries fresh random padding (`chaff`).
- Either side accepts up to 4 MiB uncompressed (`BUFFER_SIZE`,
  `compressor.h`).
- **The server aborts on some bad input.** An authenticated payload
  shorter than 10 bytes, or one whose protobuf does not parse, ends
  the mosh-server process (`fatal_assert` in `transportfragment.cc`).
  A bug in the deck's encoder kills the host session, so the encoder
  must be tested against a real server before it reaches the deck.

### Messages

All proto2, unchanged since 1.3.2. Field numbers come from
`src/protobufs`:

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

- **Receiving** (`networktransport-impl.h`). The ack in the packet is
  processed first. Then the receiver finds `old_num` in its list,
  copies that state, applies the diff, and stores the result as
  `new_num`.
  - An unknown `old_num` or an already known `new_num` is **dropped
    silently**.
  - States below `throwaway_num` are deleted.
  - The receiver's ack advances only when the new state is appended
    in order. An out-of-order insert does not move it.
  - Above 1024 held states it accepts one more, then refuses for 15 s.
  - A different `protocol_version` is an error, but not a fatal one.
- **Sending** (`transportsender-impl.h`). The sender is optimistic. It
  diffs against the newest state it sent within the retransmit
  timeout plus 100 ms, assuming that state arrived. When no sent state
  is that recent, it diffs from the acked state. It also uses the
  acked state when that diff is no longer, or is under 1000 bytes and
  at most 100 bytes longer. `throwaway_num` is the acked state. The
  sender keeps at most 32 sent states.
- **Timing** (`transportsender.h`, `network.h`). Frames are 20 to
  250 ms apart (half the smoothed round-trip time, clamped). The
  delayed ack is 100 ms. An empty heartbeat goes out every 3 s. Input
  is collected for 1 ms on the client and 8 ms on the server before
  sending. The retransmit timeout is 50 ms to 1 s.
- **Address changes** (`network.cc`). The server follows the source
  address of an authenticated packet whose sequence number is not
  older than the newest it has seen. The client moves to a new local
  port when it has neither changed port nor had a round trip succeed
  for 10 s; that gets past a lost NAT (network address translation)
  mapping. The real client keeps up to 10 old sockets open for up to
  60 s.
- **Shutdown** (`transportsender-impl.h`, `transportsender.h`). A
  side shutting down sends `new_num` = 2^64 − 1. Its shutdown is
  acknowledged when the peer acks that number. It gives up after 16
  tries or 10 s.

### State 0 and size

- The server's state 0 is a blank screen the size of its stdin
  terminal (from `TIOCGWINSZ`), or 80×24 when stdin is not a terminal
  (`mosh-server.cc`).
- The client's state 0 is a blank screen of its own size. Its first
  keystroke state carries its size (`stmclient.cc`).
- A server diff carries a `resize` instruction whenever the size
  differs from the base state, and a size change forces a full
  repaint (`completeterminal.cc`, `terminaldisplay.cc`).

### What the server's diff contains

A `hoststring` is plain VT bytes that turn screen `old_num` into
screen `new_num` (`terminaldisplay.cc`, `new_frame()`). The server
writes it for an ideal target with ECH (erase characters), BCE
(background colour erase) and a title (`Display(false)`). Every byte
below was checked against an append call in the source:

- CUP (cursor position), CR, LF, BS, EL (erase in line), ECH (only
  for more than 4 blank cells), and SGR (Select Graphic Rendition:
  attributes and colours) from the renditions. Each SGR starts with
  `0`.
- Truecolor as `38;2;r;g;b` and `48;2;r;g;b`. Not in 1.3.2 (see
  "Colours and versions").
- DECSTBM (set scroll region) plus LFs when the screen moved up, or
  CR plus LFs; then `ESC [r`.
- `?25` (cursor), `?5` (reverse video), `?2004` (bracketed paste),
  `?9` and `?1000`–`?1003` (mouse), `?1004` (focus events), `?1005`,
  `?1006`, `?1015` (mouse encodings).
- The title as `OSC 0`, or as `OSC 1` plus `OSC 2`, ended by BEL; a
  BEL for the bell; `OSC 52;c;` for the clipboard. Since 1.4.0 the
  title is cut to 256 characters, and any OSC is capped at 16 KiB.
- `OSC 8` hyperlinks, ended by ST (String Terminator, `ESC \`), sent with the renditions (master
  only, not in 1.4.0).
- A U+00A0 before a combining character that starts a cell.
- A new or resized screen starts with `ESC [r`, `ESC [0m`, `ESC [H`,
  `ESC [2J`.
- Never `?1049` or `?47`. mosh has **no alternate screen at all**; it
  does not even parse those modes. Never `?1` (DECCKM), `ESC =` or
  `ESC >` (keypad modes), `?7`, `?6`, or insert mode.
- Wide characters: the server advances 2 columns and expects the
  target to do the same, so both sides must agree on character width.
- Wrapped rows rely on deferred autowrap. The server places the cursor
  with CUP before the last character of a wrapped row, then prints the
  next row's first cell with no positioning.

The real client parses these bytes with its own copy of the server's
emulator, so client and server always agree. The deck would parse them
with tsm instead. Any place where tsm behaves differently from mosh's
emulator leaves a wrong cell that later diffs never repair, because
the server only resends cells it believes changed. tsm already has
deferred wrap, BCE, ECH, DECSTBM (which homes the cursor, as mosh's
does) and truecolor. What is not yet proven is listed under
"tsm conformance". That list must pass before the claim "the diff
feeds tsm unchanged" holds.

## How it fits the deck

### What stays

- tsm and the render path. A mosh screen is tsm cells like any other.
- vterm, the title and the bell.
- SSH, the keystore, host-key pinning and auth, now used only for
  start-up.
- The keyboard encoder `vtkeys`, with one mode change (see "Keys").

### New: the `mosh` component

It is portable code, tested on the PC first. It contains no OS
headers; the sim's UDP support goes in `idfsim`, the one host compat
layer.

| Part | What | Notes |
|---|---|---|
| `mosh_ocb` | AES-128-OCB (RFC 7253, OCB3) on PSA AES-ECB | Mbed TLS has no OCB. PSA (the Platform Security Architecture crypto API) AES-ECB is on in IDF 6's default config and runs on the ESP AES driver; `ble_presence.c` already uses it. Encrypt: XOR the offsets into the whole packet, one ECB encrypt call, XOR again. **Decrypt needs the AES decrypt direction** for full blocks (RFC 7253 §4.3), so the key is imported with both encrypt and decrypt usage. Each packet also needs 2–3 single-block encrypts (the nonce-derived offset, which can be cached for 64 nonces in a row, the last partial block, and the tag). No associated data. Test against the RFC 7253 vectors and one captured real datagram. |
| `mosh_zlib` | Inflate and deflate wrappers | Receiving: `tinfl_decompress` in the ESP32-S3 ROM (confirmed in IDF 6.0.1's `esp32s3.rom.ld`), miniz through CPM in the sim (a new dependency). Sending: keystrokes are tiny, so send zlib "stored" blocks (header, raw block, Adler-32 checksum) with no compressor. tdefl alone wants about 300 KB. |
| `mosh_pb` | Protobuf encode and decode for the table above | About 250 lines; round-trip tests against bytes from a real server. |
| `mosh_wire` | Packet seal and open, fragment header, fragment assembly | The direction bit is checked before decryption. The assembler gives each fragment number a 2010-byte slot in a caller buffer, so fragments may arrive in any order. Like mosh, it holds one instruction: a newer id drops an unfinished one. |
| `mosh_ssp` | The state ring, acks, timers, heartbeat, port hop, shutdown | The bulk of the work. Driven by a fake clock and a lossy fake link in the host suite. |
| `mosh_net` | UDP socket, one task, `select()` until the next timer | lwIP BSD sockets on the device; `idfsim` gained `sendto`, `recvfrom` and `esp_timer_get_time()`. The task waits for the next SSP timer, at most 10 ms so queued keys go out. Other tasks queue keys under a lock and read a status copy. A new local port after 10 s with no round trip, as mosh does; the old socket stays open 5 s for packets on their way. Any receive error counts as "nothing heard": Windows reports an unreachable UDP port as a reset on the next receive. |

### Screens: a snapshot ring, and vterm as a view

The client must keep every state the server may diff against. The
deck keeps them as **snapshots**, not as tsm instances. A full tsm
instance also allocates an alternate grid and a 4 KB OSC buffer, and
its control block goes in internal RAM (`tsm_calloc_hot`).

- **`tsm_save` and `tsm_load`** (new). They copy the grid, cursor,
  pending-wrap flag, SGR state, modes and scroll region out of and
  into a tsm. No scrollback and no alternate grid; mosh never uses
  either.
- **One work tsm**, owned by `mosh`, with scrollback 0. A diff whose
  base is the work tsm's current state is fed straight in. Any other
  base is loaded from the ring first. After the parse, the result is
  saved into the ring as `new_num`.
- **vterm shows a copy** (`vterm_load`, new). It copies the newest
  snapshot into vterm's tsm and marks dirty only the rows that differ.
  At 100×30 that is a 24 KB compare per frame, at most 50 frames a
  second.

Why a copy rather than feeding vterm's tsm directly, as the first
draft proposed:

- **Local changes stop mattering.** "Reset terminal" (menu and
  shortcut) calls `vterm_reset()`, which wipes vterm's tsm. If that
  tsm were the server's base state, the next diff would land on a
  blank screen and the damage would stay. With a copy, Reset just
  reloads the newest snapshot.
- **Scrollback is off for free.** The work tsm has no scrollback, and
  vterm's tsm receives copies, not scrolls.
- **Title and bell** come from the work tsm's message callback. vterm
  needs a way to take them from a tsm it does not own. Stage 2 passes
  the callbacks through `mosh_net` only; vterm takes them in stage 3. One small
  catch: a fallback diff from an older base can carry a BEL that an
  earlier state already rang, so the bell can sound twice.

**Ring size and eviction.** The server diffs either from the newest
state it sent recently, or from the last ack it received. That last
ack is the `throwaway_num` of the packet that carries the fallback
diff. It can be newer than the `throwaway_num` the deck heard last,
because a newer ack from the deck may have reached the server since.
So the fallback base is always a state the deck has named in an ack.
States pile up between acks: the deck acks every 100 ms, and frames
come every 20 ms when output is busy, so on a fast LAN (local area
network) 5 to 8 states can arrive between an ack and the server
learning of it. So:

- Pin the `throwaway_num` state, every state the deck has acked since,
  and the newest state. Evict the others (states received but never
  acked), oldest first. Acks go out every 100 ms, so few states are
  pinned at once.
- If the pinned states alone fill the ring, keep the oldest acked
  state and evict the next acked one above it. When acks get lost, the
  server's last heard ack, and so its fallback base, is most likely
  the oldest one. Evicting it (the first draft's rule) made the host
  suite drop the server's fallback diffs and lose a round trip each
  time.
- A diff whose base is gone is dropped, as mosh does. mosh then sends
  no ack until the next in-order state or the 3 s heartbeat
  (`networktransport-impl.h`). If the deck's last ack was lost, every
  diff would be dropped until that heartbeat. So **the deck acks at
  once when it drops a diff for a missing base**. The server's front
  then moves to the deck's newest state within one round trip.
- A ring of 1 also works, but every loss then costs at least a round
  trip.

Measured in the host suite (`test_ssp`: 20% loss, 5% duplicates,
30–150 ms delay with reordering, 60 s): ring 16 never evicts an acked
state and never drops a diff whose base the server could still use.
Ring 4 evicts under that load and drops 2 to 9 such diffs a run. Every
run converges on the server's screen. A live run against mosh-server
1.3.2 through a relay with 25% loss each way, ring 4: 89 states, 2
missing bases, screen correct.

At 100×30 with 8-byte cells a snapshot is 24,000 bytes, so the ring is
about 96 KB of PSRAM.

### Size is fixed

tsm has no resize, and the deck's grid is fixed at boot by the font:
100×30, 80×24 or 66×20. So:

- The start-up exec channel requests a PTY **at the deck's grid
  size**. The server's state 0 then matches the deck's, and the first
  diff carries no resize. Without a PTY the server starts at 80×24.
  Its first diff could then describe an 80×24 screen before it has
  seen the deck's size, which the deck cannot show.
- The client still sends its size in its first state, as the real
  client does.
- A `resize` instruction from the server for any size other than the
  deck's grid ends the session with a protocol error.

### A transport interface in the session code

The ssh-to-vterm link is already clean: `ssh_client` hands output to
a byte sink (`ssh_sink_t`), and `ssh_session.c` wires that sink to
`vterm_feed()`. ARCHITECTURE.md marks the edge as sound. What remains
is the other direction. The app calls `ssh_client_*` directly:

- `ssh_client_send()` in `app_connect.c` (keys);
- `ssh_client_is_connected()` in `app_status.c`, `app_notes.c` and
  `app_menu.c`;
- `ssh_client_request_redraw()` in `app_shortcut.c` and
  `app_menu_defs.c`.

So:

- A small interface with send, is-connected, request-redraw, resize,
  poll and end. It has two backends, `ssh_client` and `mosh`.
- **Request-redraw under mosh: a no-op.** SSH's trick (a size one
  column narrower, then the real size, so the host program gets two
  SIGWINCH signals) does not carry over. Since 1.4.0 the server
  applies only the last of several resizes that arrive together
  (`mosh-server.cc`, commit c3a2756), so the pair can collapse into
  one resize to the real size, which changes nothing. Before that
  commit it applied the first one instead, so on 1.3.2 the pair can
  collapse to the narrow size. Whenever the narrow size lands, the
  server sends a screen the deck cannot show. Reset reloads the
  screen from the newest snapshot instead; see "What changes for the
  person" for what that cannot fix.
- `ssh_session` keeps the policy (arm, retry, key material, host-key
  prompts) and gains a mosh path: connect with SSH, run the start-up
  command on an exec channel with a PTY, parse `MOSH CONNECT`, close
  SSH, start `mosh`. This needs a "run a command and capture its
  output" call in `ssh_client`, next to the shell channel.
- **Send UDP to the SSH socket's peer address** (`getpeername`). Do
  not resolve the host name again. SSH is IPv4 only today
  (`AF_INET`), so mosh is too.
- **Wi-Fi power saving.** `ssh_client` turns modem sleep off while
  connected and back on at disconnect
  (`CONFIG_SSH_WIFI_PS_NONE`). Mosh closes SSH right after start-up,
  so `mosh` must keep power saving off for its own session, or every
  key echo waits for the access point's beacon.

**Built (stage 3).** The app calls only `ssh_session_*`: send,
is-connected, request-redraw, end, eof, last-error and fingerprint.
No app file includes `ssh_client.h` now. There is no resize: the size
is fixed. `ssh_session.c` holds both paths:

- `ssh_client` gained an exec mode (`exec_cmd` in `ssh_config_t`). It
  runs one command on a channel with a PTY at the grid size and hands
  each output line to a callback. It stops at EOF, or 3 s after the
  callback reports success, so `mosh-server` can detach. Then it closes
  SSH. The peer address comes from the connected `addrinfo`, which is
  what `getpeername` would return.
- `mosh_start` builds the command line and scans the lines. A line
  that starts with `MOSH CONNECT ` never reaches the error page's tail:
  it may hold the key. The scan state is wiped after use.
- The session reports CONNECTED only once the first server state
  arrives. So the 5 s firewall failure lands on the connect page, not
  in the terminal. Cancel works in that window too.
- Start-up errors are final: no retry, even with auto-reconnect on. A
  mosh session never gives "dropped, retrying".
- A user end sends the shutdown and parks the session. `ssh_session_service()`,
  on every app tick, frees it when its task is over. A new connect
  stops a session still draining.
- Reset republishes the newest snapshot (`mosh_net_republish()`).
- `ssh_client_radio_hold()` keeps power saving off while a mosh
  session is up.
- The `mosh` task's stack is in PSRAM, like `ssh_read`'s. It parks
  when done, and `mosh_net_free()` deletes it from outside: a static
  task that deletes itself leaves its task control block (TCB) to the
  idle task.

### Start-up errors

Each needs its own message:

| What the deck sees | Meaning |
|---|---|
| Exit status 127, or "command not found" | `mosh-server` not installed or not on `PATH` |
| "needs a UTF-8 native locale" | No UTF-8 locale on the host; try another `-l` value |
| A malformed `MOSH CONNECT` line | Protocol error; stop |
| No `MOSH CONNECT` line before EOF | Show the last lines the channel printed |
| `MOSH CONNECT`, then nothing over UDP for about 5 s | A firewall blocks the UDP range. Offer plain SSH. The server exits on its own 60 s after start. |
| `MOSH CONNECT`, then a first state the deck refuses | The refusal's own reason (size mismatch, protocol version), not the firewall text |

### Session states

Mosh does not drop; it goes quiet. "Dropped, retrying" does not apply.

- New state: **silent**, meaning nothing heard for longer than the 3 s
  heartbeat plus a margin. The NET chip shows how long ago the server
  was last heard.
- The session ends on three events: the user ends it (send the
  shutdown instruction, retried up to 16 times or 10 s), the server
  shuts down (the remote shell exited; the deck acks it and shows
  "session ended", not "dropped"), or a key or protocol error.
- After a Wi-Fi reconnect, open a fresh UDP socket. The server follows
  the new address. Do not wait for the 10 s port-hop timer.
- **Sockets.** lwIP allows 10 sockets in all (`LWIP_MAX_SOCKETS`). The
  real client's 10 old sockets kept for 60 s would use them all up.
  Keep at most one old socket, for a short time.
- **Typing while silent.** Keys pile up in the keystroke log and all
  reach the host when the link returns, as with the real client. Cap
  the unacked log (for example 4 KB). A key held on auto-repeat during
  a long outage must not grow it without limit. Over the cap, drop
  keys and say so.
- A reboot cannot resume the session. The key and the screens live in
  RAM only, and the counter must never repeat under one key. The
  server is left behind until `MOSH_SERVER_NETWORK_TMOUT` runs out,
  or forever if it is not set.
- **Lock.** A live session already holds the deck open: the idle lock
  and the lock shortcut do not fire while the session screen is up
  (`session_guard.c`, `app_shortcut.c`). The menu's "Lock deck" item
  (Keystore menu) still works in a session. It locks the keystore,
  wipes credentials and opens the code pad, and calls no disconnect.
  Mosh follows the same rules.
  The mosh key stays in RAM behind a lock screen, as libssh2's session
  keys do today. Unlike an SSH reconnect, mosh needs no credentials to
  come back, so a wipe of credentials does not end it.

### Profiles

New keys per host profile:

- `transport = ssh | mosh`. Default `ssh`.
- The start-up command, so a host with `mosh-server` outside `PATH`
  works. Default `mosh-server`.
- The locale sent with `-l`. Default `LANG=en_US.UTF-8`.
- The UDP port range. Default: the server's own range.
- The orphan timeout, sent as `MOSH_SERVER_NETWORK_TMOUT`. Default
  1 day; 0 means never, as mosh does on its own.
- Truecolor on or off (see "Colours and versions"). Default off.
- Local echo on or off (see "What changes for the person"). Default
  off.

Both settings go in through `env` at the front of the start-up
command, so they need nothing from sshd's `AcceptEnv`:

```
env MOSH_SERVER_NETWORK_TMOUT=86400 [COLORTERM=truecolor] mosh-server new -c 256 -s -l LANG=... -- ...
```

**Why a day.** A deck reboot, a flat battery or a forgotten session
always leaves the server behind, because the key lives only in RAM.
Without a timeout each one waits forever, holding a shell and a UDP
port. The clock runs only while the deck is silent; the 3 s
heartbeats reset it. So a day covers a night off Wi-Fi with the
session still there in the morning, and still clears a lost session
by the next day.

**Cost.** The 20 profiles sit in internal RAM (`app.profiles`, plus
the session snapshot and the editor draft). A 64-byte command, a
32-byte locale and a few numbers come to about 110 bytes per profile,
over 2 KB of scarce internal RAM in all. Store the mosh keys in a
separate PSRAM table, or load them only for the active profile.

**Built (stage 3).** Only `transport` joins `conn_profile_t`, in a
padding byte. The other keys stay in the profile's own
`profiles.ini` section, and the connect reads them with
`storage_kv_load()`. So only the active profile's copy is ever in RAM.
`profiles_write()` copies the keys it does not own from the old file,
so a save from the editor keeps them; it drops comment lines, as
before. The copy matches by section name, so a rename in the editor
passes the old name (`storage_save_profiles_renamed()`) and the keys
move with the profile. The editor has a **Via** switch (ssh,
mosh); the rest are hand-edited for now.

Stage 6 adds `mosh_predict` to `conn_profile_t` in the next padding
byte (`mosh_echo`), since the editor and the import page set it. The
editor shows an **Echo** control (off, adaptive, always) on a mosh
host, beside Command. The import page has **Connection** (SSH, mosh) and, for mosh,
**Local echo**. Before, an import over a mosh host saved it as ssh.

| Key | Default |
|---|---|
| `transport` | `ssh`; written only as `transport=mosh` |
| `mosh_command` | `mosh-server` |
| `mosh_locale` | `LANG=en_US.UTF-8` |
| `mosh_port_lo`, `mosh_port_hi` | 0: the server's own range |
| `mosh_orphan_s` | 86400; 0 = never |
| `mosh_truecolor` | 0 |
| `mosh_predict` | `off`; or `adaptive`, `always` (see "Local echo") |
| `command` | none: the login shell. Not a mosh key: it is what the session runs, over either transport (see "A cheaper alternative"). `mosh_command` is the server program |

The start-up command refuses a
command or locale with a quote or a control character; it quotes the
locale for the shell.

### Keys

A mosh client puts its terminal in application cursor-key mode at
start (`terminaldisplay.cc`, `Display::open()`). Nothing about this
goes over the wire. The server rewrites `ESC O A`–`D` to `ESC [ A`–`D`
when the host program did not ask for application mode
(`terminaluserinput.cc`), using its own emulator's mode. A diff never
carries `?1h`.

So in mosh mode, feed `ESC [?1h` into the work tsm at session start.
No diff ever changes it, so every snapshot carries it, and
`vterm_load` copies it into the view, where `vtkeys` reads it
(`vterm_app_cursor_keys()`). `vtkeys` then sends SS3 for unmodified arrows, and the
server fixes them as needed. Modified arrows (always CSI) and F1–F4
(always SS3) pass through unchanged.

Also in mosh mode:

- **Keypad mode never arrives.** mosh does not support `ESC =`, so the
  keypad always sends plain digits.
- **The kitty keyboard protocol never turns on.** mosh ignores the
  push and query sequences, so tsm never sees them and `vtkeys` stays
  on the legacy encoding. Programs that ask fall back on their own,
  because mosh answers the device-attributes query they send next.

### Local echo

Local echo shows a typed character before the server echoes it. mosh
calls this prediction. The deck's engine is `mosh_predict`. It is new
code. Its rules and thresholds follow mosh's client, learnt by reading
mosh's source. It copies no mosh code.

- **What it models.** A printable one-column character goes in at the
  cursor and shifts the rest of the line right, as a shell's line
  editor does. DEL deletes left of the cursor and pulls the line in.
  Left and right arrows move the cursor, in either cursor-key mode.
  Enter moves to the start of the next line. Any other key ends the
  model for now: control keys, other escape sequences, keys with
  modifiers, and wide characters.
- **How a guess is judged.** Each guess holds the number of the state
  its key goes out in. Each server state carries an echo ack: the
  newest client state that the server applied at least 50 ms earlier.
  When the echo ack reaches a guess's state, the screen judges it. The
  same character in that cell confirms the guess. Another character
  makes it wrong.
- **Epochs keep secrets hidden.** Enter, and any key the engine cannot
  model, start a new epoch. A guess stays hidden until the server
  confirms a guess of its epoch. At a password prompt the first guess
  turns out wrong, and the whole epoch goes. So text typed there never
  shows. A wrong guess in a proven epoch clears every guess.
- **When guesses show.** The profile key `mosh_predict` picks the mode.
  `off` is the default. `always` shows guesses on any link, still
  behind the epoch rule. `adaptive` is mosh's own default. It shows
  guesses while the send interval is over 30 ms. The send interval is
  half the smoothed round trip, from 20 to 250 ms. It also shows any
  guess that waits longer than 250 ms. It stops when the interval falls
  to 20 ms and no guess waits. Guesses are underlined while the interval
  is over 80 ms, down to 50 ms, and after a guess waits 5 s.
- **Drawing.** The mosh task copies the newest snapshot and draws the
  guesses on the copy (`tsm_snap_cells`, `tsm_snap_set_cursor`). vterm
  loads the copy as it loads any screen. A new screen, new keys, and a
  50 ms clock while a guess waits judge the guesses again and redraw.
- **Memory.** Only with local echo on: a second snapshot (about 24 KB
  at 100x30) and guesses for 4 rows (about 19 KB), both in PSRAM.

### vterm replies

mosh-server's emulator answers DA (Device Attributes, `\033[?62c`),
secondary DA, and DSR (Device Status Report) 5 and 6 itself, and a diff never contains a query. Turn off the vterm
response callback in mosh mode.

### tsm conformance

These are where tsm must behave exactly like mosh's emulator. Stage 2
replays recorded diffs through tsm and compares the final screen with
the host's (run a full-screen program inside tmux on the host and
compare with `tmux capture-pane -e`):

- deferred wrap at the last column, including the forced-CUP case;
- BCE on EL, ECH and rows scrolled in by DECSTBM plus LF. mosh fills
  erased cells with the background colour only; tsm also keeps the
  current foreground, which is not visible on a blank cell;
- the full SGR set mosh writes, including `0` at the start of each;
- wide characters at the right margin. Widths must match the host's
  C library. tsm follows glibc's rules at a pinned Unicode version
  (`tools/gen_wcwidth.py`); a host on another Unicode version will
  disagree on some emoji, as the real mosh client does too. Characters
  above U+FFFF keep their width in tsm (shown as U+FFFD);
- the U+00A0 plus combining character prefix;
- an `OSC 52` or `OSC 8` longer than tsm's 256-byte OSC buffer must be
  swallowed, not printed;
- `?1004`, `?9` and `?1005`/`?1015` must be ignored cleanly.

**Result (stage 2; mosh-server 1.3.2, tmux 3.0a, 100×30).**
`tests/mosh/capture/conformance/` draws each case above in a tmux pane
under mosh-server. `conf_cmp` compares the deck's last screen with
`tmux capture-pane -e`, cell by cell. `dg_dump` decodes the logged
datagrams, which shows what each diff really carried. tmux sits between
the cases and mosh-server, so not every case reaches a diff:

| Case | Status |
|---|---|
| Deferred wrap, including the forced-CUP rows | Replayed, matches |
| BCE on EL and ECH | Replayed, matches |
| Rows scrolled in | Replayed in the CR plus LF form, matches. mosh sends `ESC [0m` before the LFs and then paints the new rows with EL, so BCE on the scroll itself is not needed. The DECSTBM form never appeared. |
| SGR set | Replayed, matches except as listed below |
| Wide characters at the right margin | Replayed, matches |
| U+00A0 plus combining prefix | Not replayed (tmux drops a mark with no base). Unit test in `tests/tsm` (`test_mosh_diff_constructs`). |
| Long `OSC 52` and `OSC 8` | Not replayed (tmux keeps them; 1.3.2 sends neither). Same unit test. |
| `?1004`, `?1005`, `?1015` | Replayed (the reset forms), nothing drawn. `?9` and the set forms: same unit test. |

`vi` with syntax colours, `less`, a coloured `ls -la` and a full-screen
scroll with a background colour all match with no difference. Cells in
the SGR rows differ for these reasons, and none of them is tsm:

- **Faint (SGR 2).** mosh's emulator has no faint attribute, on master
  too (`terminalframebuffer.cc`, `set_rendition`). No mosh client shows
  it.
- **Truecolor on 1.3.2.** The server reads `38;2;r;g;b` as separate
  attributes, as "Colours and versions" says. The deck's colours are
  consistent with that reading. Truecolor against a 1.4.0 server is not
  checked yet.
- **Bright background (SGR 101).** tmux 3.0a's capture drops it; the
  deck shows it.
- **Italic** arrives as inverse when tmux's own terminal is `screen`:
  tmux makes that change before mosh-server sees it.

## What changes for the person

- **No alternate screen.** mosh has none. When vim or less exits, its
  last screen stays until the shell draws over it, instead of the
  previous shell screen coming back. A program that clears the screen
  on exit with its own background set (btop does) leaves that colour
  in every empty cell. Ctrl+L or `clear` repaints the screen. Seen on
  the deck in stage 6. A copy of btop's exit in the sim gives the same
  screen with local echo on or off.
- **Reset cannot repair a wrong screen.** If tsm ever disagrees with
  mosh's emulator, the wrong cells are already in the snapshots, so
  reloading them shows the same thing. Only a full repaint from the
  server fixes them, and the server sends one only on a size change,
  which the fixed grid rules out. The cells heal when the host program
  redraws them (for example Ctrl-L in a shell, or quitting and
  restarting a full-screen program). This is why the tsm conformance
  list matters.
- **Scrollback: off in mosh mode.** The diff scrolls only when the
  server's screen moved, and busy output skips frames. Rows fed to
  scrollback would be partial and mixed with full-screen programs.
  This is a known mosh limitation.
- **Notifications and program status: gone.** mosh-server keeps only
  OSC 0, 1, 2, `52;c` and (master) 8 (`terminalfunctions.cc`). OSC 9,
  OSC 777, OSC 7 and the deck's OSC 7501 are dropped. The title
  (cut to 256 characters) and the bell still arrive.
- **Colon-form SGR is dropped.** mosh understands only `38;2;r;g;b`.
  A program that writes `38:2::r:g:b` loses that whole SGR.
- **?2026 synchronized output: not needed.** Every mosh frame arrives
  whole.
- **Host setup.** The host needs `mosh-server` installed, and its
  firewall must let the UDP range in.
- **Local echo.** Mosh's prediction (showing typed characters before
  the server confirms them) is client-side only. The server already
  supports it through EchoAck. It is the last stage of the plan, and
  it can be switched on or off per profile.

### Colours and versions

- **mosh 1.4.0 and later** pass 24-bit colour through unchanged,
  whatever `-c` says. mosh never sets `COLORTERM`, so programs will
  not use truecolor unless told to. The deck can run the start-up
  command as `env COLORTERM=truecolor mosh-server new ...`
  (`env`, because a bare `VAR=value` prefix fails in csh).
  mosh-server keeps its environment for the shell.
- **mosh 1.3.2** (still the packaged version on some older
  long-term-support distributions; check with `mosh-server --version`)
  has no truecolor. It reads
  `38;2;r;g;b` as separate attributes, so 1 becomes bold, 4 underline,
  7 reverse and so on. Never set `COLORTERM` for a 1.3.2 host. 1.3.2
  also lacks OSC 52 and the 256-character title cap.
- Transport, crypto, protobufs and every timer and size are identical
  in 1.3.2, 1.4.0 and master.

So truecolor is a profile switch, off by default. The start-up banner
names the server version (`mosh-server (mosh 1.4.0)`), so the deck can
say when the switch is wrong for a host.

## Memory and tasks

| Item | Pool | Size |
|---|---|---|
| Snapshot ring (4 × 100×30) | PSRAM | ~96 KB |
| Work tsm (no scrollback) | PSRAM, control block internal | ~52 KB PSRAM (grid, unused alternate grid, OSC buffer) plus `sizeof(tsm_t)` internal; measure |
| Joined compressed instruction | PSRAM | capped at 256 KB |
| Inflate output | PSRAM | capped at 256 KB (see below) |
| tinfl state | PSRAM | ~11 KB |
| Packet buffer | PSRAM | 2 KB |
| Mosh task stack | PSRAM, as `ssh_read_task` | 16 KB; about 3.6 KB used |
| UDP sockets, task control block | internal | in the 6 KB below |

Measured on the deck (stage 4): a session takes about 6 KB of
internal RAM and 750 KB of PSRAM, the preallocated caps above. Free
internal RAM goes from about 57 KB to 51 KB while a session runs, and
all of it comes back when the session ends or fails to start.

**The inflate cap.** The server will send up to 4 MiB. One diff is
bounded by one screen: about 50 bytes per cell when every cell
changes colour and attributes, so about 150 KB for 3,000 cells. A
clipboard of up to 16 KiB and the title come on top, and so do OSC 8
hyperlinks on master. A diff over the cap must **end the session with
an error**, never be dropped quietly. The deck could not apply or ack
that state, so the server would resend it forever and the session
would hang with no message.

**Bursts and the receive queue.** The server sends all fragments of
an instruction back to back. lwIP queues at most 6 datagrams per UDP
socket (`LWIP_UDP_RECVMBOX_SIZE=6`, the default). Wi-Fi has 3 static
and 16 dynamic receive buffers. A typical full repaint compresses to a
few KB, 2 to 5 datagrams. A screen of varied colour can need many
more. If the mosh task does not drain fast enough, the extra fragments
are dropped, the whole instruction is lost, and the resend can fail
the same way. On the deck this happened: 20 full-colour frames at
0.5 s sent 4,761 datagrams and only 1,180 arrived, so 7 states got
through. Stage 4 raised the UDP queue and the Wi-Fi dynamic receive
buffers to 64 each and the mosh task priority to 6. The same run then
lost nothing: 386 of 386 datagrams, 28 states. Wi-Fi and lwIP take
these buffers from PSRAM first, and free internal RAM did not change.

The libssh2 session, including its 256 KB receive window, is freed
after start-up. So a mosh session should use less memory than an SSH
session, except during start-up, which holds both for about a second.

The mosh task runs on core 0, where `ssh_read_task` runs today. The
work tsm is private to it and needs no lock. `vterm_load` copies into
the view under vterm's lock. Keys queue
from the main task, as `ssh_txbuf` does now.

CPU cost is small next to SSH: one OCB pass over at most 2 KB per
packet on the AES hardware, an inflate of a few KB, and a tsm parse.

## Security

- The key arrives over the pinned SSH channel, goes into a volatile
  PSA key, and is wiped from the text buffer at once. It is never
  written to storage.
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

## A cheaper alternative

SSH auto-reconnect plus `tmux new -A -s deck` as the remote command
keeps the host session across a drop, with no new protocol.
Auto-reconnect already exists (`auto_reconnect` in the session
policy). It costs a full SSH handshake on every drop and gives no
roaming within a live session. If the goal is only "survive Wi-Fi
blips", this may be enough. Ruled 2026-12-04: kept for later; it does
not block the mosh stages.

**Built (2026-12-06).** The per-profile key `command=` (at most 127
characters, one line). Like the `mosh_*` keys it stays in the
profile's `profiles.ini` section, out of `conn_profile_t`. The connect
reads it with `storage_profile_command()` on every try, so a reconnect
runs it again. The host form has a **Command** entry. The From PC /
From phone page has a **Command** field. Both save it with
`storage_save_profile_edit()`, which rewrites that one key and copies
the rest.

The host form went to five rows to make room; the 66x20 grid holds
five, and the form is the same on every font. Sign-in became one
control that steps password, each stored key, password (the Key row
went). Local echo became one stepping control, **Echo**, right of
Command on a mosh host (its three chips did not fit the 26-cell column
at 12x24). Rows: Name | User, Host | Port, Sign-in | Via,
Password | Show, Command | Echo.

- Over SSH the deck sends an exec request for it in place of the shell
  request, on the same PTY. sshd runs it with the user's shell `-c`.
- Over mosh it goes after `--` as `"$SHELL" -c 'COMMAND'`, with each
  `'` written as `'\''` (`mosh_start_cmd`, `run`). mosh-server execs
  the words after `--` with no shell, so the wrapper gives both
  transports the same rules for pipes, `;` and quotes.
- A clean end over SSH with a non-zero exit status shows "NO CARRIER -
  command exit N" (`ssh_session_command_exit()`). 127 is the shell's
  "not found".
- e2e cases `cmd`, `cmd-fail`, `mosh-cmd`, `tmux` (a second connect
  finds the first one's shell variable) and `tmux-drop` (a killed sshd,
  auto-reconnect, the same tmux session).

## Stages

Each stage is one pull request and leaves the deck usable.

1. **Crypto and codec.** `mosh_ocb`, `mosh_zlib`, `mosh_pb` and
   `mosh_wire`, with a host suite (`tests/mosh`): RFC 7253 vectors,
   zlib round-trips, protobuf bytes from Google's runtime, and a
   recorded real mosh 1.3.2 session. Every datagram of that session
   opens, re-seals to the same bytes, and decodes; one instruction
   spans 9 fragments. No UI.
2. **SSP in the sim.** `mosh_ssp`, `mosh_net`, `tsm_save`/`tsm_load`
   and `vterm_load`. A debug path in the sim takes the port and key
   from the command line, from a `mosh-server new` started by hand.
   Host tests drive the ring through loss, reordering, and lost acks
   with a working downstream. The tsm conformance replay runs here.
   Done: everything above, plus `mosh_live` and `conf_cmp` for live
   runs (`DEVELOPMENT.md`, "mosh against a real server"). Title and
   bell forwarding into vterm moved to stage 3.
3. **Start-up and the transport switch.** The exec channel and the
   `MOSH CONNECT` parser, the start-up errors, the transport interface
   in `ssh_session` and `app_connect`, the profile keys, application
   cursor mode, Reset and request-redraw under mosh. End to end in the
   sim.
   Done: everything above (see "Built (stage 3)" under "A transport
   interface" and "Profiles"), plus title and bell forwarding, the
   Wi-Fi rejoin reopen, and the editor's **Via** switch. The silent
   state shows as a toast for now; the NET chip stays with stage 5.
   `tests/mosh/e2e.py` drives the headless sim through a real sshd
   and mosh-server 1.3.2: a session with a login shell, typing, Reset,
   a remote `exit`, a user end, a cancel during start-up, a 300-line
   login script, and each start-up error. It also checks the Up key in
   application cursor mode, a title, a Wi-Fi rejoin (new socket) and a
   frozen server (the toast, then recovery). No `mosh-server` stays
   behind. The device build passes but nothing ran on the deck.
   A bell rings once per server state: a diff rebuilt from an older
   base carries the bell again, so `mosh_ssp` counts bells per state
   and rings when the count differs from the newest state's. This is
   the mosh client's rule.
4. **On the deck.** lwIP socket, task, Wi-Fi power saving, memory
   measured, receive-queue drops measured. Tests: Wi-Fi off and on, an
   IP change, a long outage, typing during an outage, and the
   shutdown path.
   Done, against mosh-server 1.3.2 through a LAN bridge that can drop
   or lose UDP on command (`tests/mosh/capture/bridge.py`):
   - Memory and the receive queue: see "Memory and tasks".
   - Timing, logged every 10 s and at the end: a state takes 3 ms on
     average to apply (7 ms worst) and 1.3 ms to show. A key reaches
     the screen in 50 to 85 ms on average, mostly the Wi-Fi round
     trip (28 to 70 ms) and the server's output pacing. Keys wake the
     task through a loopback socket, which cut their queue wait from
     about 10 ms to 2 ms.
   - Fast output: btop at a 100 ms refresh runs smoother than over
     SSH. At 20 frames a second the deck applies about 36 of 60
     frames and still ends on the right screen.
   - Short drop-outs: blackouts of 0.5 to 3 s recover with the first
     datagram after the link returns. Random loss of 5, 10 and 20 %
     both ways kept the screen updating with no states missed.
   - Long outages: past 10 s the deck changes port every 10 s, and the
     server follows when the link returns, also after 3 minutes.
   - Power saving is off while a session runs and back on after.
   - The shutdown path: a user end, a remote `exit`, and a start-up
     that gets no UDP reply all end clean and free the session.
   - Not run, by choice: Wi-Fi off and on, and an IP change. The sim
     covers the rejoin path.
   - Fixed: a wait of a few ms became 0 ticks at the deck's 100 Hz
     tick, so a failed start-up kept the whole session (750 KB).
   - The deck's USB serial input could not type into a session in
     this setup; keys came from the BLE keyboard.
5. **Status.** The silent state, last-heard time on the NET chip, and
   the end-of-session toasts.
   Done:
   - In a session the bar is hidden, so a toast carries the silent
     state: "no reply for N s - keys are kept". It counts up each
     second and gives way to any other toast. When the server is
     heard again, "server back after N s" replaces it.
   - On any screen with the bar, the NET chip adds the time since the
     server was last heard, in amber (`8s`, `4m`, `2h`). It only shows
     while Wi-Fi is up, and the chip's own state never changes, so a
     silent server announces no Wi-Fi loss.
   - Losing Wi-Fi in a session says "wifi disconnected - mosh keeps the
     session".
   - Keys over the queue cap: one toast, "typing buffer full - keys
     dropped", during a silence or at once after a gap too short to
     count as one.
   - A remote `exit` ends with "session ended (mm:ss)", without the
     bell or the static of a drop. Errors keep "NO CARRIER" and the
     reason.
   - A user end that the server never acks (16 tries or 10 s) leaves
     the server running. A toast then names the host and the server's
     own timeout: "mosh-server not reached, quits in 24 h".
   - Fixed: a session that ended while the menu or the notes list
     covered it was never freed. Its memory and the radio hold stayed
     until the next connect, and the end message was wrong.
   - `tests/mosh/e2e.py` checks the end text, the silence and recovery
     toasts, a server left running, and an end under the menu.
6. **Local echo prediction**, behind its per-profile switch.
   Done (see "Local echo"): `mosh_predict`, the echo ack in `mosh_ssp`,
   snapshot cell access in tsm, and drawing in the mosh task. Host
   tests cover a guess shown after one echo, a wrong guess, a prompt
   that does not echo, DEL, arrows, insert, the adaptive and underline
   rules, and UTF-8. `tests/mosh/e2e.py` freezes the server after one
   echoed key: the typed text still shows, and it does not without
   local echo. A `read -s` prompt never shows the typed text. The
   editor's Echo control and the import page's Connection and Local
   echo fields set it; `editor-echo` in `tools/sim_regress.py` covers
   the editor. The import page has no host test.
7. **Fuzzing** (later, user request 2026-12-04). libFuzzer targets with
   AddressSanitizer, as `tests/tsm/fuzz` has, for every parser that
   takes bytes from the network or the server: the datagram open and
   fragment assembler, inflate, the protobuf instruction and diff
   readers, the start-up output parser, and `mosh_ssp_recv` as a whole
   with a fixed key. The seed corpus comes from the recorded sessions.
   Done (`tests/mosh/fuzz/README.md`): five targets, `fuzz_wire`,
   `fuzz_inflate`, `fuzz_pb`, `fuzz_start` and `fuzz_ssp`. The ssp
   target also runs local echo on each screen, and it opens and decodes
   every datagram the client sends. It uses the recorded session's key,
   so its seeds pass the tag check: the session replays to 7 applied
   states and a clean server close. `fuzz_seeds` writes the corpus from
   that session and from made-up cases. CTest replays the corpus.
   First campaign, 10 minutes per target with MSVC ASan: about 45
   million inputs and no failure. The ssp target ran 316 thousand inputs
   at about 500 a second, and its coverage was still growing.
   Second campaign, Clang 21 with ASan and UBSan, 30 minutes per target
   from the first campaign's corpus: about 179 million inputs, no
   failure and no UBSan report. Wire, inflate, pb and start found no new
   edges, so their parsers look fully explored. The ssp target grew
   from 4791 to 4840 edges over 548 thousand inputs.

## Decisions

Settled by the recheck (2026-12-04):

- *A lock with a live mosh session?* Keep it running. A live session
  already holds the deck open today, and the lock never ends an SSH
  session.
- *24-bit colour with `-c 256`?* `-c` does not gate colour. 1.4.0 and
  later pass it through; 1.3.2 garbles it. tsm's RGB565 path already
  takes `38;2`. Handled by the truecolor profile switch.

Ruled by the owner (2026-12-04):

- *Orphan timeout default?* Left to the proposal: 1 day, per profile
  (see "Profiles").
- *tmux plus auto-reconnect first?* Later; not a blocker.
- *Local echo prediction?* Build it, switchable per profile.
- *Resync for a screen that went wrong?* Accept "the host program
  redraws it". The grid size is fixed, so no size round trip.

No open questions remain.
