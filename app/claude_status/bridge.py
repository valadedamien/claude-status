"""Core of the app: owns the BLE connection, listens on a local Unix socket
for events forwarded by claude-status-hook, and keeps the ESP32's screen in
sync. Shared by the headless daemon (`claude-status run`) and the menu bar
app — the menu bar app just runs this on a background thread and reads its
status properties to render the UI.
"""
from __future__ import annotations

import asyncio
import json
import logging
import os

from .ble import BleLink
from .config import APP_DIR, DEVICE_FILE, MAX_FIELD_LEN, MAX_SESSION_ID_LEN, SOCKET_PATH

log = logging.getLogger("claude_status.bridge")

RESYNC_POLL_S = 5
VALID_STATUSES = {"working", "waiting", "done", "idle"}


class SessionState:
    """Maps (account, session_id) -> a stable "Session N" label per account,
    and tracks each session's current status. Ordinals are assigned in
    first-seen order and freed when a session ends, so labels stay small
    and predictable on the tiny screen."""

    def __init__(self) -> None:
        self._labels: dict[tuple[str, str], str] = {}
        self._status: dict[tuple[str, str], str] = {}
        self._next_ordinal: dict[str, int] = {}

    def set_status(self, account: str, session_id: str, status: str, skip_if_waiting: bool = False) -> tuple[str, str]:
        key = (account, session_id)
        if skip_if_waiting and self._status.get(key) == "waiting":
            # e.g. a PreToolUse that fired before the pending permission
            # prompt was actually approved — the display already correctly
            # says "waiting", don't let this weaker signal override it.
            return self._labels[key], self._status[key]
        if key not in self._labels:
            n = self._next_ordinal.get(account, 0) + 1
            self._next_ordinal[account] = n
            self._labels[key] = f"Session {n}"
        self._status[key] = status
        return self._labels[key], status

    def end(self, account: str, session_id: str) -> str | None:
        key = (account, session_id)
        self._status.pop(key, None)
        return self._labels.pop(key, None)

    def all_active(self):
        for (account, _sid), status in self._status.items():
            yield account, self._labels[(account, _sid)], status


def _load_paired_device() -> tuple[str, str] | None:
    if not DEVICE_FILE.exists():
        return None
    try:
        info = json.loads(DEVICE_FILE.read_text())
        return info["address"], info.get("name", info["address"])
    except (json.JSONDecodeError, KeyError, OSError):
        return None


class StatusBridge:
    def __init__(self) -> None:
        self.ble: BleLink | None = None
        self.device_name: str | None = None
        self.state = SessionState()
        self._server: asyncio.AbstractServer | None = None

    def load_paired_device(self) -> bool:
        found = _load_paired_device()
        if not found:
            return False
        address, name = found
        self.ble = BleLink(address)
        self.device_name = name
        return True

    def set_paired_device(self, address: str, name: str) -> None:
        APP_DIR.mkdir(parents=True, exist_ok=True)
        DEVICE_FILE.write_text(json.dumps({"address": address, "name": name}))
        self.ble = BleLink(address)
        self.device_name = name

    async def forget_device(self) -> None:
        if self.ble is not None:
            await self.ble.disconnect()
        DEVICE_FILE.unlink(missing_ok=True)
        self.ble = None
        self.device_name = None

    @property
    def is_paired(self) -> bool:
        return self.ble is not None

    @property
    def is_connected(self) -> bool:
        return self.ble is not None and self.ble.is_connected

    async def send_event(self, account: str, session: str, status: str) -> bool:
        if self.ble is None:
            return False
        return await self.ble.send_event(account, session, status)

    async def _handle_client(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        try:
            line = await asyncio.wait_for(reader.readline(), timeout=2.0)
            if not line:
                return
            msg = json.loads(line.decode("utf-8"))

            account = str(msg.get("account") or "default")[:MAX_FIELD_LEN]
            session_id = str(msg.get("session_id") or "")[:MAX_SESSION_ID_LEN]
            status = msg.get("status")
            skip_if_waiting = bool(msg.get("skip_if_waiting"))
            source_event = msg.get("source_event")
            if not session_id:
                return

            if status == "ended":
                label = self.state.end(account, session_id)
                log.info("event: %s -> ended (session %s/%s, label=%s)", source_event, account, session_id[:8], label)
                if label:
                    await self.send_event(account, label, "ended")
            elif isinstance(status, str) and status in VALID_STATUSES:
                label, applied = self.state.set_status(account, session_id, status, skip_if_waiting=skip_if_waiting)
                suppressed = " [SUPPRESSED by skip_if_waiting]" if applied != status else ""
                log.info(
                    "event: %s -> %s (session %s/%s, label=%s, applied=%s)%s",
                    source_event, status, account, session_id[:8], label, applied, suppressed,
                )
                await self.send_event(account, label, applied)
            # unrecognized status: ignore, same policy as the firmware
        except (asyncio.TimeoutError, json.JSONDecodeError, UnicodeDecodeError):
            log.debug("bad message from client, ignoring")
        finally:
            writer.close()
            await writer.wait_closed()

    async def _resync_loop(self) -> None:
        """Replays the in-memory state to the display whenever the BLE
        link (re)connects, so a dropped connection doesn't leave the
        screen stale. No-ops until a device is paired."""
        was_connected = False
        while True:
            if self.ble is None:
                was_connected = False
                await asyncio.sleep(RESYNC_POLL_S)
                continue
            connected = await self.ble.ensure_connected()
            if connected and not was_connected:
                await self.ble.send_time_sync()
                active = list(self.state.all_active())
                log.info("BLE (re)connected — synced time, resyncing %d active session(s)", len(active))
                for account, label, status in active:
                    await self.send_event(account, label, status)
            was_connected = connected
            await asyncio.sleep(RESYNC_POLL_S)

    async def serve_forever(self) -> None:
        APP_DIR.mkdir(parents=True, exist_ok=True)
        if SOCKET_PATH.exists():
            SOCKET_PATH.unlink()

        self._server = await asyncio.start_unix_server(self._handle_client, path=str(SOCKET_PATH))
        os.chmod(SOCKET_PATH, 0o600)  # local IPC has no auth of its own — keep it user-only
        log.info("listening on %s", SOCKET_PATH)

        resync_task = asyncio.create_task(self._resync_loop())
        try:
            async with self._server:
                await self._server.serve_forever()
        finally:
            resync_task.cancel()
