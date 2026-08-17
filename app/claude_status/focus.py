"""Brings the terminal/editor that owns a Claude Code session to the front
when its session is tapped on the ESP32's touchscreen. Ported from the
sibling `claude-pet` project, which solved the exact same problem for its
floating pet window — same process-tree-walk trick, same osascript call.

Runs `ps`/`osascript` subprocesses, so callers should invoke via
`asyncio.to_thread` (or similar) rather than awaiting these directly — they
block.
"""
from __future__ import annotations

import subprocess


def find_owning_app_pid(start_pid: int, max_hops: int = 15) -> int | None:
    """Walk up the process tree from a CLI pid to the nearest ancestor that
    is a real macOS app bundle (Terminal, iTerm, VS Code, etc.) — that's the
    process System Events can actually bring to the front."""
    pid = start_pid
    for _ in range(max_hops):
        if pid <= 1:
            return None
        try:
            comm = subprocess.check_output(["ps", "-o", "comm=", "-p", str(pid)], text=True).strip()
        except (subprocess.CalledProcessError, FileNotFoundError):
            return None
        if ".app/Contents/MacOS/" in comm:
            return pid
        try:
            pid = int(subprocess.check_output(["ps", "-o", "ppid=", "-p", str(pid)], text=True).strip())
        except (subprocess.CalledProcessError, ValueError):
            return None
    return None


def focus_pid(pid: int) -> None:
    script = f'tell application "System Events" to set frontmost of (first process whose unix id is {pid}) to true'
    subprocess.run(["osascript", "-e", script], check=False, capture_output=True)


def _comm_for_pid(pid: int) -> str:
    try:
        return subprocess.check_output(["ps", "-o", "comm=", "-p", str(pid)], text=True).strip()
    except (subprocess.CalledProcessError, FileNotFoundError):
        return ""


def _tty_for_pid(pid: int) -> str | None:
    try:
        tty = subprocess.check_output(["ps", "-o", "tty=", "-p", str(pid)], text=True).strip()
    except (subprocess.CalledProcessError, FileNotFoundError):
        return None
    if not tty or tty == "??":
        return None
    return f"/dev/{tty}"


def _focus_terminal_app_tab(tty: str) -> bool:
    """Terminal.app-specific: bringing the app to front isn't enough when
    several conversations run as different tabs of the *same* window/app —
    select the specific tab whose tty matches this session's, and bring its
    window to front. Returns True if a matching tab was found and selected."""
    script = f'''
    tell application "Terminal"
      activate
      repeat with w in windows
        repeat with t in tabs of w
          if tty of t is "{tty}" then
            set selected tab of w to t
            set index of w to 1
            return "true"
          end if
        end repeat
      end repeat
      return "false"
    end tell
    '''
    try:
        result = subprocess.run(["osascript", "-e", script], check=False, capture_output=True, text=True)
    except (subprocess.CalledProcessError, FileNotFoundError):
        return False
    return result.stdout.strip() == "true"


# Terminal apps known to support tty-based tab targeting, and the function
# that does it. Extend this as more terminals get tab-level support (e.g.
# iTerm2's own "tty of session" AppleScript property).
_TAB_FOCUSERS = {
    "Terminal.app": _focus_terminal_app_tab,
}


def focus_owning_app(claude_pid: int) -> None:
    """Best-effort: no-ops if the process tree can't be walked (session
    already ended, permissions, etc.) rather than raising. Tries to select
    the specific tab/window for this session first (only implemented for
    apps in _TAB_FOCUSERS so far); falls back to just bringing the whole
    app forward otherwise."""
    app_pid = find_owning_app_pid(claude_pid)
    if app_pid is None:
        return

    comm = _comm_for_pid(app_pid)
    for app_marker, tab_focuser in _TAB_FOCUSERS.items():
        if app_marker in comm:
            tty = _tty_for_pid(claude_pid)
            if tty and tab_focuser(tty):
                return

    focus_pid(app_pid)
