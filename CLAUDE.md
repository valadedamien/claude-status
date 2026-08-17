# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

A physical status display for Claude Code: a Waveshare ESP32-S3 screen shows
which of a user's Claude Code sessions (across up to two accounts) are
running, waiting on input, or done — fed live over BLE by a macOS menu bar
app that listens to Claude Code hooks.

```
Claude Code hooks  →  companion app (Mac, BLE central)  →  ESP32 (BLE peripheral, screen)
```

Two independent halves, no shared build tooling (not even a shared git repo
root — this directory has no `.git`):

- **`firmware/ClaudeStatusESP32/`** — Arduino/C++ sketch (LVGL v8 UI + NimBLE
  GATT service).
- **`app/`** — Python macOS menu bar app + Claude Code hook integration.

There is no automated test suite for either half — verification is manual
(flash + watch the screen, or run the daemon + tail its log).

## Commands

### Firmware (`firmware/ClaudeStatusESP32/`)

Requires a one-time Arduino IDE + library setup — see `firmware/README.md`
("1. Arduino IDE setup" through "4. Board settings") before the first build.
Key gotcha: **`firmware/lv_conf.h` must be manually re-copied** to
`~/Documents/Arduino/libraries/lv_conf.h` after every edit — arduino-cli
never reads the repo copy directly.

```sh
FQBN="esp32:esp32:esp32s3:USBMode=hwcdc,CDCOnBoot=cdc,CPUFreq=240,FlashMode=qio,FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,PSRAM=opi,UploadMode=default,UploadSpeed=921600"

# Build (--clean matters after any lv_conf.h or config header change —
# arduino-cli's build cache can otherwise keep stale object files).
# The --build-property flags strip the build machine's home directory out
# of embedded __FILE__/debug strings in the resulting binary (GCC bakes in
# absolute source paths otherwise — harmless functionally, but leaks the
# builder's real username into any binary handed to someone else, e.g.
# firmware/prebuilt/*.bin).
arduino-cli compile --clean --fqbn "$FQBN" \
  --build-property "compiler.c.extra_flags=-ffile-prefix-map=$HOME=/build" \
  --build-property "compiler.cpp.extra_flags=-ffile-prefix-map=$HOME=/build" \
  --output-dir /tmp/fwbuild firmware/ClaudeStatusESP32

# Flash (adjust the port)
arduino-cli upload -p /dev/cu.usbmodemXXXXX --fqbn "$FQBN" --input-dir /tmp/fwbuild firmware/ClaudeStatusESP32
```

Or flash a pre-built binary with no toolchain at all: `firmware/prebuilt/flash.sh`
(just needs `pip install esptool`) — see `firmware/prebuilt/README.md`. If you
change firmware behavior, keep `firmware/prebuilt/{app,bootloader,partitions}.bin`
in sync (copy the fresh build's `.ino.bin` / `.ino.bootloader.bin` /
`.ino.partitions.bin` over them) so that path stays usable.

Regenerating the embedded fonts (Caprasimo/Figtree, not LVGL's built-in
Montserrat) requires `npx lv_font_conv` — exact invocations and gotchas
(`--lv-include "lvgl.h"`, the `src/fonts/` location requirement,
`LV_USE_FONT_COMPRESSED`) are in `firmware/README.md`'s "Fonts" section.

### App (`app/`)

```sh
cd app
python3 -m venv .venv && source .venv/bin/activate
pip install -e .          # dev mode: claude-status-menubar picks up source changes immediately
```

Installs three console scripts (`pyproject.toml`): `claude-status` (CLI:
`pair`, `run` headless daemon, `status`, `install-launchagent`),
`claude-status-menubar` (the day-to-day app), `claude-status-hook`
(dev-mode-only manual testing target — see below for what's actually
registered in `settings.json`).

**Two separate py2app builds**, both needed (editing `claude_status/*.py`
has no effect on either already-installed bundle until rebuilt and
reinstalled — this is the #1 gotcha when a fix doesn't seem to take effect):

```sh
cd app
mv pyproject.toml pyproject.toml.bak
python3 setup.py py2app        # -> dist/Claude Status.app (menu bar UI)
python3 setup_hook.py py2app   # -> dist/Claude Status Hook.app (hook target)
mv pyproject.toml.bak pyproject.toml
cp -R "dist/Claude Status.app" "dist/Claude Status Hook.app" /Applications/
```

The `pyproject.toml` shuffle is required every time for both — py2app's
`py2app` command rejects `install_requires` outright, and setuptools
auto-populates that from `pyproject.toml`'s `dependencies` whenever both
files are present.

`Claude Status Hook.app` (from `hook_main.py`/`setup_hook.py`) exists
specifically so every `settings.json`'s hook `command` can point at one
fixed path (`config.py`'s `HOOK_COMMAND`,
`/Applications/Claude Status Hook.app/Contents/MacOS/Claude Status Hook`)
instead of a dev venv location tied to wherever this repo happened to be
cloned. It's a deliberately separate, much lighter build (`packages:
["claude_status"]` only — no rumps/bleak/PyObjC) since `hook.py` only
touches the filesystem and a Unix socket.

No lint/format/test commands are configured for either half.

## Architecture

### End-to-end data flow

```
Claude Code hook fires
  → claude-status-hook (app/claude_status/hook.py): fast, one-shot, never
    fails loudly. Resolves which account fired via CLAUDE_CONFIG_DIR →
    accounts.py, maps hook_event_name → status, drops a JSON line on a
    local Unix socket. Exits 0 unconditionally so it never blocks Claude Code.
  → bridge.py (StatusBridge, running inside the menu bar app or headless
    `claude-status run`): owns the BLE connection (ble.py's BleLink) and
    SessionState — maps (account, session_id) → a stable "Session N" label
    per account, assigned in first-seen order, freed when a session ends.
  → BLE write, one JSON event per session (`{"account","session","status"}`)
    → ESP32 (ble_service.cpp): keeps its own session table (max 2 accounts
      × 3 sessions), re-renders the whole screen (ui.c) on every change.
```

Each `CLAUDE_CONFIG_DIR` profile (e.g. `~/.claude`, `~/.claude-perso` for a
second account) has a **fully separate** `settings.json` — Claude Code
doesn't merge hook config across profiles, so wiring up hooks means editing
every profile's `settings.json` individually. `menubar.py`'s **Ajouter un
compte…** flow does this automatically via `hooks_install.py`
(`install_hooks()`/`uninstall_hooks()`, additive/idempotent merge tagged by
`config.py`'s `HOOK_COMMAND` marker — same pattern as `hooks/settings.snippet.json`,
which is what to merge by hand for the one profile that's never "added as
an account": the default `~/.claude`). Hook config is only read at session
start, not hot-reloaded.

### Hook-to-status mapping subtleties (`hook.py` / `bridge.py`)

This is the part most likely to bite: hook firing order isn't intuitive.
`PreToolUse` fires **before** the user actually approves a pending
permission prompt, so it must never be allowed to overwrite a `"waiting"`
status with `"working"`. `hook.py` tags such events with
`skip_if_waiting`; `bridge.py`'s `SessionState.set_status()` no-ops on them
if the session is currently `"waiting"`. Only `PostToolUse`/
`PostToolUseFailure` (which can only fire once a tool truly executed) are
allowed to clear `"waiting"`. See `TROUBLESHOOTING.md` for the full
reasoning and how this was discovered.

There are 4 statuses, not 3: `working` / `waiting` / `done` / `idle`.
`idle` exists specifically because `Notification`'s `idle_prompt`
`notification_type` (the CLI sitting idle a while) isn't a real blocker and
its firing order relative to `Stop` isn't documented/guaranteed — mapping it
to `waiting` made the display flash back to a false "attend" after a turn
had already correctly finished. Only `permission_prompt` (and the
standalone `PermissionRequest` hook) map to the real, blocking `waiting`.

### BLE link (`app/claude_status/ble.py`)

`BleLink` wraps a single `bleak.BleakClient`. All connect/write operations
are serialized through one `asyncio.Lock` — bleak's CoreBluetooth backend is
not safe against concurrent overlapping `write_gatt_char()` calls on the
same characteristic (observed as a `KeyError` deep in `PeripheralDelegate`
when a burst of hook events fired writes concurrently after a reconnect).
Writes are wrapped in a timeout (`WRITE_TIMEOUT_S`) so a single stuck write
can't hold the lock — and therefore freeze all future status updates —
forever.

### Tap-to-focus (`ui.c` touch handling → `session_tap` notify → `app/claude_status/focus.py`)

The panel is a touchscreen; tapping a session pill/block fires
`ble_service_notify_tap()`, which the app (subscribed via `BleLink`'s
`on_session_tap` callback) turns into "bring the owning terminal/editor to
the front" — `focus.py`, ported from the sibling `claude-pet` project's
`find_owning_app_pid`/`focus_pid` (walk the process tree from the `claude`
CLI's pid to the nearest `.app` ancestor, then ask System Events to
front it). `bridge.py`'s `SessionState` tracks each session's pid
(captured via `hook.py`'s `os.getppid()` — the hook subprocess's parent
*is* the `claude` process) and does the reverse `(account, label) ->
session_id` lookup the tap notification needs, since it only carries
what's shown on screen. Requires the user grant Automation permission the
first time (System Events, and Terminal if used). Terminal.app gets
tab-level targeting (`focus.py`'s `_TAB_FOCUSERS`, matching `ps -o tty=`
against each tab's AppleScript `tty` property) since multiple conversations
often share one window as different tabs — other terminal apps fall back
to just switching to the app.

### Firmware structure (`firmware/ClaudeStatusESP32/`)

```
ClaudeStatusESP32.ino   setup/loop, BOOT button (short press = toggle
                        BOLD/BLOCKS visual style, long press = cycle demo
                        scenes), clock refresh
ble_service.cpp / .h    "Claude Status" GATT service, session table, expiry
ui.c / ui.h             the screen itself (idle + accounts/sessions,
                        two visual styles), reusing cached session data so
                        a style toggle can re-render without fresh BLE data
lvgl_port.c / .h        LVGL <-> AXS15231B QSPI glue (from Waveshare's BSP)
rtc_bsp.c / .h          PCF85063 read + build-time seed
i2c_bsp.c / .h          shared I2C bus/device handles (from Waveshare's BSP)
user_config.h           pin map, landscape rotation, BOOT button pin
src/axs15231b/          AXS15231B panel driver (from Waveshare's BSP, unmodified)
src/lcd_bl_bsp/         backlight PWM driver (from Waveshare's BSP, unmodified)
src/fonts/              Caprasimo/Figtree LVGL bitmap fonts, generated + checked in
```

Files marked "from Waveshare's BSP" are vendor board-support code, unmodified
except renaming two lock/unlock functions in `lvgl_port.c` so `ui.c` and
`ble_service.cpp` can safely touch LVGL state outside the LVGL task.

`ui.c` renders each session independently, keyed by `(account, label)` —
there is no cross-session aliasing in the rendering path, which matters when
debugging a "state looks wrong" report: check `~/.claude-status/daemon.log`
(the app's log — connect/disconnect/write-failure tracebacks) before
assuming the firmware is at fault, per `TROUBLESHOOTING.md`'s pattern of
these bugs actually living in the BLE/hook pipeline instead.

### BLE protocol contract

Service UUID `b37ea3bd-9787-472b-b645-f88b0c49c226`; characteristics for
session events, time sync, and session taps (`app/claude_status/config.py`'s UUID
constants **must match** `firmware/ClaudeStatusESP32/ble_service.cpp`
exactly — there's no schema negotiation). Full protocol details (payload
shape, bonding/encryption requirement, session expiry, MTU) are in
`firmware/README.md`'s "BLE protocol" section.

## Design source

Screen layouts originate from a Claude Design mockup (`Claude Status
ESP32.dc.html` in a linked claude.ai/design project, fetched via the
`DesignSync` tool) — when reworking the UI, check that mockup for the
current intended look rather than guessing from the firmware code alone, and
keep `ui.c`'s demo data (`ui_cycle_demo_scene`) in sync with the mockup's own
demo scenes.

## Real bugs and their fixes

`TROUBLESHOOTING.md` at the repo root records every non-obvious problem
actually hit while building this (font rendering, BLE races, hook-ordering
races, esptool flashing gotchas, py2app packaging, etc.) with root cause and
fix — check it before re-debugging something from scratch.
