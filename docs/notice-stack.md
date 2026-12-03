# Notice stack: one display layer for deck and host notifications

> **Status: PROPOSED 2026-11-30. Nothing here is built.** This note
> follows the notification work in [`host-messages.md`](host-messages.md)
> and is meant for its own pull request, after that work merges. The
> numbers are defaults for a first build; none has been through a
> play-test. The owner ruled on six questions the same day: see
> "Decisions" at the end.
>
> **2026-12-02: the progress item is withdrawn.** Progress is now part
> of program status, a separate module with its own display (a bar
> along the top edge and an island): see
> [`program-status.md`](program-status.md). Every mention of the
> progress item below, including stage 2 and its decisions, is
> superseded. The layer now carries deck and host items only.

**Purpose:** the deck shows two kinds of short message over a live
session. The deck's own events ("keyboard disconnected") show as a
toast. Messages from the remote show as a card. Each kind has its own
store, timer and drawing code. This note proposes one display layer
between the sources and the drawing code. The layer holds a small stack
of items, and each item carries its own rules: where it sorts, how long
it lives, and what replaces it.

Terms used below:

- **Item**: one message on the stack, from any source.
- **Backend**: a source of items. It decides what is worth showing.
- **Display layer**: the stack. It decides what is on screen now.
- **Presentation**: the kit parts that draw one item.

Acronyms: OSC is Operating System Command, the escape string a remote
program sends (`ESC ]`, a number, `;`, text). PSRAM is the external
pseudo-static RAM. SSH is Secure Shell.

---

## What exists today

| | Deck toast | Host card |
|---|---|---|
| Source | About 55 `toast()` calls in the shell | `OSC 9` and `OSC 777` from the remote |
| Store | One slot of 64 bytes; the newest overwrites | Policy `notif`: a history of 16, one card slot |
| Lifetime | 3 s; 7 s for errors; 5 s for menu notes | The Popup time setting: 4 s, 8 s, 15 s or stay |
| Drawn | Top row in a session; a note on the status row elsewhere | Under the toast row, in a session only |
| Motion | None | Slides in and out at the right edge |
| History | None | The history page |

The middle of the path is spread over three places:

- The slide state of the card is in `render_session_chrome`.
- The copy of a leaving card's text is in `app_notify.c`.
- The toast is four fields of the shell state, and `status_tick` ends it.

Only about ten of the toast calls report an event during a session:
Wi-Fi and keyboard up or down, a lock key, a weak signal, a drop and a
reconnect. The rest answer an action on another screen ("host saved").

## Goals

1. One place owns what is on screen: the copy, the timer and the slide
   of every item.
2. A deck item always sorts above a host item.
3. An item can stay until dismissed, or until its backend withdraws it.
   The first use is a progress display.
4. A third source can join without a new drawing path. A plugin that
   wants to post a note is one such source.
5. More than one host card can show, within a row budget.

## Not goals

- One store for both kinds. The backends keep their own stores, rate
  limits and settings.
- One look for both kinds. A deck item and a host item stay different
  parts, so text from the remote cannot pass for a message from the
  deck.
- A deep queue. An event shown 20 s late is worse than an event not
  shown. A newer item replaces an older one, as both paths do today.

## The model

```
 deck backend ----+
 (toast calls)    |      +---------------+      +--------------+
                  +----> | display layer | ---> | presentation |
 host backend ----+      |  the stack    |      | ui_toast     |
 (notif policy)   |      +---------------+      | ui_card      |
                  |                             | status note  |
 progress --------+                             +--------------+
 (from the bridge)
```

### Backends

| Backend | Owns | Posts |
|---|---|---|
| Deck | The `toast()` call, which keeps its name and arguments. Later: a short ring of deck events. | A one-row item |
| Host (`notif`) | Text cleanup, merge of repeats, rate limits, the history, the Off / Quiet / Popup setting | A card |
| Progress | The latest state the remote sent with `OSC 9 ; 4` | A one-row item with a bar |

### What an item carries

| Attribute | Values | Meaning |
|---|---|---|
| Source | deck, host, progress | Picks the part that draws the item. The backend sets it. Text never does. |
| Priority | A small number | Order on the stack, highest first. Deck alerts, then deck notes, then progress, then host cards. |
| Lifetime | timed (ms), sticky, held | Timed leaves when its time is up. Sticky leaves on a dismiss. Held leaves when its backend withdraws it. |
| Key | A number; 0 for none | A new item with the source and key of a shown item replaces it in place. |
| Text | A title and a body | Copied into the layer. The backend may reuse its own memory at once. |
| Tone | plain, good, alert | The mark and the accent, as the toast has today. |

The key does more work than the priority. It makes a progress display
one item that updates. It also turns "keyboard disconnected" and then
"keyboard connected" into one item that changes its text.

### Rules of the stack

- **Order.** By priority, then newest first. The stack grows down from
  the top right of the terminal.
- **Row budget.** The stack takes 8 rows at most. A card is 2 to 4 rows
  and the largest font has 20 rows. Items past the budget are not
  drawn; the last host card counts them as "+N", as the card does
  today.
- **Slot budget for each source.** One deck item, one progress item,
  and up to three host cards in the rows that remain. Three short
  cards fit, or two tall ones. A flood from the remote cannot take the
  deck's place.
- **Replacement.** An item replaced by its key keeps its place. It does
  not slide again, and its time starts again.
- **Where items show.** A host item and a progress item show over the
  live terminal only, as the card does today. With another screen on
  top, a deck item is a note on the status row, as the toast is today.
- **Dismissal.** A tap takes any item down: a deck item, a host card
  or the progress item. A tap on a host card also marks its entry
  read. F12 takes every host card and every sticky item down, unread,
  as it does for the card today. A held item is only covered by the
  sheet: it shows again when the terminal is back on top. No key
  dismisses anything: in a session every key but F12 goes to the
  remote.
- **Touch targets.** The kit asks for a target of three rows at least.
  A card has that. A one-row item takes the free rows under it into
  its target. With another item right under it, its target is its own
  row: small, but a miss lands on the item below and not on the
  terminal.
- **A dismissed key stays down.** A held item that the person
  dismissed does not come back on its next update. It may show again
  after its backend withdraws it and posts a new one.

### Trust rules

These keep the caveats of `host-messages.md`:

1. The backend sets source, priority, lifetime and key in code. No
   field of an OSC string reaches them.
2. A host item draws as the card with the deck's row and the host name.
   A deck item draws as the toast. The two never share a part.
3. The remote cannot pin an item. Its only held item is the progress
   display, which has three ends of its own (see below).
4. The remote cannot push a deck item off the screen: the budgets are
   per source.
5. The Notifications setting belongs to the remote's items. Off and
   Quiet hide the host cards and the progress item. They never hide a
   deck item.

## The progress item

> Withdrawn 2026-12-02; see [`program-status.md`](program-status.md).
> The text below is kept as the record of the first design.

`OSC 9 ; 4 ; state ; percent` is a progress report that many tools
send. The parser drops it today, on purpose. With this work the parser
reports it as its own kind of message, and the bridge keeps the latest
one: a single slot, no ring.

| State | Meaning | Item |
|---|---|---|
| 0 | No progress | Withdraw the item |
| 1 | A percent from 0 to 100 | A bar and the number |
| 2 | Error | The bar in the alert tone |
| 3 | Busy, no percent | A moving mark |
| 4 | Paused | The bar, dimmed |

The item is one row: the host name, the bar, the number. It is held,
with one key for each session. It ends in one of three ways:

- the remote sends state 0;
- no report arrives for 60 s;
- the session ends.

A report redraws the item only when the state or the whole percent
changes. A tool that reports ten times a second costs one redraw for
each percent.

## Motion

Every item has its own slide state (`ui_slide_t`). An item enters and
leaves at the right edge, as the card does now, and the times stay
240 ms in and 160 ms out. When an item leaves, the items under it move
up by whole rows in one step: the overlay is a grid of cells, and a
card is too short for a smooth move up. The copy of a leaving item's
text is the layer's own copy, so `notify_card_last` goes away.

## Module shape

Working names; the real ones are free.

| Module | Kind | Holds |
|---|---|---|
| `notice` | Pure, with a host suite like `notif` | The stack: items, copies, timers, slide states, budgets. Reads time as an argument. |
| `app_notice.c` | Shell | Feeds `notice` from the backends on every shell tick. Gives the screens what to draw. |
| `toast()` | Shell | Unchanged for its callers. It posts a deck item. |
| `notif` | Pure | Stage 1: unchanged. Stage 4: loses the card slot and its timer. |

A sketch of the pure contract:

```c
typedef struct {
    uint8_t  source, priority, lifetime, tone;
    uint16_t key;          /* 0: no key */
    uint32_t ms;           /* timed: time on show */
    const char *title, *body;
} notice_post_t;

void notice_post(notice_t *s, const notice_post_t *p, uint64_t now);
void notice_withdraw(notice_t *s, uint8_t source, uint16_t key);
void notice_dismiss(notice_t *s, int index, uint64_t now);
void notice_tick(notice_t *s, bool front, uint64_t now);
int  notice_shown(const notice_t *s, notice_view_t *out, int max);
```

`notice_shown` returns the items to draw, top first, each with its slide
progress. The screen lays them out and draws each with the part its
source names.

**Memory.** Items hold a title of 48 bytes and a body of 160 bytes,
like a history entry. Six slots are about 1.4 KB, in PSRAM beside the
history. Internal RAM gains a pointer and loses the toast's 64 bytes.

**Tasks.** Everything runs on the main task. The render interrupt has
no part in it.

## Stages

Each stage is one pull request and leaves the deck usable.

1. **The layer, with the same items on screen.** `notice` and its host
   suite. The toast and the card post into it. The budgets are one deck
   item and one host card, so the same items show in the same places.
   The slide state and the leaving copy move into the layer. One thing
   changes on screen: the toast slides like the card.
2. **The progress item.** The parser reports `OSC 9 ; 4`, the bridge
   keeps the latest report, the shell posts the held item. New kit part
   for the row, in the display model first.
3. **A deck event history.** The deck backend keeps a short ring of
   every deck item it posts. The history page shows them with the
   deck's mark. The progress item leaves no entry. Still to design:
   how long the ring lives. A deck event can happen with no session,
   so the ring cannot belong to one session as the host history does.
4. **Stacked host cards.** The card slot and its timer leave `notif`
   for the layer. This changes a module with 31 tests, so it comes
   last. The "+N" count then means cards past the row budget.

## What does not change

- The toast keeps the top row and a card starts under it.
- A host card shows only over the live terminal.
- The first row of a card is the deck's.
- No key takes an item down.
- The host history is in RAM, belongs to one session, and ends on a
  lock.
- The Notifications and Popup time settings, and their file keys.

## Decisions (2026-11-30)

The owner's answers to the six questions of the first draft:

| Question | Answer |
|---|---|
| Is a deck item a tap target? | Yes. A tap dismisses any item. |
| Does Quiet hide the progress item? | Yes. |
| How many host cards at once? | Two or three, as the row budget allows. |
| Which deck events get a history? | All of them. The progress item gets none. |
| Is 60 s the right silence before a progress item leaves? | Yes, as a start. |
| Does a sticky deck item exist? | Not now. The lifetime stays in the model for later. |
