"""Installs/removes a macOS LaunchAgent so the menu bar app starts
automatically at login and restarts itself if it crashes."""
from __future__ import annotations

import shutil
import subprocess
import sys
from pathlib import Path

from .config import APP_DIR, LOG_FILE

LABEL = "com.claude-status.menubar"
PLIST_PATH = Path.home() / "Library" / "LaunchAgents" / f"{LABEL}.plist"

PLIST_TEMPLATE = """<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>Label</key><string>{label}</string>
  <key>ProgramArguments</key>
  <array>
    <string>{bin_path}</string>
  </array>
  <key>RunAtLoad</key><true/>
  <key>KeepAlive</key>
  <dict>
    <key>SuccessfulExit</key><false/>
  </dict>
  <key>StandardOutPath</key><string>{log_file}</string>
  <key>StandardErrorPath</key><string>{log_file}</string>
</dict>
</plist>
"""


APP_BUNDLE_BIN = Path("/Applications/Claude Status.app/Contents/MacOS/Claude Status")


def _find_bin(name: str) -> str | None:
    # Prefer a real installed .app bundle (built with `python3 setup.py
    # py2app`, see setup.py) — that's the one a double-click launches too,
    # so it's the one worth pointing the LaunchAgent at once it exists.
    if APP_BUNDLE_BIN.exists():
        return str(APP_BUNDLE_BIN)
    # Otherwise fall back to the interpreter that's running us, so dev-mode
    # (`pip install -e .`, no bundle built yet) still works.
    candidate = Path(sys.executable).parent / name
    if candidate.exists():
        return str(candidate)
    return shutil.which(name)


def install() -> int:
    bin_path = _find_bin("claude-status-menubar")
    if not bin_path:
        print("Can't find claude-status-menubar — is the package installed (`pip install -e .`)?")
        return 1

    APP_DIR.mkdir(parents=True, exist_ok=True)
    PLIST_PATH.parent.mkdir(parents=True, exist_ok=True)
    PLIST_PATH.write_text(PLIST_TEMPLATE.format(label=LABEL, bin_path=bin_path, log_file=LOG_FILE))

    # Ignore failures here: nothing to unload on a first install.
    subprocess.run(["launchctl", "unload", str(PLIST_PATH)], capture_output=True)
    result = subprocess.run(["launchctl", "load", "-w", str(PLIST_PATH)], capture_output=True, text=True)
    if result.returncode != 0:
        print(f"launchctl load failed: {result.stderr.strip()}")
        return 1

    print(f"Installed {PLIST_PATH}")
    print(f"The menu bar app is now running and will start automatically at login. Logs: {LOG_FILE}")
    print("To remove it: claude-status uninstall-launchagent")
    return 0


def uninstall() -> int:
    if not PLIST_PATH.exists():
        print("Not installed.")
        return 0
    subprocess.run(["launchctl", "unload", str(PLIST_PATH)], capture_output=True)
    PLIST_PATH.unlink()
    print(f"Removed {PLIST_PATH}")
    return 0
