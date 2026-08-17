# Claude Status — companion app

Bridges Claude Code hooks to the `firmware/` ESP32 display over BLE.

```
Claude Code hook fires  →  claude-status-hook (fast, one-shot)
                                 │  resolves account from CLAUDE_CONFIG_DIR
                                 │  (accounts.json), writes a tiny JSON line
                                 │  to a local Unix socket
                                 ▼
                     menu bar app / claude-status run  (stays running)
                                 │  keeps one BLE connection open, maps
                                 │  session_id -> "Session N" per account
                                 ▼
                        ESP32 (firmware/) — see its README's "BLE protocol"
```

The daemon (headless, or embedded in the menu bar app) exists so hooks stay
instant: a hook is a short-lived process fired synchronously by Claude Code,
and opening a fresh BLE connection on every tool call would be slow and
would stall Claude Code while it happens. Hooks just drop a message on a
local socket instead.

Just want it running? Grab `ClaudeStatus-macos-arm64.zip` from the
[latest release](https://github.com/valadedamien/claude-status/releases/latest),
copy both `.app` bundles it contains to `/Applications`, and skip to step 2
— no Python toolchain needed. Step 0 below is only for building from source.

## 0. Build the app (optional — skip for dev mode, or if using the release build)

Two separate apps, both via py2app:

```sh
cd app
python3 -m venv .venv && source .venv/bin/activate
pip install -e . py2app
mv pyproject.toml pyproject.toml.bak
python3 setup.py py2app        # -> dist/Claude Status.app (menu bar UI)
python3 setup_hook.py py2app   # -> dist/Claude Status Hook.app (hook target)
mv pyproject.toml.bak pyproject.toml
cp -R "dist/Claude Status.app" "dist/Claude Status Hook.app" /Applications/
```

(The `pyproject.toml` shuffle is required for both builds — py2app's
`py2app` command rejects `install_requires` outright, and setuptools
auto-populates that from `pyproject.toml`'s `dependencies` when both files
are in the same directory.)

`Claude Status.app` is the real, double-clickable app you'd hand to a
colleague — `install-launchagent` (step 4) automatically prefers it if
present in `/Applications`, falling back to the venv script otherwise.
`Claude Status Hook.app` is never opened directly; it exists purely so
`command` entries in `settings.json` can point at one fixed, predictable
path (`/Applications/Claude Status Hook.app/Contents/MacOS/Claude Status Hook`,
see `claude_status/config.py`'s `HOOK_COMMAND`) instead of a dev venv
location that would break if the repo checkout ever moves. It's
intentionally a separate, much lighter build (no rumps/bleak/PyObjC) since
`hook.py` only touches the filesystem and a Unix socket.

## 1. Install (dev mode)

```sh
cd app
python3 -m venv .venv && source .venv/bin/activate
pip install -e .
```

Installs three commands:
- `claude-status-menubar` — the app you actually launch day-to-day: shows
  BLE connection status and lets you map project folders to accounts.
- `claude-status` — CLI: `pair`, `run` (headless daemon), `status`,
  `install-launchagent` / `uninstall-launchagent`.
- `claude-status-hook` — dev-mode equivalent of `Claude Status Hook.app`
  (step 0), useful for manual testing (`echo '{...}' | claude-status-hook`).
  Actual `settings.json` hook wiring (step 5) always points at the compiled
  `Claude Status Hook.app`, not this venv script — build it once via step 0
  even if you're otherwise running everything else in dev mode.

## 2. Pair with the ESP32

Power on the board (it starts advertising as `ClaudeStatus-XXXX`
immediately), launch the menu bar app once (`claude-status-menubar`), click
its icon → **Rechercher un appareil…**, and pick it (auto-picked if only one
is found). No PIN/passkey step — actual BLE bonding happens transparently
on the first write (macOS auto-pairs when a characteristic requires
encryption).

The CLI equivalent is `claude-status pair`, if you'd rather script it.

## 3. Map Claude accounts

Multiple Claude accounts on one machine are normally set up as distinct
`CLAUDE_CONFIG_DIR` profiles (e.g. the default `~/.claude`, plus something
like `~/.claude-perso` for a personal account) — hook subprocesses inherit
that env var from whatever shell launched `claude`, so that's what's used
to tell accounts apart. There's no other way to do this: Claude Code
doesn't put an account identifier in the hook JSON, and doesn't set a
`CLAUDE_CONFIG_DIR`-equivalent itself either.

Click the menu bar icon → **Ajouter un compte (dossier de config)…**, pick
the `CLAUDE_CONFIG_DIR` folder for that account (it's a dotfolder — the
picker shows hidden files), and give it a label. A session whose
`CLAUDE_CONFIG_DIR` isn't unset or doesn't match any mapping falls back to
Claude Code's own default (`~/.claude`) for matching purposes, and shows up
as `"default"` on the display if that default itself isn't mapped either.

This also installs the `claude-status-hook` entries into that folder's own
`settings.json` automatically (`claude_status/hooks_install.py`, additive
merge — your existing hooks on the same or other events are left alone).
Removing an account mapping (click it in the **Comptes** submenu) uninstalls
those entries symmetrically. Step 5 below only matters if you're wiring up
the *default* `~/.claude` profile (never added as an explicit account) or
prefer to do it by hand.

Stick to plain ASCII in account labels — the firmware's built-in LVGL font
only has ASCII glyphs, so accented characters render as a blank box
(`compte-perso`/`compte-travail` are fine as-is; `Étienne` would show `É`
as a box).

## 4. Run at login

```sh
claude-status install-launchagent
```

Installs `~/Library/LaunchAgents/com.claude-status.menubar.plist` pointed
at *this* install's `claude-status-menubar` binary, loads it immediately,
and sets `RunAtLoad` + `KeepAlive` (restarts on crash, but not in a loop if
it exits cleanly). Logs go to `~/.claude-status/daemon.log`. Remove it with
`claude-status uninstall-launchagent`.

## 5. Wire up Claude Code hooks

Adding an account via the menu bar app (step 3) already does this for that
profile's `settings.json`. This step is only needed for the **default**
`~/.claude` profile (since it's never "added as an account" — everything
that isn't explicitly mapped already resolves to it) or if you'd rather do
it by hand / without the menu bar app running:

```sh
python3 -c "from claude_status.hooks_install import install_hooks; install_hooks('~/.claude')"
```

or merge `hooks/settings.snippet.json` into `~/.claude/settings.json`
yourself — **merge**, don't overwrite, if you already have hooks configured
there. Its `command` already points at the fixed
`Claude Status Hook.app` path (step 0) — no per-machine editing needed.

Mapping, mirroring the firmware's three visual states:

| Hook event | Condition | Status sent |
|---|---|---|
| `SessionStart` | — | `done` (session appears on screen the moment it opens) |
| `PreToolUse` | any tool | `working`, unless a `waiting` status is already pending for this session (see below) |
| `PostToolUse` / `PostToolUseFailure` | any tool | `working` |
| `PermissionRequest` | — | `waiting` |
| `Notification` | `notification_type` is `permission_prompt` | `waiting` (a real blocking prompt) |
| `Notification` | `notification_type` is `idle_prompt` | `idle` (CLI sitting idle a while — not a blocker, shown as a neutral grey "INACTIF", distinct from `waiting`) |
| `Stop` | — | `done` |
| `SessionEnd` | — | `ended` (session removed from the display) |

`PreToolUse` fires before the user actually approves a pending permission
prompt, not after — so it must never overwrite a "waiting" status with
"working" before anything has actually started running. `hook.py` tags
`PreToolUse` events with `skip_if_waiting`, and `bridge.py`'s
`SessionState.set_status()` no-ops on them while the session is already
"waiting"; only `PostToolUse`/`PostToolUseFailure` (which can only fire once
the tool truly executed) are allowed to clear it. See `TROUBLESHOOTING.md`
for how this was found (credit: the same race was independently discovered
and fixed in the sibling `claude-pet` project).

## 6. Tap a session to focus its terminal

Tapping a session's pill/block on the ESP32's touchscreen notifies the app
(`session_tap` characteristic), which brings the terminal/editor that owns
it to the front (`claude_status/focus.py`) — same trick as the sibling
`claude-pet` project: walk up the process tree from the `claude` CLI's PID
to the nearest ancestor that's a real `.app` bundle, then ask System Events
to make it frontmost.

**First tap will likely prompt for Automation permission** — macOS asks
before letting one app control another via AppleScript/System Events.
Grant it (System Settings → Privacy & Security → Automation → Claude
Status → allow System Events, and Terminal if you use it) or taps will
silently no-op.

For **Terminal.app** specifically, it goes one step further: since several
Claude Code conversations often run as different *tabs* of the same
window, bringing just the app forward isn't enough — `focus.py` matches
the tapped session's tty (`ps -o tty=`) against each open tab's `tty`
AppleScript property and selects the exact one. Other terminal apps (iTerm2,
VS Code's integrated terminal, …) fall back to just switching to the app;
add an entry to `focus.py`'s `_TAB_FOCUSERS` to give one of them the same
tab-level targeting.

## Headless mode (optional)

`claude-status run` runs the same bridge without the menu bar UI — same
pairing file, same account mappings, just no way to (re)pair or edit folder
mappings from it (use the CLI / menu bar app for that first). Not needed
unless you specifically want to run this on a machine without a GUI
session.

## Troubleshooting

- `claude-status status` shows the currently paired device.
- Logs (`~/.claude-status/daemon.log`, whether from the menu bar app or
  `claude-status run`) show connect failures, write failures, and resyncs
  at INFO/WARNING.
- If the screen never leaves idle: check the menu bar icon shows ● (not ◌
  "not paired" or ○ "searching"); check `~/.claude/settings.json` actually
  has the hooks merged in (not just present in this repo's snippet); check
  the shell `claude` was launched from actually has `CLAUDE_CONFIG_DIR` set
  to one of your mapped folders — unmapped sessions still work, they just
  show up as `"default"`.
