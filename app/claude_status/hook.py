"""Entry point invoked directly by Claude Code as a hook command (see
../hooks/settings.snippet.json). Must be fast and never fail loudly: it
reads the hook's JSON off stdin, decides whether it maps to a status change,
and drops a tiny message on the daemon's local socket — then always exits 0
so it can never block or slow down Claude Code, daemon running or not.
"""
from __future__ import annotations

import json
import os
import socket
import sys
from pathlib import Path

from .accounts import resolve_account
from .config import MAX_FIELD_LEN, MAX_SESSION_ID_LEN, SOCKET_PATH

DEFAULT_CLAUDE_CONFIG_DIR = str(Path.home() / ".claude")

SOCKET_TIMEOUT_S = 0.2

# hook_event_name -> status.
EVENT_STATUS = {
    "SessionStart": "done",  # session shows up on screen the moment it opens
    "PreToolUse": "working",
    # PermissionRequest pauses mid-tool-call to ask the user; PostToolUse(Failure)
    # is what actually clears that "waiting" once the (approved) tool finishes
    # running — without it the display stays stuck on "waiting" for the whole
    # tool execution, since nothing else fires until the *next* tool call.
    "PostToolUse": "working",
    "PostToolUseFailure": "working",
    "PermissionRequest": "waiting",
    "Stop": "done",
    "SessionEnd": "ended",
}
# Notification fires for several sub-reasons (see Claude Code's hooks docs
# for the full notification_type list). Only permission_prompt is a genuine
# blocking "waiting on you" — idle_prompt just means the CLI has been
# sitting idle for a while, which isn't a blocker (and its timing relative
# to Stop isn't documented/guaranteed, so it can arrive *after* a turn
# already correctly showed "done" — mapping it to "waiting" made the display
# flash back to "attend" for no real reason). idle_prompt maps to its own
# "idle" status instead.
NOTIFICATION_STATUS = {
    "permission_prompt": "waiting",
    "idle_prompt": "idle",
}

# PreToolUse can fire before the user actually approves a pending permission
# request — confirmed empirically (timing log) by a sibling project's
# CLAUDE.md, doing the same hook->state mapping; don't trust hook-ordering
# assumptions here without re-checking.
# So PreToolUse must never be allowed to silently overwrite "waiting" with
# "working" — only PostToolUse/PostToolUseFailure (which can only fire once
# the tool truly executed) may clear "waiting". The actual skip happens
# server-side in bridge.py's SessionState, since this process is stateless
# per invocation and has no view of the session's current status.
SKIP_IF_WAITING_EVENTS = {"PreToolUse"}


def _read_hook_input() -> dict:
    try:
        raw = sys.stdin.read()
        return json.loads(raw) if raw else {}
    except (json.JSONDecodeError, UnicodeDecodeError, OSError):
        return {}


def _status_for(data: dict) -> str | None:
    event = data.get("hook_event_name")
    if event == "Notification":
        return NOTIFICATION_STATUS.get(data.get("notification_type"))
    return EVENT_STATUS.get(event)


def main() -> int:
    data = _read_hook_input()
    session_id = data.get("session_id")
    event = data.get("hook_event_name")
    status = _status_for(data)
    if not session_id or not status:
        return 0

    # Which Claude account is active isn't in the hook's JSON payload — but
    # multiple accounts on one machine are normally set up as distinct
    # CLAUDE_CONFIG_DIR profiles, and hook subprocesses inherit that env var
    # from whatever shell launched `claude`. Falls back to Claude Code's own
    # default config dir (~/.claude) when unset, i.e. "no special profile".
    config_dir = os.environ.get("CLAUDE_CONFIG_DIR") or DEFAULT_CLAUDE_CONFIG_DIR
    account = resolve_account(config_dir)[:MAX_FIELD_LEN]
    payload = json.dumps({
        "account": account,
        "session_id": str(session_id)[:MAX_SESSION_ID_LEN],
        "status": status,
        # The hook subprocess's parent IS the actual `claude` CLI process —
        # used to bring the owning terminal/editor to the front when this
        # session's pill/block is tapped on the ESP32's touchscreen.
        "pid": os.getppid(),
        "skip_if_waiting": event in SKIP_IF_WAITING_EVENTS,
        # Diagnostic only (logged by bridge.py, not used for logic there) —
        # lets us see exactly which hook event/notification_type produced a
        # given status change after the fact, without guessing from status
        # alone (e.g. distinguishing a "waiting" from PermissionRequest vs.
        # from an idle_prompt Notification).
        "source_event": event if event != "Notification" else f"Notification:{data.get('notification_type')}",
    }).encode("utf-8") + b"\n"

    try:
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as s:
            s.settimeout(SOCKET_TIMEOUT_S)
            s.connect(str(SOCKET_PATH))
            s.sendall(payload)
    except OSError:
        pass  # daemon not running / socket missing — never block Claude Code on this

    return 0


if __name__ == "__main__":
    sys.exit(main())
