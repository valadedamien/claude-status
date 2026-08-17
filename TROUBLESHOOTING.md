# Troubleshooting / lessons learned

Real problems hit while building and testing this project, each confirmed
against actual hardware/behavior before being written down here — not
guesses. If you're setting this up fresh and hit something weird, check
here first.

## "Characteristic ... was not found!" after flashing new firmware

**Symptom:** the Mac app's log shows `Characteristic <uuid> was not
found!` right after you flash firmware that adds or changes a BLE
characteristic — even though the firmware is definitely running the new
code (you just flashed it).

**Cause:** macOS's CoreBluetooth caches each paired peripheral's discovered
services/characteristics. It won't re-discover them just because the app
reconnects — it needs to be told the GATT table changed, which our
firmware doesn't currently signal.

**Fix:** System Settings → Bluetooth → find the device → **Forget This
Device**, then re-pair via the menu bar app. Needed after *any* firmware
change that touches the BLE service definition (new characteristic, changed
UUID, etc.) — not needed for changes that don't touch `ble_service.cpp`.

**Gotcha confirmed in practice:** it has to be *System Settings'* forget,
not the menu bar app's own **Oublier cet appareil…** — that one only drops
the app's remembered address/disconnects, it doesn't touch CoreBluetooth's
cache, so the characteristic still won't be found afterward. Both are
labeled "forget" in their respective UIs, easy to reach for the wrong one.

## Status updates silently stop applying once a session is "working"

**Symptom:** the first BLE event (e.g. session start) updates the screen
fine, but once a spinner is animating, later events (done/ended) get
written successfully (no error on the Mac side) but the screen doesn't
change.

**Cause:** the AXS15231B panel driver requires `disp_drv.full_refresh = 1`
(the whole 640×172 screen redraws every frame, not just the dirty area).
While a spinner animates, LVGL's render task re-acquires its mutex very
frequently for that redraw — a 50ms wait from the BLE write callback wasn't
always enough to win the race for the lock.

**Fix:** the timeout was bumped to 300ms (`LVGL_LOCK_TIMEOUT_MS` in
`firmware/ClaudeStatusESP32/lvgl_port.h`) — comfortably covers a worst-case
redraw cycle, and a status update isn't latency-sensitive enough for 300ms
to matter. If you add more BLE-triggered UI updates, use that same constant
rather than a fresh short timeout.

## esptool flashes verify correctly but the board boot-loops

**Symptom:** `esptool write-flash` reports every file written and hash
*verified*, but the board just resets forever
(`rst:0x7 (TG0WDT_SYS_RST)`) and never reaches application code.

**Cause:** passing explicit `--flash-mode`/`--flash-size`/`--flash-freq`
values — even ones that look right based on the Arduino IDE board menu's
literal option names — makes esptool repatch the bootloader/app image
headers. A mismatch with what the toolchain actually built corrupts them
enough to crash-loop, despite every byte on flash matching what was
intended to be written.

**Fix:** use `--flash-mode keep --flash-size keep --flash-freq keep` —
each `.bin` already has the correct values baked into its own image header
from the build. Already handled in `firmware/prebuilt/flash.sh`; keep it
that way if you ever hand-roll an esptool command for this board.

## Menu bar app crashes on launch: `AttributeError: 'NoneType' object has no attribute 'removeAllItems'`

**Cause:** a `rumps.MenuItem` only allocates its internal `NSMenu` the
first time something is added to it — `self._menu` stays `None` until
then. Calling `.clear()` on a submenu that's never had an item added
crashes.

**Fix:** wrap the first `.clear()` call in `try/except AttributeError`
(see `_refresh_accounts_menu` in `app/claude_status/menubar.py`).

## `python3 setup.py py2app` fails with `install_requires is no longer supported`

**Cause:** py2app's build command rejects `install_requires` outright, and
setuptools auto-merges `pyproject.toml`'s `[project.dependencies]` into
`install_requires` whenever both files are in the same directory — even
though `setup.py` itself never sets it.

**Fix:** temporarily move `pyproject.toml` out of the way for the build
(see `app/README.md`'s build section for the one-liner). Not needed
otherwise — the venv already has the deps installed, and `setup.py`'s
`packages` option bundles them into the `.app`.

## Bundled `.app` crashes instantly: `ImportError: attempted relative import with no known parent package`

**Cause:** py2app runs whatever script is listed in `APP` directly as
`__main__`, outside its package — so `menubar.py`'s relative imports
(`from . import accounts`) have no package context.

**Fix:** point py2app at `app/app_main.py` (a tiny wrapper doing
`from claude_status.menubar import main`) instead of pointing directly at
`claude_status/menubar.py`. Already set up this way in `app/setup.py`.

## Bluetooth permission and the LaunchAgent

A freshly built `.app` needs macOS to grant it Bluetooth access (backed by
the `NSBluetoothAlwaysUsageDescription` key in `setup.py`'s Info.plist)
the first time it actually touches CoreBluetooth. If `install-launchagent`
is run before the app has ever been launched interactively once, and macOS
needs to prompt for that permission, a background LaunchAgent process may
not be a great place for that prompt to surface.

**Safer order:** launch `Claude Status.app` manually once (double-click, or
`open`), confirm the menu bar icon shows connected, *then* run
`claude-status install-launchagent`.

## Display gets stuck on "ATTEND" (waiting) while a permission-approved tool is actively running

**Symptom:** Claude asks for a permission (screen correctly shows
"waiting"), the user approves it, the tool runs — but the display stays on
"waiting" for the whole duration of that tool call, instead of flipping
back to "working".

**Cause:** `PreToolUse` fires *before* the permission check for a given
tool call, not after. So the real sequence is `PreToolUse` (→ working) →
`PermissionRequest` (→ waiting) → the tool actually runs → nothing. The
original hook mapping (`app/claude_status/hook.py`) deliberately skipped
`PostToolUse`/`PostToolUseFailure`, reasoning that between two tool calls
in the same turn the session is still "working" so there's nothing new to
say — true in general, but it missed that for a *permission-gated* call,
`PostToolUse` is the only event that fires once that tool finishes, and is
therefore the only thing that can clear the stale "waiting".

**Fix:** map `PostToolUse` and `PostToolUseFailure` to `"working"` too (not
just `PreToolUse`). Same reasoning as `PreToolUse` — the turn is still
ongoing, `Stop` is what eventually says "done" — but now a completed
permission-gated tool immediately corrects the display instead of waiting
for the next tool call. Needs the usual two updates: `hook.py`'s
`EVENT_STATUS` dict, and adding `claude-status-hook` to `PostToolUse` /
`PostToolUseFailure` in every `CLAUDE_CONFIG_DIR` profile's
`settings.json` (see the next entry).

## A hook change only reaches sessions running under one `CLAUDE_CONFIG_DIR` profile

**Symptom:** added/edited a `claude-status-hook` entry in
`~/.claude/settings.json`, tested it, works fine — but a session running
under a second account (e.g. `CLAUDE_CONFIG_DIR=~/.claude-perso`, a common
way to run multiple Claude accounts on one machine) never sends anything,
even though `resolve_account()` maps that profile's path correctly and a
manual test event through the socket displays fine.

**Cause:** each `CLAUDE_CONFIG_DIR` profile has its own, entirely separate
`settings.json` — Claude Code doesn't merge them. Editing
`~/.claude/settings.json` only ever affects sessions using the default
config dir.

**Fix:** repeat every hook edit in **each** profile's `settings.json`
(`~/.claude/settings.json`, `~/.claude-perso/settings.json`, etc.) — merge
additively into whatever's already there (e.g. an existing `pet` hook
setup), never overwrite. Takes effect on the *next* session for that
profile, not the current one.

## Custom fonts render as blank text (no crash, board boots fine)

**Symptom:** after switching `ui.c` from the built-in Montserrat fonts to
custom `lv_font_conv`-generated fonts, the board boots normally (BLE
connects, layout renders) but every label is empty — no clock digits, no
account names, no session text.

**Cause:** `lv_font_conv` RLE-compresses glyph bitmaps by default
(`bitmap_format = 1` in the generated `.c`), but `LV_USE_FONT_COMPRESSED`
was `0` in `lv_conf.h` — LVGL silently skips glyphs it can't decompress
instead of erroring.

**Fix:** set `LV_USE_FONT_COMPRESSED 1` in `firmware/lv_conf.h`. Don't
regenerate fonts with `--no-compress` instead — that roughly doubles the
`.c` file size for no benefit once compression support is on.

## Editing `firmware/lv_conf.h` has no effect on the next build

**Symptom:** changed a setting in `firmware/lv_conf.h` (e.g. the font
compression fix above), recompiled, and `arduino-cli upload` reports "No
changed sectors found" — the binary is bit-for-bit identical to before the
edit, as if nothing changed.

**Cause:** arduino-cli/Arduino IDE don't read `lv_conf.h` from this repo at
all — they read `~/Documents/Arduino/libraries/lv_conf.h`, a separate copy
you place there once during setup (see `firmware/README.md` step 2). Editing
the repo's copy only updates the file that gets copied *next* time someone
sets up the project from scratch.

**Fix:** after editing `firmware/lv_conf.h`, re-copy it over the deployed
one before rebuilding:
```sh
cp firmware/lv_conf.h ~/Documents/Arduino/libraries/lv_conf.h
arduino-cli compile --clean --fqbn "$FQBN" --output-dir /tmp/fwbuild firmware/ClaudeStatusESP32
```
`--clean` matters here too — without it, arduino-cli's sketch build cache
can keep object files compiled against the old config.

## Idle clock shows a wrong, oddly-specific time (not a clean timezone offset)

**Cause:** `rtc_bsp_init()` only seeds the onboard PCF85063 RTC from the
firmware's build time when its oscillator-stop flag says the stored time is
invalid. A board that already had *some* time programmed into it before you
ever touched it (e.g. factory testing) never trips that guard, so it just
keeps ticking from whatever wrong value was already there.

**Fix:** this self-heals now that the companion app pushes the Mac's real
time over BLE on every (re)connect (`BleLink.send_time_sync`, called from
`bridge.py`'s resync loop) — so as long as the app has connected at least
once, the RTC is correct. A board that's never been BLE-synced and has a
stale factory time would need a one-time forced correction — see
`rtc_bsp.c`'s git history for how that was done (temporarily bypass the
OS-flag guard for exactly one flash, then revert).

## Two sessions on one account show confused/merged status ("both change together")

**Symptom:** with 2 Claude Code sessions open on the same account, putting
one into "waiting" appears to change the displayed status of both sessions —
looks like a rendering bug, but `ui.c`/`ble_service.cpp` render each session
independently by `(account, label)` key with no aliasing.

**Cause:** `~/.claude-status/daemon.log` showed the real cause — right after
a BLE reconnect (e.g. right after reflashing the board, which reboots the
peripheral), a burst of queued hook events all called
`BleLink.send_event()` concurrently. bleak's CoreBluetooth backend isn't
safe against concurrent overlapping `write_gatt_char()` calls on the same
characteristic — `PeripheralDelegate.write_characteristic`'s internal
per-write bookkeeping dict raced and threw `KeyError: <handle>`, repeated
~24 times in one burst, corrupting/dropping updates.

**Fix:** serialize all writes (`send_event`, `send_time_sync`) and the
connect path through `BleLink`'s existing `asyncio.Lock` — previously that
lock only guarded the connect branch inside `ensure_connected()`, not the
actual `write_gatt_char()` calls. See `_ensure_connected_locked()` in
`app/claude_status/ble.py`: it assumes the caller already holds the lock
(asyncio.Lock isn't reentrant, so `send_event`/`send_time_sync` call this
helper directly rather than the public `ensure_connected()`).

## Serializing BLE writes with a lock silently froze *all* future status updates

**Symptom:** right after adding the lock above, statuses stopped updating
entirely — no errors in the log, screen just stops reflecting new events.

**Cause:** the lock fix above has no timeout on `write_gatt_char()` itself
(only `connect()` has one, via `CONNECT_TIMEOUT_S`). If a single write gets
stuck waiting for a response that never arrives, it holds `self._lock`
forever — and since every future event now funnels through that same lock,
the whole pipeline freezes silently (a stuck write used to only block one
event; serializing made a stuck write block *everything after it too*).

**Fix:** wrap the `write_gatt_char()` calls in `asyncio.wait_for(...,
timeout=WRITE_TIMEOUT_S)` (5s) in both `send_event()` and `send_time_sync()`
— a stuck write now fails cleanly, drops `self._client` to force a fresh
reconnect, and releases the lock instead of holding it forever.

## Adding an account via the menu bar app doesn't make its sessions show up

**Symptom:** you pick a new `CLAUDE_CONFIG_DIR` folder via **Ajouter un
compte…**, give it a label, and its sessions never appear on the display —
same symptom as the very first bug this project hit (`claudep` never
showing up), except now for whatever account you just added.

**Cause:** `on_add_account()` in `menubar.py` used to only write the
folder → label mapping to `accounts.json` (used for *display*, resolving
which label a session belongs to) — it never touched that folder's own
`settings.json` to actually wire up `claude-status-hook`. Since each
`CLAUDE_CONFIG_DIR` profile has a fully separate `settings.json` (see the
next entry), the mapping existed but nothing ever fired the hook for
sessions under that profile.

**Fix:** `menubar.py` now calls `claude_status/hooks_install.py`'s
`install_hooks()` right after `add_account()` (and `uninstall_hooks()` on
removal) — additive, idempotent merge/removal tagged by the fixed
`HOOK_COMMAND` path (`config.py`), same marker-based approach as the
sibling `claude-pet` project's own hook installer. Also: hook commands used
to point at a dev venv path (`.venv/bin/claude-status-hook`), which only
worked on the machine that venv was created on — there's now a separate,
much lighter `Claude Status Hook.app` (built via `setup_hook.py`) at a
fixed `/Applications/...` path specifically so `settings.json` entries
don't depend on where a repo checkout happens to live.

## The compiled firmware binary leaks the builder's home directory

**Symptom:** `strings firmware/prebuilt/app.bin | grep /Users/` shows full
absolute source paths, e.g. `/Users/<realname>/Documents/GitHub/esp32/...`
and `/Users/<realname>/Documents/Arduino/libraries/...` — not a credential
leak, but reveals a real name/username in a binary meant to be shared.

**Cause:** GCC embeds the compiler invocation's absolute source paths into
`__FILE__` macro expansions (used by `assert()` and panic/abort handlers)
and debug info by default — arduino-cli doesn't strip these.

**Fix:** pass `-ffile-prefix-map=$HOME=/build` via
`--build-property "compiler.c.extra_flags=..."` and the `.cpp` equivalent
(see the compile command above) — remaps every embedded path under `$HOME`
to a generic `/build/...` prefix instead. Verify with
`strings <binary> | grep -i /Users/` before handing out or committing a
prebuilt binary.

## `Stop hook error: /bin/sh: /Applications/Claude: No such file or directory`

**Symptom:** every hook silently fails (not just `Stop` — that's just the
one event Claude Code happens to surface an error for in the transcript),
sessions never appear on the display, `daemon.log` shows nothing at all for
that session even though the hooks are correctly present in `settings.json`.

**Cause:** Claude Code runs a hook's `command` string through `/bin/sh -c`,
not as a literal argv array. `config.py`'s `HOOK_COMMAND` — the fixed path
to `Claude Status Hook.app` — contains spaces (`.app` bundle names always
do: `Claude Status Hook.app`), and was written into `settings.json`
unquoted. The shell word-splits it on the spaces and tries to execute
`/Applications/Claude` (with `Status`, `Hook.app/Contents/...` etc. as
bogus arguments), which doesn't exist.

**Fix:** `config.py` now builds `HOOK_COMMAND` with `shlex.quote(...)`
around the path, so the value written into `settings.json` is a properly
shell-quoted single token. Verify a fix like this against the *actual*
invocation mechanism, not just calling the binary directly from a shell
prompt — direct invocation (`"$path" args`) bypasses the word-splitting
this bug lives in entirely, so it can look fine in a quick manual test and
still be completely broken for real hook firings. Test with
`/bin/sh -c "$COMMAND"` specifically, matching how Claude Code actually
invokes it.

## One account with 4+ sessions can starve the other account's display

**Symptom:** with 2 accounts active, one account running lots of sessions
(4 or more distinct ones) could make the *other* account's sessions
disappear or fail to appear ("table full" behavior), even though that other
account was well under its own 3-session limit.

**Cause:** the firmware's shared session table (`ble_service.cpp`,
`SESSION_TABLE_SIZE` = `UI_MAX_ACCOUNTS * UI_MAX_SESSIONS_PER_ACCOUNT` = 6
slots total) only enforced the 3-per-account cap at *render* time
(`apply_sessions_locked()`), not at *allocation* time
(`find_free_entry()`). A single account could claim more than 3 of the 6
slots — the extras just never rendered, but they weren't freed either,
leaving fewer slots for the other account.

**Fix:** added `count_entries_for_account()` and check it before admitting
a *new* (account, label) pair — if that account is already at
`UI_MAX_SESSIONS_PER_ACCOUNT`, the new session is dropped the same way a
genuinely full table already was, instead of claiming a shared slot.
Updates to an already-tracked session (found via `find_entry`) are
unaffected.

## BLE stays disconnected for a long time after the Mac wakes from sleep

**Symptom:** after closing the lid / letting the Mac sleep and waking it
back up, the display doesn't reconnect for several minutes — in one
observed case, `~/.claude-status/daemon.log` showed **22 minutes** of
`connect failed: Device with address <uuid> was not found`, retried every
~15-20s, before it finally succeeded on its own.

**Cause:** `BleLink._ensure_connected_locked()` connected by address
directly (`BleakClient(self._address, ...)`), which on macOS resolves via
`CBCentralManager.retrievePeripheralsWithIdentifiers`. After a sleep/wake
cycle, CoreBluetooth can take a surprisingly long time before that call
recognizes an already-paired peripheral again — the reconnect loop itself
was working correctly (retrying forever, never giving up), the OS was just
slow to make the device findable that way.

**Fix:** scan for the device first (`BleakScanner.find_device_by_address`)
and connect using the freshly-discovered `BLEDevice` object instead of the
bare address string — an active scan reliably re-discovers the peripheral
much faster than the identifier-lookup path. Doesn't meaningfully slow down
the normal case (device found well within the scan timeout when everything's
fine). Not fully reproducible on demand (depends on macOS's own post-sleep
Bluetooth state), so if this recurs, check `daemon.log` for the exact
failure pattern before assuming the fix regressed.

## Display flashes back to "ATTEND" right after a turn correctly showed "TERMINÉ"

**Symptom:** intermittently, a session that just finished (showing
"TERMINÉ") flips back to "ATTEND" (waiting) a little while later, even
though nothing is actually pending — no permission prompt, nothing blocked.

**Cause:** `hook.py` mapped the `Notification` hook's `idle_prompt`
`notification_type` to `"waiting"`, same as a real `permission_prompt`. But
`idle_prompt` just means "the CLI has been sitting idle for a while" — not a
blocking request — and Claude Code's docs don't guarantee it can't fire
*after* `Stop` already marked the turn "done". So an idle nudge could
silently overwrite a correct "done" with a misleading "waiting".

**Fix:** gave `idle_prompt` its own status, `"idle"` (grey pill/block,
"INACTIF", no blink, static ring icon — same icon as "done", distinct
color), instead of reusing `"waiting"`. Only `permission_prompt` (and the
standalone `PermissionRequest` hook) map to the real blocking `"waiting"`
now. Touches `hook.py` (`NOTIFICATION_STATUS`), `bridge.py`
(`VALID_STATUSES`), and the firmware (`UI_SESSION_IDLE` in `ui.h`/`ui.c`,
`"idle"` in `ble_service.cpp`'s `parse_status()`).

## `PreToolUse` can flip the display to "working" before a permission prompt is actually approved

**Cause:** confirmed by a sibling project, `claude-pet`'s `CLAUDE.md`
(empirically measured with a timing log): `PreToolUse` fires *before* the
user actually approves a pending permission request, not after — so a naive
`hook_event_name -> status` mapping (`app/claude_status/hook.py`'s
`EVENT_STATUS`) can overwrite a correct "waiting" with "working" before
anything has actually started running.

**Fix:** `hook.py` tags `PreToolUse` events with `"skip_if_waiting": true` in
the payload it sends to the daemon; `bridge.py`'s
`SessionState.set_status()` honors that flag by no-op'ing if the session's
current status is already `"waiting"`. Only `PostToolUse`/
`PostToolUseFailure` (which can only fire once the tool truly executed) are
allowed to clear "waiting" — unaffected by this flag. Robust to residual
out-of-order arrival between `PermissionRequest` and `PreToolUse`, since
`PermissionRequest` always applies unconditionally.
