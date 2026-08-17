"""Paths and constants shared by the daemon, the CLI and the hook script.

Kept dependency-free (no bleak import here) so that `hook.py` — invoked on
every Claude Code hook firing — stays as fast and lightweight as possible.
"""
import shlex
from pathlib import Path

APP_DIR = Path.home() / ".claude-status"
SOCKET_PATH = APP_DIR / "daemon.sock"
DEVICE_FILE = APP_DIR / "device.json"  # remembers the paired ESP32's BLE address
LOG_FILE = APP_DIR / "daemon.log"

# Must match firmware/ClaudeStatusESP32/ble_service.cpp exactly.
SERVICE_UUID = "b37ea3bd-9787-472b-b645-f88b0c49c226"
SESSION_EVENT_CHAR_UUID = "561bd160-e6eb-48b2-b218-0abe70e817be"
TIME_SYNC_CHAR_UUID = "ec6d9b00-f9ba-4e40-a792-1e7c1923dfd1"
SESSION_TAP_CHAR_UUID = "718735ee-df82-4656-be34-61a4785b7a20"  # notify: ESP32 -> app, tapped session
DEVICE_NAME_PREFIX = "ClaudeStatus-"

DEFAULT_ACCOUNT = "default"
MAX_FIELD_LEN = 31  # matches SESSION_FIELD_LEN-1 in the firmware
MAX_SESSION_ID_LEN = 64  # Claude Code session_ids are UUIDs (36 chars); generous headroom

# Fixed, predictable path to the standalone hook executable (see
# setup_hook.py) — this is what every settings.json's claude-status-hook
# command should point to. Fixed rather than discovered from a dev venv
# location so hook config is portable across machines and doesn't break if
# a repo checkout is moved/deleted after the app is installed.
#
# shlex.quote() matters here and is not optional: Claude Code runs `command`
# through `/bin/sh -c`, and the path contains spaces (".app" bundle names
# always do) — an unquoted path gets word-split by the shell, which then
# tries to run "/Applications/Claude" and fails with "No such file or
# directory". Every hook event silently failed this way until this was
# added (see TROUBLESHOOTING.md).
HOOK_COMMAND = shlex.quote("/Applications/Claude Status Hook.app/Contents/MacOS/Claude Status Hook")
