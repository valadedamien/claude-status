# Claude Status

A physical status display for [Claude Code](https://claude.com/claude-code):
a small ESP32-S3 screen shows, at a glance, which of your Claude Code
sessions — across up to two accounts — are working, waiting on you, or
done. Fed live over BLE by a macOS menu bar app that listens to Claude
Code's own hooks, no polling.

<p align="center"><img src="assets/screen-preview.svg" alt="Preview: two accounts, several sessions, working/waiting/done states" width="560"></p>

*(Rendered from the actual firmware layout/colors and demo data — not a
screen photo, but a faithful preview of the "voyant" style shown above.)*

```
Claude Code hooks  →  companion app (Mac, BLE central)  →  ESP32 (BLE peripheral, screen)
```

## What it does

- **Per-session status, per account**: each Claude Code session shows up as
  its own row — a spinning ring while a tool is running, a blinking dot
  while it's genuinely waiting on you (a permission prompt), a static ring
  once it's done, and a neutral grey static ring if the CLI has just been
  sitting idle for a while (not a blocker — distinct from "waiting" on
  purpose, see `TROUBLESHOOTING.md`). Up to 2 accounts side by side (matched
  via `CLAUDE_CONFIG_DIR`), 3 sessions each.
- **Idle screen**: a clock when nothing's running, seeded from the board's
  RTC and kept accurate by a time sync pushed from the Mac on every
  (re)connect — no Wi-Fi/NTP needed on the board.
- **Two visual styles**, toggleable live with the BOOT button (short press):
  "voyant" (solid-color pills with an icon) and "sous-blocs" (colored blocks
  per session, no icon) — both from the project's Claude Design mockup.
  Long-pressing BOOT instead cycles the same demo data as the mockup, for
  bench testing without the app or BLE at all.
- **Custom embedded fonts** (Caprasimo + Figtree, not LVGL's built-in
  Montserrat) so French accents render correctly.
- **Tap a session** to bring its terminal to the front on the Mac — the
  panel is a touchscreen. Selects the exact tab/window when the terminal
  app supports it (Terminal.app today), falls back to just switching to the
  app otherwise.
- Reacts within a hook firing, not a poll interval — and correctly reflects
  a pending permission prompt even though Claude Code's own hook firing
  order isn't intuitive (see `TROUBLESHOOTING.md`).

## Repo layout

- **`firmware/`** — the ESP32 firmware (Arduino/LVGL v8 UI + NimBLE GATT
  service). Start here for anything screen/hardware-related.
  `firmware/prebuilt/` has a ready-to-flash build if you just want it
  running, no Arduino IDE needed.
- **`app/`** — the macOS menu bar app + Claude Code hook integration. Pairs
  with the board, maps `CLAUDE_CONFIG_DIR` profiles to accounts, and relays
  hook events over BLE.
- **`TROUBLESHOOTING.md`** — real problems hit while building this, and
  their fixes (font rendering, BLE write races, hook-ordering races, esptool
  flashing gotchas...). Check here before re-debugging something from
  scratch.

## Quick start

Grab the pre-built binaries from the
[latest release](https://github.com/valadedamien/claude-status/releases/latest) —
no Arduino IDE, no Python build toolchain:

1. **Flash the board**: unzip `ClaudeStatus-esp32.zip`, `pip install esptool`,
   `./flash.sh`. (Building from source instead: `firmware/README.md`.)
2. **Install the Mac app**: unzip `ClaudeStatus-macos-arm64.zip`, copy both
   `Claude Status.app` and `Claude Status Hook.app` to `/Applications`.
   (Building from source instead: `app/README.md`, step 0.)
3. **Pair, map your account(s)**: launch `Claude Status.app`, pair with the
   board, then **Ajouter un compte (dossier de config)…** for each
   `CLAUDE_CONFIG_DIR` you use — this also wires up the Claude Code hooks
   for that account automatically. Full details (including the one manual
   step for the *default* `~/.claude` profile) in `app/README.md`, steps 2–5.

Power on the board, launch the menu bar app, pair once — the screen then
reflects your Claude Code sessions live.

## Hardware

Targets the Waveshare
[ESP32-S3-Touch-LCD-3.49](https://www.waveshare.com/wiki/ESP32-S3-Touch-LCD-3.49)
specifically (640×172 landscape AXS15231B QSPI panel, PCF85063 RTC) — pin
map and panel init are board-specific, see `firmware/README.md` for details.
