# Vendored esp_hid (from ESP-IDF v6.0.1) — why this copy exists

This is a copy of IDF v6.0.1's `components/esp_hid` (test_apps removed),
with patches to `src/nimble_hidh.c`, `src/esp_hid_common.c` and `src/esp_hidh.c`. All
patches are marked `CYBERDECK PATCH A..L` in the source.

Re-derived 2026-10-31 for the IDF 6.0.1 migration (docs/idf6-migration.md):
the 5.5.2 to 6.0.1 upstream delta was tiny. `nimble_hidd.c` (unpatched by
us) was taken from 6.0.1 as-is; `nimble_hidh.c` gained upstream's realloc
NULL check and typo fixes on top of our A through J; headers were identical.
6.0.1 still lacks B, C and D (they ship in 6.0.2), so all of A through J stay. A project component with the same name shadows
the IDF one at build time. (HID = Human Interface Device, the Bluetooth
keyboard/mouse protocol; NimBLE is the Bluetooth Low Energy host stack
this backend runs on.)

Patches A–D bridge upstream fixes. E–H are ours. The NimBLE HIDH backend
assumes the peer stays put for the whole of `esp_ble_hidh_dev_open()`
(connect → service discovery → report subscription, several seconds of
GATT traffic; GATT is the Generic Attribute Profile, the request/response
protocol BLE services speak). A keyboard that left during that window —
switched to another host profile, or dropped for a failed encryption —
took the backend down paths that either blocked the opener task forever
or aborted the firmware.

## The patches

| Patch | What |
|---|---|
| A | Set `dev->connected = true` after a successful open. Without this, a disconnect never posts `ESP_HIDH_CLOSE_EVENT` and never frees the dev. The app never learns the keyboard left, so every later open of the same address fails instantly with "Already Connected" (the flaky-reconnect bug). |
| B | Reset the `services_discovered`/`status` statics before service discovery. Without this, the second open in one boot parses garbage. This bug stayed latent until A made re-opens possible. |
| C | Add a `default:` case in `nimble_on_read`. Before this, a real GATT error never released `WAIT_CB`, wedging the opener task forever (app stuck in CONNECTING until reboot). |
| D | Failed or timed-out connects NULL-dereferenced `dev` in the GAP (Generic Access Profile — connection management) handler, which never looked it up on the failure path. This patch tracks it via `s_opening_dev`; upstream fixes it via the event-callback arg plus a NULL check. |
| E | **Bounded, rc-checked waits.** Every `WAIT_CB()` used `portMAX_DELAY`, and several ran even when the GATT request had already failed synchronously (`ble_gattc_disc_all_chrs/_dscs`, `register_for_notify`, `write_char_descr`, `report_write`). A link that dropped between two GATT procedures parked the opener task forever, taking the app's `s_hid_open_live` guard with it, so no further connect attempt — manual or automatic — ever ran. Waits now time out (12 s GATT / 35 s connect), failed requests are not waited on, and the semaphore drains before each open so a late callback can't desync the next one. |
| F | Add `DRAIN_CB()` before each open. NimBLE reports some failed procedures twice (rx path *and* `err_cb`), which leaves the binary semaphore signalled and makes the next wait return for an event that never happened. |
| G | **Don't free the in-flight device under its opener.** `BLE_GAP_EVENT_DISCONNECT` posted `CLOSE_EVENT` (whose handler frees the dev) while the opener task was still discovering services on it. This caused a use-after-free, plus a CLOSE for a device the app had never seen OPEN. Now the dev being opened just gets its link marked dead and the opener released; it unwinds and frees on its own. Report subscription also moved *before* `OPEN_EVENT`, so the app only ever sees an OPEN for a fully live device. |
| H | `assert(status == 0)` after each discovery step used to abort the whole firmware whenever a peer disconnected mid-discovery. This is now logged and unwound instead. Also fixed: no more `malloc(0)` when the peer has no HID service. |
| I | **Open-failure path hardening** (2026-10-11, after a boot-loop on a late keyboard). `esp_hidh_dev_resources_free` indexed a NULL `report_maps` when discovery timed out after the service count was taken (the panic). Discovery callbacks wrote through `arg` into the opener's stack arrays with no bounds check, even after a timeout had unwound that frame; they now carry a generation token (`disc_begin`/`disc_end`) and the arrays are bounded (`HIDH_SVC_MAX`/`CHR_MAX`/`DSC_MAX`). `read_char`/`read_descr` left `*out` stale on failure, so the unconditional `free(rdata)` after a failed PnP read freed the device name a second time. `protocol_mode` and several empty read results leaked per open. A connect that completes after the opener gave up is now terminated instead of orphaned. `conn_id` starts at -1 (calloc's 0 is a live handle). |
| J | **Report-map parser hardening** (`src/esp_hid_common.c`, host-tested in `tests/esp_hid`). The parser keeps file-static state; a failed parse left the step, collection depth and temp map behind, so the next descriptor started mid-collection, and a descriptor that completed no report (empty or truncated) dereferenced a NULL temp map. State now resets on entry and every exit, and bit counts saturate instead of overflowing `int`. Also: `esp_hidh_dev_version_get` had its existence check inverted, and `esp_ble_hidh_dev_report_read` leaked the read buffer. |
| K | **Read-chunk allocation failure wakes the opener** (`nimble_on_read`). When `realloc()` failed mid-read the callback freed the buffer and returned `-1` without setting a status or calling `SEND_CB()`, so `read_char`/`read_descr` waited out the full GATT timeout and then returned the stale `0` status with a NULL buffer. It now sets `s_read_status = BLE_HS_ENOMEM`, releases the waiter, and still returns `-1` to abort the long read. Not host-tested: `nimble_on_read` needs NimBLE types (`ble_gatt_error`, `os_mbuf`) and `tests/esp_hid` has no stub layer for them. |
| L | **Fast link for the whole open.** Upstream connects with NimBLE's default 30-50 ms interval and ignores the peer's connection-parameter requests, so NimBLE accepts them. Measured on a ProtoArc XK04: about 0.3 s in, the keyboard asks for 30 ms with slave latency 12, and the open (about 45 GATT round trips at roughly two connection events each) then takes 2.7-3.7 s. The open now connects at 7.5 ms and refuses any peer request until it is done (`BLE_ERR_CONN_PARMS`). It then applies the held request, so the idle link and the keyboard's battery use stay as the keyboard asked. A peer that asked nothing settles at 15 ms, the old steady state. The held request lives under a spinlock shared with the opener, so a request that lands as the open ends is applied, not lost. Not host-testable: it needs a live NimBLE link. |

E–K have no upstream equivalent. They must be re-applied on top of
whatever upstream ships, unless it has already fixed the same paths. The
component CMakeLists hard-fails on any IDF version other than v6.0.1, so
an SDK update can't silently keep using stale vendored sources.

## Upstream status of A–D

Verified 2026-07-13, by fetching and diffing raw `nimble_hidh.c` per tag
(not release-note text):

| Patch | v5.5.3 | v5.5.4 | v6.0 / v6.0.1 | v6.0.2 / v6.1-beta1 | release/v5.5 tip |
|---|---|---|---|---|---|
| A — `dev->connected = true` after open | ✅ | ✅ | ✅ | ✅ | ✅ |
| B — reset discovery statics | ❌ | ❌ | ❌ | ✅ | ✅ (unreleased) |
| C — `default:` in `nimble_on_read` | ❌ | ❌ | ❌ | ✅ | ✅ (unreleased) |
| D — NULL-deref guard on GAP connect | ❌ | ❌ | ❌ | ✅ * | ✅ * (unreleased) |

\* Upstream's D differs in shape: it passes the `esp_hidh_dev_t*` through
`ble_gap_connect()`'s arg parameter and NULL-checks it in both the success
and failure branches, instead of our file-static `s_opening_dev`. The two
are functionally equivalent — when re-deriving on a tree that already has
upstream D, drop ours.

Key facts:

- **v5.5.4 shipped 2026-03-27**; `release/v5.5` is actively maintained
  (commits through 2026-07-09). No v5.5.5 tag yet. The "5.5.4 may never
  happen" worry is moot, but 5.5.4 still lacks B/C/D, so the vendored
  copy is required on every shipped 5.5.x tag.
- **v5.5.3 introduced a NimBLE host connection-loss regression, fixed in
  v5.5.4.** Never target 5.5.3 for this project.
- B/C/D first shipped in **v6.0.2 (2026-06-29)** and sit on the
  unreleased `release/v5.5` tip, so any future v5.5.5 will contain all
  four.
- IDF v5.5 support window: Service period ends ~2026-07-21, Maintenance
  (EOL) ~2028-01-21 (30-month policy). Bugfix tags can still appear
  during Maintenance, but only for high-severity/security issues.
  v5.5.5 is plausible (B/C/D are already merged on the branch) but not
  guaranteed.
- **v6.0 is stable** (2026-03-20, latest v6.0.2), but it's a real
  migration: Picolibc replaces Newlib, PSA crypto adoption, and more. A
  separate project.
- `esp_hid` is still in-tree in 6.x/master. It is **not** on the ESP
  Component Registry
  (`components.espressif.com/components/espressif/esp_hid` → 404), so it
  cannot be pinned or overridden via the component manager.

Sources: [github.com/espressif/esp-idf/releases](https://github.com/espressif/esp-idf/releases),
[SUPPORT_POLICY.md](https://github.com/espressif/esp-idf/blob/master/SUPPORT_POLICY.md),
raw `components/esp_hid/src/nimble_hidh.c` at tags v5.5.3/v5.5.4/v6.0/v6.0.1/v6.0.2.

## Upgrade / retirement plan (rewritten for the 6.0.1 pin, 2026-11)

The component is pinned to v6.0.1 (see `CMakeLists.txt`). Per the table
above:

- **Upstream already in 6.0.1:** A only. B, C and D are not; they first
  ship in v6.0.2. Our copies stay until then.
- **Always ours:** E through L have no upstream equivalent recorded here
  and must be re-applied on top of whatever upstream ships, unless it has
  already fixed the same paths.

On the next SDK bump:

1. Re-copy `components/esp_hid` from the new tree and move the CMakeLists
   version pin.
2. On v6.0.2 or later, drop B and C. For D, upstream's variant is
   equivalent: drop ours (see the table footnote).
3. Re-apply E through L, and check whether the waits in `nimble_hidh.c`
   are still `portMAX_DELAY` before trusting any upstream change there.

**Retirement trigger:** delete this component on an IDF 6.x release that
contains A through D (v6.0.2 and later, per the table) and has also fixed
the paths E through L cover. This file records no upstream fixes for
E through L, so they keep the copy alive until that is checked.

## Is there a more "correct" way to fork/patch an IDF component?

No. Same-name project-component shadowing — what this repo already does
— is the documented, intended override mechanism. The build-system
guide's "Multiple Components with the Same Name" section gives the
precedence order (project `components/` > `EXTRA_COMPONENT_DIRS` >
`managed_components` > `IDF_PATH/components`). It explicitly describes
copying an IDF component into the project and modifying it there.
([build-system guide](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-guides/build-system.html))

Alternatives considered, and why they lose here:

- **Component manager** (`override_path`, git-fork deps): registry
  components only; esp_hid isn't published there. It has no `.patch`
  support at all — a known gap
  ([idf-component-manager#99](https://github.com/espressif/idf-component-manager/issues/99)
  open; #40 closed, but it only tolerates local edits, and doesn't apply
  patches).
- **`-Wl,--wrap=` linker wrapping**: officially documented
  (`examples/build_system/wrappers`), but it only wraps global
  non-static functions. Our fixes touch `static` functions and
  file-scope statics, which this can't express.
- **Fork esp-idf, pin as submodule, rebase on bump**: what ESP-ADF does,
  and the esp32.com consensus for deep changes. It gives the strongest
  history and reproducibility, but is disproportionate for four small
  fixes to one file.
- **Pristine copy + `patches/*.patch` + apply script** (ESP-ADF
  `idf_patches/`, esp-box `idf_patch/`, LilyGO): the one refinement
  worth adopting. It makes the delta auditable and the SDK-bump
  re-derive mechanical. A caution from the wild: ESP-ADF's own
  `adf_install_patches.py` pipes `git apply` output to DEVNULL, silently
  swallowing failed applies. Our CMake exact-version pin, which
  hard-fails the build, already closes that silent-staleness hole more
  strictly than the flagship Espressif example — keep it.
