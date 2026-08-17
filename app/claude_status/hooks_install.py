"""Idempotent install/uninstall of claude-status-hook entries into a
CLAUDE_CONFIG_DIR profile's settings.json. Each profile (~/.claude,
~/.claude-perso, etc.) has its own fully separate settings.json — Claude
Code doesn't merge them — so this has to be run once per profile. Called
automatically by menubar.py when an account is added/removed via the UI,
so that step is no longer a manual, easy-to-forget one (see
TROUBLESHOOTING.md for the bug this used to cause).

Every entry this module owns is tagged by the literal HOOK_COMMAND path
appearing in its "command" string — that's how install()/uninstall() find
and touch only entries they created, leaving a user's own hooks (on the
same event or others) untouched. Same marker-based approach as the sibling
claude-pet project's install_hooks.py.
"""
from __future__ import annotations

import json
from pathlib import Path

from .config import HOOK_COMMAND

# (event name, needs a "*" matcher). Matcher is only meaningful for events
# that fire per-tool-call / per-notification-type; the rest are global.
HOOK_EVENTS = [
    ("SessionStart", False),
    ("PreToolUse", True),
    ("PostToolUse", True),
    ("PostToolUseFailure", True),
    ("Notification", True),
    ("PermissionRequest", False),
    ("Stop", False),
    ("SessionEnd", False),
]


def _settings_path(config_dir: str | Path) -> Path:
    return Path(config_dir).expanduser() / "settings.json"


def _load(settings_path: Path) -> dict:
    if not settings_path.exists():
        return {}
    try:
        return json.loads(settings_path.read_text())
    except (json.JSONDecodeError, OSError):
        return {}


def _is_ours(hook_entry: dict) -> bool:
    return HOOK_COMMAND in hook_entry.get("command", "")


def install_hooks(config_dir: str | Path) -> bool:
    """Merges claude-status-hook into config_dir's settings.json, one entry
    per event in HOOK_EVENTS, additively (never touches other hooks on the
    same or different events). Idempotent: safe to call repeatedly, and
    upgrades an old-style entry (e.g. a stale dev-venv path from before
    HOOK_COMMAND existed) by simply adding the current one alongside —
    callers that also want the old one gone should call uninstall_hooks()
    with the old command first. Returns True if the file was changed."""
    settings_path = _settings_path(config_dir)
    data = _load(settings_path)
    hooks = data.setdefault("hooks", {})
    changed = False

    for event, needs_matcher in HOOK_EVENTS:
        groups = hooks.setdefault(event, [])
        already_present = any(
            _is_ours(h) for group in groups for h in group.get("hooks", [])
        )
        if already_present:
            continue
        entry = {"hooks": [{"type": "command", "command": HOOK_COMMAND, "timeout": 3}]}
        if needs_matcher:
            entry["matcher"] = "*"
        groups.append(entry)
        changed = True

    if changed:
        settings_path.parent.mkdir(parents=True, exist_ok=True)
        settings_path.write_text(json.dumps(data, indent=2))
    return changed


def uninstall_hooks(config_dir: str | Path) -> bool:
    """Removes every claude-status-hook entry (matched by HOOK_COMMAND)
    from config_dir's settings.json, leaving everything else untouched.
    Returns True if the file was changed."""
    settings_path = _settings_path(config_dir)
    if not settings_path.exists():
        return False
    data = _load(settings_path)
    hooks = data.get("hooks", {})
    changed = False

    for event, groups in list(hooks.items()):
        kept_groups = []
        for group in groups:
            kept = [h for h in group.get("hooks", []) if not _is_ours(h)]
            if len(kept) != len(group.get("hooks", [])):
                changed = True
            if kept:
                kept_groups.append({**group, "hooks": kept})
            # a group whose hooks all belonged to us is dropped entirely
        if kept_groups:
            hooks[event] = kept_groups
        else:
            hooks.pop(event, None)

    if changed:
        settings_path.write_text(json.dumps(data, indent=2))
    return changed
