# Host messages: terminal title and notifications

> **Status: stages 1 (parser), 2 (bridge), 3 (policy), 4 (UI) and 5
> (simulator scenarios and the user guide) are done.** The shell draws
> the card, the session sheet with the title, the history page and the
> settings. The simulator runs all of it; no one has run it on the
> hardware or over a real SSH (Secure Shell) session yet. The items of
> stage 6 each wait for their own go. The UI section holds the
> decisions of 2026-11-29. This file is the design record: what the
> deck accepts from the remote, what it refuses, and why. The user's
> view is in [`USER_GUIDE.md`](USER_GUIDE.md), section 7.

**Purpose:** a remote program can tell the person two things that do not
belong in the cell grid. It can name the session (the window title), and
it can raise a short alert ("build finished"). The deck shows the title
in the session sheet (F12) and shows an alert as a popup over the
terminal, with a short history in the same sheet.

Both arrive as OSC strings (Operating System Command: `ESC ]`, a number,
`;`, text, then the bell character BEL or `ESC \`). Two more acronyms
appear below: CSI (Control Sequence Introducer, `ESC [`) starts most
other terminal commands, and DCS (Device Control String, `ESC P`) starts
a data string for the terminal itself.

---

## What the deck accepts

| Sequence | Origin | Meaning here |
|---|---|---|
| `OSC 0 ; text` and `OSC 2 ; text` | xterm | Window title. An empty text clears it. |
| `OSC 9 ; text` | iTerm2 | Notification with a body and no title. |
| `OSC 777 ; notify ; title ; body` | rxvt-unicode | Notification. The body keeps any further `;`. |

To raise one by hand on the remote:

```sh
printf '\033]777;notify;Build;finished, 3 warnings\a'
printf '\033]9;backup done\a'
```

## What the deck ignores, on purpose

- **`OSC 9 ; N ; ...` with N from 1 to 12.** ConEmu, a Windows terminal,
  uses the same number for sub-commands. `OSC 9 ; 4 ; state ; percent` is
  a progress report that many tools now emit. A leading sub-command
  number closed by `;` or by the end of the string is never a
  notification. This is stricter than the rule kitty documents, which
  covers `1;` to `12;` only: the deck also drops a bare number such as
  `OSC 9 ; 12`. `OSC 9 ; 4` goes to program status instead
  ([program-status.md](program-status.md)); the other sub-commands are
  dropped.
- **`OSC 1`** (icon name), **`OSC 777`** commands other than `notify`
  (`precmd`, `preexec`), and every other OSC number.
- **A string with no number.** Before this work `ESC ] foo BEL` set the
  title to `foo`. The number must now be digits closed by `;`.
- **Every request for a reply.** The deck never reports the title back
  (xterm's `CSI 21 t`) and never answers a support query. A reply that
  echoes remote-chosen text into the input stream is a known way to
  inject commands. Four exceptions, each a fixed reply that echoes
  nothing the remote wrote: the `OSC 7501` support query
  ([program-status.md](program-status.md)), and the keyboard mode
  queries `CSI ? u` and `CSI ? 4 m`, which answer with numbers the deck
  stored ([keyboard.md](keyboard.md)). The fourth is XTGETTCAP
  (`DCS + q`): the deck answers only `Tc`, `RGB`, `setrgbf` and `setrgbb`,
  the names that tell a program about truecolor, with values from a
  fixed table. Any other name gets no reply at all.

## Not yet supported

- **`OSC 99`** (kitty's notification protocol): metadata keys, base64
  text, and one notification split over several strings. It needs an
  assembly buffer and a longer read of the specification. Stage 6.
- **Title stack** (xterm's `CSI 22 t` to save the title and `CSI 23 t`
  to restore it). A full-screen program that sets a title and exits can
  leave it stale. Most shells set the title again at each prompt, so the
  gap is small. Stage 6.
- **tmux and screen.** Not tried with a real multiplexer. A multiplexer
  keeps a plain notification string to itself. tmux passes one on when
  the program wraps it in tmux's DCS passthrough form and tmux allows
  that (`set -g allow-passthrough on`, off by default). tmux then sends
  the inner string, so the deck receives a plain OSC and needs no code
  of its own. An earlier version of this file said the parser would
  need DCS support; that was wrong. The parser also reads the inner
  string when the whole wrapper arrives: the first ESC of the payload
  ends the DCS string, as in the VT500 state machine (`notes-wrapped`
  in the simulator regress). The title does, when tmux is set to
  forward titles (`set -g set-titles on`).

## Caveats that shaped the design

1. **The text is untrusted.** Any output can carry these strings: a log
   line, a file printed with `cat`, a web page fetched with `curl`. So:
   - A popup shows only over the live terminal. It never shows over the
     lock pad, the saver, the host-key page or a question page.
   - The deck draws its own marker and the host name on the popup's
     first line. Remote text cannot take that line, so it cannot pass
     for a message from the deck.
   - The only action is dismiss. A notification never asks a question
     and never runs anything.
   - Control characters, zero-width characters and text-direction
     overrides are removed before display.
2. **A flood must cost nothing.** `yes` piped through `printf` can send
   thousands of notifications a second. The parser side copies a few
   hundred bytes into a small ring and drops the overflow with a count.
   The shell shows at most one popup at a time, merges repeats, and
   limits the rate. History keeps the newest entries only.
3. **Programs choose a protocol by terminal name.** The deck announces
   itself as `xterm-256color`, so a tool that probes for iTerm2 or kitty
   sends nothing by default. The person points the tool at OSC 9 or
   OSC 777, or uses the `printf` lines above in a shell hook.
4. **Length.** The parser keeps 256 bytes of an OSC string and cuts the
   rest on a character boundary. The shell keeps 48 bytes of title and
   160 bytes of body.
5. **Characters.** Text is UTF-8 limited to the Basic Multilingual Plane
   (the first 65,536 Unicode code points), like the grid. An emoji
   arrives as the replacement character. A character the font lacks
   draws as the font's fallback glyph.
6. **Every key belongs to the remote.** In a session only F12 stays
   with the deck. So no key dismisses a popup: it leaves by time, by a
   tap on it, or when F12 opens the sheet.
7. **Memory.** Internal RAM is scarce (about 60 KB free). The title, the
   pending ring and the history live in external RAM (PSRAM). Only tasks
   touch them, never the render interrupt. The parser state gains one
   byte and loses its unused 64-byte title buffer.
8. **Two tasks.** The parser runs on the SSH read task, under the
   session lock and then the terminal lock. The shell runs on the main
   task. The parser side therefore only stores; the shell polls and
   copies out under the terminal lock. No shell state is touched from
   the SSH task.

## Design by layer

| Layer | Owns | Does not own |
|---|---|---|
| `tsm` (parser and terminal model) | Recognising the sequences, UTF-8 validation, the ConEmu filter. Reports through `tsm_set_msg_cb`; the text is valid during the call only. | Storage, policy, any reply. |
| `vterm` (bridge) | The current title (95 bytes), a pending ring of 4 notifications, a drop counter, and two counters the shell reads without the lock. A burst drops the oldest pending entry, because the newest is the one that says how the work ended. `vterm_session_begin()` clears title and ring. "Reset terminal" keeps them, as xterm does. | Time, history, settings. |
| shell policy (`notif`, pure code, host-tested) | Text cleanup, merge of repeats, rate limits, the history ring of 16, unread count, which entry the card shows and when it leaves. | Drawing, wrapping. |
| shell UI | The popup slot in the session chrome, the sheet's title line and Notifications row, the history page, the settings. Wrapping the text: the kit's wrap counts characters, not bytes, and `ui_wrap_spans` wraps a body without a copy. | Protocol knowledge. |

No new component edge is needed: the shell already consumes `vterm`.

### The feed path (stage 4)

`app_notify.c` runs on every shell tick, whatever screen is on top. A
screen's own tick runs only while that screen is on top, and the bridge
holds four pending notifications, so the poll cannot belong to the
session screen. Each tick reads `vterm_note_seq()` without the lock.
When it has moved, the tick takes every pending notification and gives
it to the policy with one fact: whether the terminal is on top.

The history is one `notif_t` in external RAM. If the allocation fails,
the feature is off and the deck works as before.

The history belongs to one session:

- A connect takes the whole nav stack, so HOME on the stack means the
  session ended. That edge clears the history.
- An automatic reconnect does not put HOME on the stack. The history
  stays.
- The edge to a locked keystore clears it.
- A notification that arrives with HOME on the stack has no session. The
  tick takes it from the bridge and drops it.

## Policy rules (stage 3)

`notif` and its tests implement these rules. The numbers are defaults,
set as constants in `notif.h`; none has been through a play-test.

- **Cleanup.** Every kind of space becomes one plain space, and the ends
  are trimmed. Control characters, zero-width characters, direction
  overrides and variation selectors are dropped. The replacement
  character is dropped too: it stands for an emoji, and the deck shows
  text only. A notification whose text cleans to nothing is ignored.
- **Repeats.** The same title and body within 10 s of the newest entry
  join it and raise its count. A repeat never raises a card and never
  extends one, so a loop that prints one line cannot pin a card up.
- **Card rate.** Three cards at once, then one every 2 s. An arrival
  over the limit goes to history, and the counter on a card that is up
  still moves.
- **History rate.** A flood may replace 8 of the 16 entries at once,
  then one entry per second. The rest are counted as missed, together
  with what the terminal's pending ring dropped. Half the history
  survives a short burst. A flood that lasts 8 s or more still replaces
  all of it.
- **Known gap: a long flood keeps a card up.** Each new card restarts
  the timer, and distinct texts arrive at one card per 2 s. The way out
  today is the Quiet or Off setting, which the person can reach from
  the session (F12, Setup, System). The verdict of 2026-11-29 is that a
  dismissed card has no hold time.
- **Known gap: a repeat is silent.** The 10 s window slides with each
  repeat. The same text from commands run less than 10 s apart raises
  one card, the first.
- **The card.** It goes up only with the live terminal on top. It comes
  down when its time is up, when the terminal is covered, on a tap, or
  when its entry leaves the history. A tap marks the entry read; time
  and F12 do not.
- **Unread.** Every arrival is unread until the history page opens or
  its card is tapped. A repeat makes its entry unread again.
- **Away count.** In Popup mode, entries that arrive with the terminal
  covered are counted for the note shown on return. A repeat of an
  unread entry adds nothing. Quiet mode counts nothing.

## Behaviour of the UI (decided 2026-11-29)

The user gave a verdict on the sketches of the display model
(`tools/uimock`). The C port follows them behind the parity gate.

- **Popup.** A card at the top right, at most 40 cells wide and 4 rows
  high: the deck's row with the host name, then the title, then up to
  two lines of body with an ellipsis. One card at a time. A newer
  notification replaces it and a counter shows how many came with it.
- **Card and toast.** The deck's toast keeps the top row. While a toast
  is up, the card starts on the row under it.
- **Motion** (decided 2026-11-29). The card slides in from past the
  right edge in 240 ms and slows as it lands. It slides back out in
  160 ms when its time is up or on a tap. A card that goes down under
  another screen has no way out to show: the F12 sheet covers it at
  once, and nothing replays on return. A newer notification changes the
  text in place, with no motion: a flood raises a card every 2 s. A
  card on its way out takes no tap. A new card that arrives then turns
  the slide round from where it is.
  The overlay is a grid of opaque cells, so the card moves by whole
  cells and cannot fade. The shell draws each step
  (`render_session_chrome`); the render interrupt has no part in it. The
  simulator steps every 16 ms. The deck's main loop steps every 50 ms
  when no input arrives, so the way in has about five steps there and
  the way out three. `ui_slide_step` and `ui_slide_shift` in `ui_pure`
  hold the timing and the curve. The policy does not know the motion:
  `app_notify.c` keeps a copy of the card's text for the way out,
  because the policy may reuse the entry's slot.
- **Leaving.** After the set time, on a tap on the card, or when F12
  opens the sheet. No key takes it down: every key goes to the remote.
  The "stay" setting removes the timer. A dismissed card has no hold
  time: the next notification can raise a card at once, within the rate
  limits of the policy.
- **Elsewhere.** With any other screen on top, no card is drawn. The
  notification goes to history. Back on the terminal, one deck-worded
  note says how many arrived. Such screens are the sheet, Setup and the
  pages Setup opens, and the history page. The saver and the idle lock
  do not come up over a live session (`session_guard.c`). "Lock deck"
  in Setup takes the session off the stack, so it ends the history.
- **Session sheet.** One layout on every grid: the "Title" line is the
  first line under the header and carries the terminal title, cut with
  an ellipsis. The actions are in two columns: Notifications and Setup,
  then Reset terminal and Disconnect. Uptime and Session share the last
  line. The Notifications part shows the unread count and opens the
  history page.
- **History page.** A list with one row for each entry, newest first:
  the title in bold, the body after it, the repeat count and the age at
  the right. The ages move in steps of 10 s, all rows at once, so a
  list of fresh entries does not count seconds (decided 2026-11-30). An
  entry newer than the last step shows 0 s. An unread entry has a blue
  mark. One action clears the
  list. Leaving the page marks all as read. The history holds 16 and the
  shortest grid has 16 rows of body, so the page has no pager.
  **Known cost:** a row cuts a long body with an ellipsis, and the card
  shows two lines of it. The deck shows the rest of a long body nowhere.
  A detail view for one entry is a possible later item.
  The page tells two facts in a timed note on the status row when it
  opens: that notifications are off, or how many a burst lost. The note
  goes when the person leaves the page. Clear has no undo, so key focus
  starts on the back bar: Enter goes back, and Clear takes an arrow key
  first.
- **Lifetime.** History is RAM only. It survives an automatic
  reconnect. It is cleared when the session ends and when the deck
  locks. One limit is older than this feature: the shell retries a
  dropped session only while the terminal is on top. A drop under the
  sheet, Setup or the history page ends the session, and the history
  goes with it.
- **Settings** (Setup, System; `[notify]` in `settings.ini`):
  `Notifications` = Off / Quiet / Popup, default Popup (`mode` = 0, 1,
  2). Quiet keeps history and draws no card. `Popup time` = 4 s / 8 s /
  15 s / Stay, default 8 s (`popup_s`; 0 is Stay). The title has no
  setting.

## Stages

1. **Parser** (done). OSC strings keep UTF-8; `tsm` reports titles and
   notifications; host tests and the fuzz harness cover both.
2. **Bridge** (done). `vterm` stores the title and the pending ring;
   session start clears them. The store is a pure module (`vthost`) with
   its own host suite.
3. **Policy** (done). The pure module `notif` with its own host suite.
4. **UI** (done). The kit parts `ui_card`, `ui_sheet` and
   `ui_note_row` match the display model cell for cell (gate frames
   `mo-card*`, `mo-menu*`, `mo-notes*`, and the settings rows in
   `mo-section`). The slide of the card is not in the model: a card
   in place draws the same cells as before. The shell has the feed
   path (`app_notify.c`), the card
   in the session chrome, the sheet, the history page (`app_notes.c`)
   and the two settings. Ten regress scenarios (`notes-*`) cover them
   in the simulator. The simulator fakes a live session for these
   (`session:up`): no bytes go through a transport.
5. **Simulator and docs** (done). The user guide has the title and the
   notifications in section 7, the settings in section 8 and two
   entries in section 12. Three scenarios close what stage 4 left out:
   `notes-stay` (a card with no timer), `notes-quiet` (Quiet set from
   inside the session) and `notes-load` (the popup time read from
   `settings.ini` at start). `notes-stay`, `notes-quiet` and `notes-off`
   also check the line the setting leaves in `settings.ini`.
   Two more pin facts the guide states: `notes-lock-deck` ("Lock deck"
   in a session ends the history) and `notes-wrapped` (a notification
   in tmux's passthrough wrapper). `notes-card-motion` samples the card
   on its way in and on its way out.
   The drive steps that
   inject remote bytes (`feed:`) and check the title (`expect-title:`)
   arrived with stage 2. The steps that check the history
   (`expect-notes:`) and fake a session (`session:up`, `session:drop`)
   arrived with stage 4.
6. **Later, each on its own:** OSC 99, the title stack, a detail view
   for one history entry. `OSC 9 ; 4` progress moved to
   [program-status.md](program-status.md) on 2026-12-02. tmux needs a
   try with a real tmux, not parser work.

## References

- xterm control sequences, "Operating System Commands".
- iTerm2 proprietary escape codes (OSC 9).
- kitty, "Desktop notifications" (OSC 99, and the OSC 9 ConEmu rule).
- Ghostty terminal API reference, "ConEmu Extensions (OSC 9;n)".
