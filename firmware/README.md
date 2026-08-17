# Claude Status — firmware (ESP32-S3-Touch-LCD-3.49)

Reproduces `Claude Status ESP32.dc.html` on real hardware: a Waveshare
[ESP32-S3-Touch-LCD-3.49](https://www.waveshare.com/wiki/ESP32-S3-Touch-LCD-3.49)
(640×172 landscape, AXS15231B QSPI panel).

**Just want to flash it, not build it?** See `prebuilt/README.md` — flashes
in one command with just `pip install esptool`, no Arduino IDE needed.

The board advertises a BLE GATT service ("Claude Status") that a paired app
(an Electron menu-bar app, forwarding Claude Code hook events — not built
yet) writes session updates to. The BOOT button still cycles the same three
demo states as the design mockup (idle / 1 compte / 2 comptes), for bench
testing without the app.

## 1. Arduino IDE setup

- Arduino IDE 2.x.
- Boards Manager → install **"esp32" by Espressif Systems**, version 3.x
  (the board options below — USB Mode, Zigbee Mode — only exist on the 3.x
  core).
- Board: **ESP32S3 Dev Module**.

## 2. LVGL library

The sketch uses LVGL v8, taken from Waveshare's
[ESP32-S3-Touch-LCD-3.49](https://github.com/waveshareteam/ESP32-S3-Touch-LCD-3.49)
repo (`Arduino_Libraries/lvgl8/`), with a couple of extra font sizes enabled
for this UI.

1. Download that repo and copy `Arduino_Libraries/lvgl8/lvgl` into your
   Arduino libraries folder, so you end up with
   `~/Documents/Arduino/libraries/lvgl/`.
2. Copy **this repo's** `firmware/lv_conf.h` (not Waveshare's) to
   `~/Documents/Arduino/libraries/lv_conf.h` — a sibling of the `lvgl/`
   folder. It's their stock config with a larger `LV_MEM_SIZE` and
   `LV_USE_FONT_COMPRESSED` turned on (required by the custom fonts below —
   see "Fonts" section). **This is a copy, not a symlink** — if you edit
   `firmware/lv_conf.h` later, re-copy it here before rebuilding, or the
   build will silently keep using the old settings (see
   `TROUBLESHOOTING.md`).

SensorLib is **not** needed — the RTC is read with a handful of direct I2C
register accesses in `rtc_bsp.c`, no vendor sensor library required.

## 3. BLE + JSON libraries

Both via Library Manager (search by name, install latest):

- **NimBLE-Arduino** by h2zero (tested against 2.5.1) — lighter and more
  reliable than the stock ESP32 Bluedroid BLE stack, which matters here
  since LVGL's framebuffers already claim a good chunk of RAM.
- **ArduinoJson** by Benoit Blanchon (v7 API — `JsonDocument`, not the older
  `StaticJsonDocument`).

## 4. Board settings (Tools menu)

| Setting | Value |
|---|---|
| USB CDC On Boot | Enabled |
| CPU Frequency | 240MHz (WiFi) |
| Flash Mode | QIO 80MHz |
| Flash Size | 16MB (128Mb) |
| Partition Scheme | 16M Flash (3MB APP/9.9MB FATFS) |
| PSRAM | OPI PSRAM |
| Upload Mode | UART0 / Hardware CDC |
| USB Mode | Hardware CDC and JTAG |
| Upload Speed | 921600 |

## 5. Flash it

Open `ClaudeStatusESP32/ClaudeStatusESP32.ino` and upload.

On first boot (or any boot where the onboard PCF85063 RTC lost its time
reference — no coin cell, or first power-up) the clock is seeded from the
firmware's build time, so the idle screen shows a real time without needing
Wi-Fi/NTP.

## Using it

- Boots straight to the idle screen (clock + "Aucune conversation en
  cours") and starts advertising over BLE as `ClaudeStatus-XXXX` (XXXX is
  derived from the chip's MAC, stable per board).
- **BOOT button**: cycles idle → 1 compte actif → 2 comptes actifs → idle,
  using the same canned accounts/sessions as the design mockup — works
  regardless of BLE connection state, handy for bench testing.
- Working sessions show a spinning ring, sessions waiting on you blink,
  finished ones show a static ring, and idle ones show the same static ring
  on a neutral grey background — same palette and behavior as
  `Claude Status ESP32.dc.html`.
- **Tap a session** (the panel is a touchscreen) to bring the terminal/editor
  that owns it to the front on the paired Mac — see the `session_tap`
  characteristic below. Best-effort: no-ops silently if nothing's paired/
  subscribed, or if the app-side process lookup fails.

## BLE protocol

Service UUID `b37ea3bd-9787-472b-b645-f88b0c49c226`, three characteristics:

| Characteristic | UUID | Direction |
|---|---|---|
| `session_event` | `561bd160-e6eb-48b2-b218-0abe70e817be` | app → board (write) |
| `time_sync` | `ec6d9b00-f9ba-4e40-a792-1e7c1923dfd1` | app → board (write) |
| `session_tap` | `718735ee-df82-4656-be34-61a4785b7a20` | board → app (notify) |

The link must be bonded + encrypted before a write is accepted
(`WRITE_ENC`) — pairing is "Just Works" (bonding + LE Secure Connections,
no MITM protection, so no PIN/passkey prompt on either side). A central
that hasn't paired gets a GATT-level write error.

Each write is one JSON event, one session at a time:

```json
{"account": "compte-perso", "session": "Session 1", "status": "working"}
```

- `status`: `"working"` (spinning ring) | `"waiting"` (blinking dot) |
  `"done"` (static ring) | `"idle"` (static ring, neutral grey — CLI sitting
  idle, not a blocker) | `"ended"` (removes that session).
- `account` / `session` are free text, truncated to 31 chars. The firmware
  groups sessions by `account`; the first distinct account name it sees
  gets the sage accent, the second gets the terracotta one — a third
  distinct account is dropped (matches the mockup's 2-column layout).
- Sessions not refreshed for 15 minutes are dropped automatically (in case
  the app crashes without sending `"ended"`), and the whole table is
  cleared — reverting to the idle screen — the instant the BLE connection
  drops.
- Malformed JSON or an unrecognized `status` is ignored (no-op), not
  applied — the firmware never guesses.

`session_tap` (notify): the board sends `{"account": "compte-perso",
"session": "Session 1"}` when that session's pill/block is tapped on the
touchscreen — no `status` field, since it's not a state change. Not sent at
all unless a central has subscribed (`ble_service_notify_tap()` is a no-op
otherwise); the app subscribes automatically on every (re)connect if it
knows how to act on taps.

Payloads are small by design (one session per write) specifically to avoid
any BLE MTU/fragmentation handling; a central connecting for the first time
should still let the OS negotiate the largest MTU it can (the firmware
advertises a preferred MTU of 247), but even the default ~20-byte MTU only
becomes a problem with unusually long account/session names.

## Fonts

The UI uses the same two Google Fonts as the design mockup (`_ds/organic-.../styles.css`),
not LVGL's built-in Montserrat: **Caprasimo** (clock, account names — the
mockup's `--font-heading`) and **Figtree** (session labels, status text,
idle caption — `--font-body`). Both OFL-licensed, freely embeddable.

They're pre-converted to LVGL bitmap fonts under `ClaudeStatusESP32/src/fonts/`
(`caprasimo_56`, `caprasimo_15`, `figtree_12`, `figtree_11` — sized to match
the mockup exactly) and checked into the repo as generated `.c` sources, so
you don't need Node/`lv_font_conv` just to build the firmware. Character set
is ASCII printable + Latin-1 supplement (0x20-0x7E, 0xA0-0xFF), which covers
French accents (`é`, `è`, `à`...) — unlike Montserrat, which is ASCII-only.

To regenerate them (e.g. after changing sizes or the character range):

```sh
npx lv_font_conv --font Caprasimo-Regular.ttf --symbols "0123456789:" \
  --size 56 --bpp 4 --format lvgl --lv-font-name caprasimo_56 --lv-include "lvgl.h" \
  -o ClaudeStatusESP32/src/fonts/caprasimo_56.c

npx lv_font_conv --font Caprasimo-Regular.ttf --range "0x20-0x7E,0xA0-0xFF" \
  --size 15 --bpp 4 --format lvgl --lv-font-name caprasimo_15 --lv-include "lvgl.h" \
  -o ClaudeStatusESP32/src/fonts/caprasimo_15.c

npx lv_font_conv --font Figtree-Variable.ttf --range "0x20-0x7E,0xA0-0xFF" \
  --size 12 --bpp 4 --format lvgl --lv-font-name figtree_12 --lv-include "lvgl.h" \
  -o ClaudeStatusESP32/src/fonts/figtree_12.c

npx lv_font_conv --font Figtree-Variable.ttf --range "0x20-0x7E,0xA0-0xFF" \
  --size 11 --bpp 4 --format lvgl --lv-font-name figtree_11 --lv-include "lvgl.h" \
  -o ClaudeStatusESP32/src/fonts/figtree_11.c
```

- `--lv-include "lvgl.h"` matters: the default output picks between
  `"lvgl.h"` and `"lvgl/lvgl.h"` via a macro, and the second form doesn't
  resolve here (Arduino puts the lvgl library's own root — where `lvgl.h`
  lives directly — on the include path, not a `lvgl/` subfolder).
- Source TTFs: `Caprasimo-Regular.ttf` from
  `github.com/google/fonts/blob/main/ofl/caprasimo/Caprasimo-Regular.ttf`,
  `Figtree-Variable.ttf` from
  `github.com/google/fonts/blob/main/ofl/figtree/Figtree%5Bwght%5D.ttf`
  (lv_font_conv reads the variable font's default instance directly, no
  need to pin a static weight).
- The `fonts/` folder must live under `ClaudeStatusESP32/src/` specifically
  — Arduino only auto-compiles a sketch's top-level `.c`/`.cpp` files plus
  anything under a `src/` subfolder (same reason `src/axs15231b/` and
  `src/lcd_bl_bsp/` are laid out that way); a `fonts/` folder at the sketch
  root would silently not get compiled.
- After regenerating, make sure `LV_USE_FONT_COMPRESSED 1` is set in
  `lv_conf.h` (both the repo copy and the deployed one — see step 2 above).
  `lv_font_conv` RLE-compresses glyph bitmaps by default, and LVGL silently
  renders blank text instead of erroring if that support isn't compiled in.

## Source layout

```
ClaudeStatusESP32/
  ClaudeStatusESP32.ino   setup/loop, BOOT button, clock refresh
  ble_service.cpp / .h    "Claude Status" GATT service, session table, expiry
  ui.c / ui.h             the actual screen (idle + accounts/sessions)
  lvgl_port.c / .h        LVGL <-> AXS15231B QSPI glue (from Waveshare's BSP)
  rtc_bsp.c / .h          PCF85063 read + build-time seed
  i2c_bsp.c / .h          shared I2C bus/device handles (from Waveshare's BSP)
  user_config.h           pin map, landscape rotation, BOOT button pin
  src/axs15231b/          AXS15231B panel driver (from Waveshare's BSP)
  src/lcd_bl_bsp/         backlight PWM driver (from Waveshare's BSP)
  src/fonts/              Caprasimo/Figtree LVGL fonts (see "Fonts" above)
```

The files noted "from Waveshare's BSP" are the board-specific glue code from
their official example repo, needed to drive this exact panel/driver IC —
unmodified except renaming two lock/unlock functions in `lvgl_port.c` so
`ui.c` and `ble_service.cpp` can safely touch LVGL outside the LVGL task.
