"""BLE link to the Claude Status ESP32, with reconnection built in.

No explicit pairing call: on macOS, bleak's CoreBluetooth backend has no
pairing API at all (`BleakClient.pair()` raises `NotImplementedError`) —
pairing happens implicitly, triggered by the OS the first time it writes to
a characteristic that requires encryption. So `send_event()` just connects
and writes; the OS handles bonding on the first successful write.
"""
from __future__ import annotations

import asyncio
import json
import logging
from collections.abc import Awaitable, Callable
from datetime import datetime

from bleak import BleakClient, BleakScanner
from bleak.backends.characteristic import BleakGATTCharacteristic
from bleak.backends.device import BLEDevice
from bleak.exc import BleakError

from .config import (
    DEVICE_NAME_PREFIX,
    SERVICE_UUID,
    SESSION_EVENT_CHAR_UUID,
    SESSION_TAP_CHAR_UUID,
    TIME_SYNC_CHAR_UUID,
)

log = logging.getLogger("claude_status.ble")

CONNECT_TIMEOUT_S = 10.0
WRITE_TIMEOUT_S = 5.0  # bounds how long a stuck write can hold self._lock
SCAN_TIMEOUT_S = 6.0  # how long to actively scan for the device before connecting


class BleLink:
    def __init__(self, address: str, on_session_tap: Callable[[str, str], Awaitable[None]] | None = None) -> None:
        self._address = address
        self._client: BleakClient | None = None
        self._lock = asyncio.Lock()
        # Called with (account, label) when a session pill/block is tapped
        # on the device's touchscreen. Subscribing is best-effort — a
        # firmware predating this feature simply never notifies, and a
        # failed subscribe attempt doesn't fail the connection.
        self._on_session_tap = on_session_tap

    async def _handle_tap_notification(self, _char: BleakGATTCharacteristic, data: bytearray) -> None:
        if self._on_session_tap is None:
            return
        try:
            msg = json.loads(bytes(data).decode("utf-8"))
        except (json.JSONDecodeError, UnicodeDecodeError):
            return
        account, session = msg.get("account"), msg.get("session")
        if account and session:
            await self._on_session_tap(account, session)

    @staticmethod
    async def discover(timeout: float = 6.0) -> list[BLEDevice]:
        devices = await BleakScanner.discover(timeout=timeout, service_uuids=[SERVICE_UUID])
        return [d for d in devices if d.name and d.name.startswith(DEVICE_NAME_PREFIX)]

    @property
    def is_connected(self) -> bool:
        return self._client is not None and self._client.is_connected

    async def _ensure_connected_locked(self) -> bool:
        """Connect body, assuming the caller already holds self._lock.

        Scans for the device first rather than connecting by address
        directly: bleak's CoreBluetooth backend resolves a bare address via
        CBCentralManager.retrievePeripheralsWithIdentifiers, which can fail
        to find an already-paired device for a long time after the Mac
        wakes from sleep (observed in the wild: ~20 minutes of repeated
        "device not found" before it self-healed). An active scan reliably
        re-discovers it much faster."""
        if self.is_connected:
            return True
        try:
            device = await BleakScanner.find_device_by_address(self._address, timeout=SCAN_TIMEOUT_S)
            if device is None:
                log.warning("scan didn't find %s", self._address)
                self._client = None
                return False
            client = BleakClient(device, disconnected_callback=self._on_disconnect)
            await client.connect(timeout=CONNECT_TIMEOUT_S)
            self._client = client
            log.info("connected to %s", self._address)
            if self._on_session_tap is not None:
                try:
                    await client.start_notify(SESSION_TAP_CHAR_UUID, self._handle_tap_notification)
                except (BleakError, OSError) as exc:
                    log.warning("couldn't subscribe to session_tap notifications: %s", exc)
            return True
        except (BleakError, asyncio.TimeoutError, OSError) as exc:
            log.warning("connect failed: %s", exc)
            self._client = None
            return False

    async def ensure_connected(self) -> bool:
        if self.is_connected:
            return True
        async with self._lock:
            return await self._ensure_connected_locked()

    def _on_disconnect(self, _client: BleakClient) -> None:
        log.warning("disconnected")
        self._client = None

    async def disconnect(self) -> None:
        """Closes the connection if open. Used when forgetting a device —
        the caller is expected to stop calling ensure_connected() after
        this (e.g. by dropping this BleLink) or it'll just reconnect."""
        client, self._client = self._client, None
        if client is not None:
            try:
                await client.disconnect()
            except (BleakError, asyncio.TimeoutError, OSError):
                pass

    async def send_event(self, account: str, session: str, status: str) -> bool:
        """Writes one {"account","session","status"} event. Returns False
        (never raises) if the link is down or the write fails — callers
        decide what, if anything, to do about that.

        The whole connect+write sequence happens under self._lock: bleak's
        CoreBluetooth backend isn't safe against concurrent overlapping
        write_gatt_char() calls on the same characteristic (observed as a
        `KeyError` deep inside PeripheralDelegate when a burst of hook
        events all tried to write at once after a reconnect) — serializing
        here means at most one write is ever in flight on this link. The
        write is wrapped in a timeout so a single stuck write can't hold
        self._lock forever and silently freeze every event after it."""
        payload = json.dumps({"account": account, "session": session, "status": status}).encode("utf-8")
        async with self._lock:
            if not await self._ensure_connected_locked():
                return False
            assert self._client is not None
            try:
                await asyncio.wait_for(
                    self._client.write_gatt_char(SESSION_EVENT_CHAR_UUID, payload, response=True),
                    timeout=WRITE_TIMEOUT_S,
                )
                return True
            except (BleakError, asyncio.TimeoutError, OSError) as exc:
                log.warning("write failed: %s", exc)
                self._client = None
                return False

    async def send_time_sync(self) -> bool:
        """Pushes this machine's current local time to the board's RTC —
        called on every (re)connect. The Mac's clock is NTP-synced, which
        is a more reliable source of truth than the board's free-running
        RTC (no way to set it otherwise without WiFi on the board)."""
        now = datetime.now()
        payload = json.dumps({"hour": now.hour, "minute": now.minute, "second": now.second}).encode("utf-8")
        async with self._lock:
            if not await self._ensure_connected_locked():
                return False
            assert self._client is not None
            try:
                await asyncio.wait_for(
                    self._client.write_gatt_char(TIME_SYNC_CHAR_UUID, payload, response=True),
                    timeout=WRITE_TIMEOUT_S,
                )
                return True
            except (BleakError, asyncio.TimeoutError, OSError) as exc:
                log.warning("time sync write failed: %s", exc)
                self._client = None
                return False
