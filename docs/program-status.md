# Program status: what the remote program is doing, at a glance

> **Status: PROPOSED 2026-12-02. Nothing here is built.** The owner
> settled the shape and the open questions the same day: see
> "Decisions" at the end.
> The numbers are defaults for a first build and none has been
> play-tested.

**Purpose:** a remote program can tell the terminal what state it is
in: working with 40% done, waiting for your approval, finished, or
failed. The deck shows this as a thin progress bar along the top edge
and a small "island" at the top of the screen. A swipe down from the
top opens a full status page.

Status is **not** a notification, and this module is separate from the
notification work in [host-messages.md](host-messages.md):

| | Notification | Status |
|---|---|---|
| Is | An event: something happened | A state: something is so, now |
| Arrives | Once | As reports, each one replacing the last |
| Ends | On a timer, or when dismissed | When the program moves on, at the next prompt, or when you have seen it |
| History | Yes | No |

The status protocol's own specification makes the same split. It calls
notifications "the wrong model" for this state.

Acronyms: OSC is Operating System Command, the escape string a remote
program sends (`ESC ]`, a number, `;`, text, then `ESC \` or BEL). ISR
is the interrupt service routine that draws the panel line by line.
PSRAM is the external pseudo-static RAM. DRAM here means the internal
RAM, which is scarce. PTY is the pseudo-terminal on the host.

---

## The sequences

### OSC 7501: Program Status Protocol

Revision 0.4 (2026-10-10), from Superlogical's Rex terminal. kitty
supports it since 0.50.0.

```
OSC 7501 ; state=working:app=rsync:progress=40 ST
OSC 7501 ; state=blocked:kind=permission:app=claude-code:msg=<base64> ST
OSC 7501 ; state=clear ST
```

- **Grammar.** Pairs `key=value` joined by `:`. A key is `[a-z]+`. A
  value is `[A-Za-z0-9_.,+/=-]*`. Free text (`title`, `msg`) is base64
  of UTF-8. The whole sequence is at most 4096 bytes.
- **Keys:**

| Key | Meaning |
|---|---|
| `state` | Required: `idle`, `working`, `blocked`, `done`, `error`, or `clear` (removes the record and everything under it, and with no `id` removes all records) |
| `id` | Record path, segments joined by `/`, at most 128 bytes and 8 levels. Absent means the root record. |
| `kind` | With `blocked` only: `permission`, `question` or `auth` |
| `progress` | 0 to 100, with `working` or `blocked`. Absent means no percent is known. |
| `app` | Program identifier, `[A-Za-z0-9_.+-]{1,32}`. A child record inherits its parent's. |
| `title` | Short label, base64, at most 192 bytes decoded |
| `msg` | One line of text, base64, at most 2048 bytes decoded |

- **Records.** One record per `id`. A report replaces its record
  entirely, so a key left out is cleared. A terminal must hold at
  least 64 records and drops the least recently updated when full.
- **Rejects.** A report is dropped whole if it has a missing or unknown
  `state`, a malformed `id`, bad base64, a control character in the
  decoded text, or a sequence over a size limit. A pair with a bad key,
  no `=`, or a byte outside the value set is skipped like an unknown
  key, except an `id` pair: a broken `id` drops the report, so it never
  lands on the root record. Unknown keys are ignored. If a key is
  repeated, its last value wins.
- **Query.** `OSC 7501 ; ? ST`. The deck answers with one fixed
  string that echoes nothing from the remote:
  `OSC 7501 ; ? : states=idle,working,done,blocked,error : kinds=permission,question,auth ST`.
  The deck announces itself as `xterm-256color`, so asking is the only
  way a tool can find support. This is the one exception to "the deck
  answers no support query" in [host-messages.md](host-messages.md).

### OSC 9;4: the older progress report

ConEmu's progress report, `OSC 9 ; 4 ; state ; percent`, which many
tools already send. The deck drops it today on purpose
([host-messages.md](host-messages.md)). This module maps it onto the
**root record**, as the 7501 specification allows:

| 9;4 state | Meaning | Root record |
|---|---|---|
| 0 | No progress | `clear` |
| 1 | Percent | `working`, `progress=N` |
| 2 | Error | `error`, the percent kept for the bar |
| 3 | Busy, no percent | `working`, no percent |
| 4 | Paused | `working`, `progress=N`, plus a deck-only *paused* flag |

7501 has no "paused" state, and `blocked` would be wrong: blocked means
"needs you". Once any real 7501 report arrives, the deck stops mapping
9;4 until the next full reset, as the specification asks. A mapped
record has no lifetime rule of its own, so it also ends after 60 s
without a report, the value the owner chose for the earlier progress
idea in [notice-stack.md](notice-stack.md).

### OSC 133;A: the prompt marker

Shell integration sends `OSC 133 ; A` when a new prompt starts. The
deck reads it only as a lifetime signal; see "Lifetimes" below. fish
sends it as standard. bash and zsh need a line in their config, or a
prompt tool that emits it. The deck draws nothing for it.

## Lifetimes

From the specification, with the deck's choices for the parts it
leaves open:

| State | Ends when |
|---|---|
| `working`, `blocked` | Replaced, cleared, or a new prompt (OSC 133;A) |
| `idle` | Replaced, cleared, or a new prompt |
| `done`, `error` | Replaced, cleared, or **seen**: a key press in the session, or a tap on the island. A result less than 1.5 s old survives a key press, so typing does not eat it before it is drawn. |
| Any mapped 9;4 record | As above, or 60 s without a report |
| Everything | Full reset (RIS, Reset to Initial State), "Reset terminal", or a new session |

Over SSH the deck cannot see a process exit. Without OSC 133;A a program
that crashes mid-`working` leaves its record up until a new session,
a reset, or the next report. Status has no heartbeat: the specification
forbids requiring one.

## What you see

Four parts, from least to most screen:

### 1. The progress bar

A comet 3 px tall along the top edge of the panel: a bright head with a
fading trail. It shows while the most urgent record has a percent, or is working
without one.

| Record | Bar |
|---|---|
| `working`, percent | Filled to the percent, white-hot head, a glint now and then. At 100 % it lights up into a solid line |
| `working`, no percent | The comet sweeps across, again and again |
| paused (from 9;4) | Filled to the percent, dimmed, no head |
| `blocked` | Runs to full width and lights up into a solid line in the attention tone |
| `error` | Filled to the percent, alert tone, warm head |
| `done` | Zips to full and lights up into a solid line, rests 0.6 s, then fades out over 0.7 s |

A record with no percent fills the full width, except a working one,
which moves. An ending (100 %, `blocked`, `done`) runs its head to the
right edge, then lights up in 0.22 s: the trail and the dim fill rise
to one solid colour, the tone's head colour. An `error` keeps the
comet look at its percent, so it shows where the job stopped. In OSC 7501 only `working` and `blocked` carry a percent;
an `error` mapped from 9;4 keeps the last one. A result (`done`,
`error`) keeps the bar for 4 s, then the bar shows the next record that
still has something to show: an old error does not hide live work.
A done bar has faded out by then. The island keeps its DONE for as long
as Result says. A record that takes the bar after a faded one starts
from the left.

The look, in the order the eye reads it:

- **Head.** The full tone of one accent, mixed towards white over its
  last 12 px. How much white says how alive the record is: most while
  work runs or has just finished, less while it waits or failed, none
  while paused.
- **Trail.** Behind the head the brightness falls off as the square of
  the distance, and the colour slides from the full to the dim tone.
  The trail is 96 px at rest and stretches with speed, up to 480 px, as
  a streak does.
- **Floor.** Past the trail, the filled part stays at about a quarter
  of the dim tone, so the width still reads as the percent at 90%.
  The comet with no percent has no floor: its tail fades to nothing.
- **Glint.** While a percent bar is running and its head is at rest, a
  pale glint runs up the fill every 2.8 s, so a long job that reports
  rarely still looks alive.

The tones are the kit's accent pairs: teal while working, ochre when the
program needs you, terracotta for an error, sage when done.

The motion eases in and out everywhere:

- **A new percent.** The head follows it through two critically damped
  springs in a row. From rest it starts slow, zips through the middle
  and lands softly: a jump across the panel peaks at about 2,800 px/s
  after 0.17 s, is within a few pixels by 0.75 s and at rest by 1.05 s. A percent that moves while
  the head is still on the way bends the motion instead of restarting
  it, so a job reporting every 100 ms does not stutter. It never passes
  the target, also when the percent goes down.
- **No percent.** The comet starts off the left edge and runs, on a
  smootherstep curve, until its tail has left the right edge: 1.5 s.
  Then 0.35 s dark, and again.
- **A percent arrives mid-sweep.** A head short of the new fill springs
  on with its speed. A head past it is dropped, and the fill grows from
  the left.

Times are in milliseconds of the panel's frame, so the deck at 39 Hz
and the simulator at 60 Hz move alike. The bar covers the top pixels of
terminal row 0 and nothing else, and only while the session is in
front: any page on top of it, the saver and the lock pad included,
hides it.

### 2. The island

An overlay pill, centred at the top, one row tall. It holds the status
line:

```
                    [⠹ RUN 40% │ rsync: photos/2026 → nas]
                    [◆ ALLOW │ claude-code: Run `make flash`?]
                    [✓ DONE │ terraform]
```

- **The prefix is the deck's.** It is a state mark and a short label
  from a fixed vocabulary, never from the remote:

| Record | Label |
|---|---|
| `working` | `RUN`, plus the percent if there is one; the mark is the kit's spinner |
| `blocked` | By `kind`: `ALLOW`, `ASK`, `AUTH`; no kind gives `WAIT` |
| `done` | `DONE` |
| `error` | `FAIL` |
| `idle` | `IDLE` |

  The marks are picked in uimock from glyphs the font has.
- **The rest is the remote's.** `app`, then `title` or `msg`, in their
  own style, sanitized, and cut to fit. See "Trust" below.
- **Several records.** The island shows the most urgent: blocked, then
  error, then working, then done, then idle. A tie goes to the most
  recently updated. A count such as `+2` shows how many more exist.
- **Two sizes.** At rest the island is **compact**: the prefix and the
  app, up to half the screen. **News** unfolds it to fit the title or
  message too, up to the full line less a cell each side. News is a
  new record, or a new state, kind or text; a percent alone is not.
  - It folds back to compact after 4 s, or at the next key press.
  - A record that needs attention (`blocked`, or `error`) stays
    unfolded until a key press or a tap.
  - While the cursor is on the top row, the island stays compact so it
    can step aside. It unfolds again when the cursor leaves, if the
    news still holds it.
- **Motion.** A spring drives the width and the position, after the
  iOS Dynamic Island:
  - A new island opens from a 2-cell pill about its centre. It settles
    in about 0.3 s, a cell or so past its width first on a wide
    island.
  - The shape leads: the mark and the label draw as soon as they fit,
    and the text once the width is within half a cell of its target.
  - Unfolding, folding and a move aside run on the same spring. The
    island slides rather than jumps. While it folds, it shows the
    compact text.
  - Shutting (a tap, the toast, Off) is a stiffer spring without
    overshoot.
  - While it moves, the edges step in eighths of a cell: the right
    edge as a left block in eighths, the left edge as a half block.
    With its text up it moves in whole cells and never draws narrower
    than the text.
  - While the spring runs, the shell ticks every 16 ms instead of
    every 50 ms (`cyberdeck_app_wait_ms`).
- **Touch.** The island takes taps 2 cells to each side, and on the row
  below while no peek or card is there: a finger is wider than a cell.
  - A tap on the island once it has folded unfolds it for 4 s. With 2
    records or more (and Peek on) the tree peek opens with it, whatever
    the 5 s limit or the cursor.
  - A tap on the unfolded island dismisses. That includes news shown
    compact because the cursor is on the top row. A record that is done or
    failed counts as seen and goes. Any other record keeps its place on
    the status page, and the island stays hidden until that record's
    state, kind or text changes.
  - A long press opens the status page (long press is the deck's
    "alternative" gesture everywhere).
  - The island offers no action for the program: the deck cannot answer
    for it.
- **Moving aside.** When the cursor enters a cell the island covers,
  the island moves to the next free slot in this order: top centre,
  top right, top left. It stays there at least 2 s before trying top
  centre again, so it does not bounce while you type. With no free
  slot it hides. The bar stays at the top edge whatever the island
  does.
- **Around it.** The deck's toast holds the top row: the island hides
  while one shows. A notification card starts on the row under the
  island. A page over the terminal hides the island.

### 3. The tree peek

When the remote adds or removes records, a panel unfolds down from the
island. The island and the panel read as one shape, as wide as the
rows need, up to the full line less a cell each side.

- **Rows.** Up to 5 rows of the record tree, as on the status page:
  indented by depth, the deck's prefix, the remote's text, and the
  percent as the row's background fill. The age is left out. With more
  than 5 records, the rows show the part of the tree around the record
  updated last. A tree change picks that part; while the peek is open,
  a percent or a new state refreshes the same rows, so they hold still.
- **What opens it.** A new id, a `clear`, a prompt mark, or the end of
  OSC 9;4: changes the remote makes to the tree. The deck's own drops
  (a tap, Clear finished, a result seen or aged out, the cap) do not
  open it. A percent or a new state on a record already there does
  not open it either; that is the island's news.
- **Timing.** It folds back after 3 s, or at the next key press. It
  opens at most once every 5 s. A change made while it is open only
  refreshes its rows. A change made during the 5 s wait opens it when
  the wait ends.
- **When it stays shut.** It needs the island on screen and at least 2
  records. It does not open while a notification card is up, or while
  the cursor is on the top row or in a cell the panel would cover; that
  change is dropped, not kept for later. It folds if the cursor moves
  into it.
- **Motion.** Its height runs on the island's spring, in half rows: an
  odd half row ends the panel in upper half blocks. The rows draw once
  the height is nearly there.
- **Touch.** A tap or a long press on its rows opens the status page.
- **Setting.** Peek, On or Off, on the status page and as Tree peek on
  Setup's Status page.

### 4. The status page

A deck page opened by a swipe down from the top edge, or from the
in-session menu, because everything must work from the keyboard too.
It shows:

- the active record tree, with progress;
- one row of controls below: the Bar and Peek switches, and
  **Settings**, which opens Setup's Status page;
- a way to clear records that are done or failed.

The page has no status row, so the tree takes that row too. The row of
controls fits at every font.

It shows no history; records that ended are gone.

- **Rows.** One row for each record, in tree order: a parent comes
  before its children, and siblings sort by id. The id is compared one
  segment at a time, so `deploy-old` comes after the whole `deploy/`
  subtree, not inside it. A row is indented by depth. It starts with
  the deck's prefix in the state colour, then the remote's app (in the
  label hue), title (bold) and message, cut to fit. At the right is the
  percent while the record runs with one, else the record's age. Rows
  are text, not touch targets.
- **Progress fill.** A running record with a percent fills its own row
  from the left edge, that share of the row wide, in the cyan well.
  A paused record fills in the neutral well. Text over the fill takes
  the fill's ink. A row is about 60 cells, so one cell is under 2 %.
- **Header.** "N records", a **Clear finished** button while a result
  exists, and a pager when the tree runs past one page. The count
  gives way to the pager. PgUp and PgDn turn the page.
- **Seen.** Opening the page marks nothing as seen. Only Clear
  finished drops results from it.
- **Ways in.** The **Status** part of the session sheet, which reads
  "N need you" while records are blocked. And the swipe: a press in
  the top 32 px that moves 48 px down. It is armed only while the
  session is in front. The press gets its release at once, and the
  lift that follows does nothing, so the finger never taps the page
  that opens under it. Where the swipe strip meets the right-edge
  scroll strip, the scroll strip wins. A press that does not travel
  far enough is still a tap, so a tap on a notification card at the
  top works as before. The touch panel is polled every 50 ms, so a
  flick shorter than that can read as a tap.

## Presentation controls

On Setup's Status page (Setup, System, Status), stored in the
`[status]` section of `settings.ini`:

| Control | Choices | Default | `settings.ini` |
|---|---|---|---|
| Progress bar | On / Off | On | `bar` = 1 or 0 |
| Top line | Off / Working / Always | Working | `line` = 0, 1, 2 |
| Needs you (`blocked`) | Stay / Brief / Silent | Stay | `wait` = 0, 1, 2 |
| Result (`done`, `error`) | Stay / Brief / Silent | Brief | `result` = 0, 1, 2 |
| Tree peek | On / Off | On | `peek` = 1 or 0 |

- **Stay.** For a blocked record, as long as it is blocked. For a
  result, until it is seen: a key press in the session once it is
  1.5 s old.
- **Brief.** A result 4 s; a blocked record 10 s.
- **Silent.** The record stays on the status page and draws nothing
  over the terminal.
- **Working.** The island shows any record but an idle one. **Always**
  shows idle records too. **Off** never shows it. Needs you and Result
  hold the island exactly as they hold the bar.

With Result at Stay, an error outranks live work until a key press, so
the bar shows the error and not the job still running beside it. Brief
is the default for that reason.

Setup's Status page is not on the Setup hub: the hub has room for 8
tiles at the 12x24 font. System reaches it through a **Status** row,
and the status page through **Settings**. Back returns to where it was
opened. The status page keeps the two switches used most: Progress bar
("Bar") and Tree peek ("Peek").

## Trust

Every field of a report is chosen by the remote, and not always by the
program you meant. Any output can carry the sequence: a log line, a file
shown with `cat`, a page fetched with `curl`. The top of the screen is
also where the deck's own toasts appear. So:

1. **The deck never asks for a secret over the terminal.** The PIN is
   only ever typed on the lock pad, which is a full deck page. Anything
   over the terminal asking for a PIN or a passphrase is fake, whatever
   it looks like.
2. **The prefix is deck text.** The state mark and label come from the
   fixed vocabulary above. A remote that sends `app=deck` still shows
   up as remote text after the prefix.
3. **Remote text is cleaned.** Control characters, zero-width
   characters and text-direction overrides are removed, as for host
   messages, and the text is cut to fit.
4. **A flood costs little.**
   - The island redraws only when its visible content changes.
   - The tree peek is rate-limited.
   - The bar's target changes only on a whole-pixel width change; the
     ISR animates it, so a flood of percents costs the shell nothing.
   - The store keeps its record cap and drops the least recently
     updated record.

A remote can still paint row 0 with plain cells to look like the
island. Fixing that needs a mark the cells cannot draw, such as a pixel
outline from the ISR. It is left out until it proves to be a problem.

## Module shape

```
 tsm (parser)          status (new, pure)        shell (cyberdeck_app)
 OSC 7501  ─┐          records, rules,           island, peek, page,
 OSC 9;4   ─┼─ msg ──▶ summary + generation ──▶  bar target ──▶ display
 OSC 133;A ─┤  cb      counter                    (polled per tick)
 RIS       ─┘
```

- **Parser.** `tsm_msg_kind_t` gains kinds for these four inputs; the
  callback path is the same one titles and notifications take. The
  parser's OSC buffer is 256 bytes and lives in DRAM with the rest of
  the parser state, but a 7501 report can be 4096 bytes. So when the
  OSC number reads `7501`, the parser switches to a 4 KB buffer in
  PSRAM and validates the whole report, as the specification asks.
  Every other OSC keeps the small buffer.
- **`pstatus` component.** Portable C, no OS headers, host-tested. It
  holds the records, the 9;4 mapping, the lifetimes and the urgency
  order. It exposes the most urgent record with a count of the others,
  and indexed access for the tree. A generation counter lets the shell
  poll it with one read per tick (`vterm_status_gen()`), as it does
  `vterm_title_gen()`. It has no clock: the shell passes the time in
  each tick, and a record's age starts at the first tick after it
  arrives. `vterm` owns the store and feeds it under the terminal lock;
  "Reset terminal" and a new session both empty it.
- **Bar.** A new pass in the ISR band renderer, the same shape as the
  visual bell's tag in `render_fx_pass.c`. At the frame tick it latches
  the target width, tone and mode, steps the motion, then fills
  scanlines 0 to 2 in bands that cover them. Built as: the motion and
  shading in `components/display/bar_comet.h`, integer only and with no
  tables (the ISR runs through flash writes), host suite `bar`; the
  pass shades 4 px steps over the head and trail and fills the floor
  with one colour. A percent bar is opaque. The comet with no percent
  blends over the row below, in 32 levels, so its fading tail does not
  cut a dark notch into a coloured row 0. Its functions join `tools/check_iram.py`'s
  patterns.
- **Island, peek and page.** Overlay cells drawn with kit parts and the
  style palette ([overlay-style.md](overlay-style.md)). Sketched first
  as `mo-*` frames in uimock, then built in C to match.
- **Top swipe.** A top-edge strip in `input_hal`, modelled on the
  right-edge scroll strip, that turns a down-drag into "open the status
  page".

## Memory

| Item | Pool | Size |
|---|---|---|
| 64 records (id, app, title cut to 48 B, msg cut to 160 B, state) | PSRAM | about 26 KB |
| 7501 assembly buffer | PSRAM | 4 KB |
| Bar state, latched per frame | DRAM | 115 bytes |
| Status page: one page of record copies, only while it is open | PSRAM | about 12.5 KB |
| Tree peek: 5 record copies, taken at the first tree change with Peek on | PSRAM | about 2 KB |

The specification lets a terminal shorten `msg`. The deck keeps less
than it receives.

## Stages

Each stage is one pull request and leaves the deck usable.

1. **Store and parser.** The `pstatus` component and its host suite. The
   tsm kinds, the 7501 buffer and the query reply, plus fuzz cases.
   Drive steps that feed reports and check the summary. Nothing on
   screen.

   Also `tools/status_demo.py`, a small script that runs on the host
   and prints scenarios to the terminal: a root record with progress, a
   tree of records with ids, each `blocked` kind, done and error, OSC
   9;4 states 0 to 4, a 7501 report taking over from 9;4, and a flood.
   No program emits OSC 7501 yet that the deck has been tested with.
   The script is the test driver, so the tree is supported from the
   first stage.
2. **The bar.** The ISR pass and the `Progress bar` setting. Useful at
   once with tools that already send OSC 9;4.

   Built as: `display_bar_set()` with the ISR pass in
   `render_fx_pass.c` (the comet look and motion came after, on
   2026-12-03, in `bar_comet.h`); the policy in `pbar.c` (host suite
   `pbar`); the
   shell glue in `app_progress.c`, which polls the store when its
   generation moves and every 0.5 s while records exist; `Progress bar`
   on Setup, System (`[status] bar` = 1 or 0 in `settings.ini`, default
   1). System is now at the menu's eight-item cap, so the later
   presentation controls first lived on the status page. On
   2026-12-03 they moved to Setup's Status page; see stage 5.
3. **The status page and the top swipe**, with the presentation
   controls. Moved ahead of the island on 2026-12-02: it needs only the
   store, and the controls need a home.

   Built as: `app_status.c` (SCR_STATUS) on the kit row
   `ui_prog_row`; gate frames `mo-status`, `-calm`, `-long` and
   `-empty`; the sheet's Status part; `pstatus_tree`,
   `pstatus_clear_results` and per-state holds (`pstatus_hold_t`) in
   the store; `input_hal_set_top_swipe` and `INPUT_EVENT_SWIPE` in the
   touch driver, mirrored in the simulator.
4. **The island.** Status line, prefix vocabulary, held and brief
   states, seen-on-key-or-tap, moving aside. uimock frames first.

   Built as: the kit part `ui_island` and gate frames `mo-island`,
   `-allow`, `-done`, `-spin`, `-fail`, `-right`, `-left`, `-grow` and
   `-card`; the pure policy `island.c` (show, slot, width, dismissal)
   with its host suite; `app_progress.c` drives it and the session
   chrome draws it; `pstatus_drop` sees a tapped result;
   `display_cursor_at` feeds the dodge. The spring and the sub-cell
   edges (`ui_island_at`, gate frames `mo-island-grow` and `-seed`)
   followed on the user's ask for iOS-like motion. The status page
   gained the Top line row and the progress fill (`ui_tint`) in place of the 8-cell
   bar. The island remembers the last 4 dismissed records.
5. **The tree peek.**

   Built as: the kit part `ui_peek_at` with gate frames `mo-peek`,
   `-run` and `-open`; `ui_prog_row` takes the panel's styles through
   the same code. The policy is in `island.c` (open, rate limit, fold,
   height spring) with host tests, including a flood. The store's
   `pstatus_tree_gen` moves only on the remote's adds and removes, and
   `pstatus_window` picks the rows around the latest record.
   `app_progress.c` copies up to 5 records into a PSRAM buffer, only
   when the tree changes or while the peek is open. Once the peek shows
   its rows, a refresh keeps them up: a wider target snaps in whole
   cells. Peek sits beside
   Result on the status page (`[status] peek`).

   After stage 5, on the user's ask, the status page lost its form of
   controls. It keeps one row (Bar, Peek, Settings) and no status row.
   The five settings live on Setup's Status page (`MS_STATUS`), off
   the hub. System's Progress bar switch gave way to a **Status** row,
   a new item kind `MENU_LINK`: a caption-grid row whose control opens
   another section, so arrow keys reach it like any other row. Gate
   frame `mo-section-status`.

## Other documents

- [notice-stack.md](notice-stack.md): its progress item is withdrawn in
  favour of this module.
- [host-messages.md](host-messages.md): OSC 9;4 is no notification
  there; this module reads it.
- The deck toast and the visual bell may one day route through status
  or the notification path. That is not part of this work.

## Decisions (2026-12-02)

The owner's answers to the first draft's questions:

| Question | Answer |
|---|---|
| Answer `OSC 7501 ; ?`? | Yes, with the fixed string. |
| Which program drives it first? | None known. A Python script (`tools/status_demo.py`) drives the tests, and the tree is in from stage 1. |
| What does a tap on the island do? | It dismisses. A long press opens the status page. Amended 2026-12-03: a tap on the folded island unfolds it, with the tree peek. |
| Status history? | None. |
| Spoofing defences? | The no-secrets rule, the deck's prefix and the flood limits. Nothing more until a problem is seen. |
| The deck toast and the bell? | Unchanged for now; maybe re-routed one day. |

## References

- Program Status Protocol (OSC 7501), revision 0.4, Superlogical
  (Rex documentation, "program-status").
- kitty, "Miscellaneous protocol extensions": reporting the status of
  a program; kitty changelog 0.50.0.
- ConEmu, "ANSI escape codes", OSC 9;4. Ghostty terminal API
  reference, "ConEmu Extensions (OSC 9;n)".
- FinalTerm / iTerm2 shell integration, OSC 133.
