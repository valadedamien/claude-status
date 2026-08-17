"""Maps a filesystem path to an account label, via folders configured
through the menu bar app (or hand-edited in accounts.json). Used to map a
session's CLAUDE_CONFIG_DIR (e.g. ~/.claude vs ~/.claude-perso — how
multiple Claude accounts on one machine are normally set up) to a label.
Longest-matching folder wins, so a more specific mapping overrides a
broader one if both happen to contain the resolved path.
"""
from __future__ import annotations

import json
from pathlib import Path

from .config import APP_DIR, DEFAULT_ACCOUNT

ACCOUNTS_FILE = APP_DIR / "accounts.json"


def load_accounts() -> list[dict]:
    if not ACCOUNTS_FILE.exists():
        return []
    try:
        data = json.loads(ACCOUNTS_FILE.read_text())
        return data.get("accounts", [])
    except (json.JSONDecodeError, OSError):
        return []


def save_accounts(accounts: list[dict]) -> None:
    APP_DIR.mkdir(parents=True, exist_ok=True)
    ACCOUNTS_FILE.write_text(json.dumps({"accounts": accounts}, indent=2))


def add_account(label: str, path: str) -> list[dict]:
    accounts = [a for a in load_accounts() if a.get("path") != path]
    accounts.append({"label": label, "path": path})
    save_accounts(accounts)
    return accounts


def remove_account(path: str) -> list[dict]:
    accounts = [a for a in load_accounts() if a.get("path") != path]
    save_accounts(accounts)
    return accounts


def resolve_account(cwd: str | None, accounts: list[dict] | None = None) -> str:
    if not cwd:
        return DEFAULT_ACCOUNT
    if accounts is None:
        accounts = load_accounts()

    try:
        cwd_path = Path(cwd).resolve()
    except (OSError, RuntimeError):
        return DEFAULT_ACCOUNT

    best_label = None
    best_depth = -1
    for entry in accounts:
        raw_path = entry.get("path")
        label = entry.get("label")
        if not raw_path or not label:
            continue
        try:
            account_path = Path(raw_path).expanduser().resolve()
            cwd_path.relative_to(account_path)
        except (OSError, RuntimeError, ValueError):
            continue  # not under this account's folder
        depth = len(account_path.parts)
        if depth > best_depth:
            best_depth = depth
            best_label = label

    return best_label or DEFAULT_ACCOUNT
