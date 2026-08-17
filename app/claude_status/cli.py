from __future__ import annotations

import asyncio
import json
import sys

from .ble import BleLink
from .config import APP_DIR, DEVICE_FILE
from .daemon import run_daemon
from . import launchagent


async def _cmd_pair_async() -> int:
    print("Scanning for a Claude Status ESP32 (6s)...")
    devices = await BleLink.discover()
    if not devices:
        print("No device found. Check it's powered on, close to your Mac, and advertising.")
        return 1

    if len(devices) == 1:
        chosen = devices[0]
    else:
        for i, d in enumerate(devices):
            print(f"  [{i}] {d.name}  ({d.address})")
        try:
            idx = int(input("Select device: "))
            chosen = devices[idx]
        except (ValueError, IndexError):
            print("Invalid selection.")
            return 1

    APP_DIR.mkdir(parents=True, exist_ok=True)
    DEVICE_FILE.write_text(json.dumps({"address": chosen.address, "name": chosen.name}))
    print(f"Paired with {chosen.name} ({chosen.address}).")
    print("The first write will trigger BLE bonding automatically (no PIN prompt expected).")
    print("Run `claude-status run` to start the daemon.")
    return 0


def cmd_pair(_args) -> int:
    return asyncio.run(_cmd_pair_async())


def cmd_run(_args) -> int:
    try:
        ok = asyncio.run(run_daemon())
    except KeyboardInterrupt:
        return 0
    return 0 if ok else 1


def cmd_status(_args) -> int:
    if not DEVICE_FILE.exists():
        print("Not paired. Run `claude-status pair`.")
        return 1
    info = json.loads(DEVICE_FILE.read_text())
    print(f"Paired device: {info.get('name')} ({info.get('address')})")
    print("(This only reports the saved pairing — start `claude-status run` to see live connection state.)")
    return 0


def cmd_install_launchagent(_args) -> int:
    return launchagent.install()


def cmd_uninstall_launchagent(_args) -> int:
    return launchagent.uninstall()


def main() -> None:
    import argparse

    parser = argparse.ArgumentParser(prog="claude-status")
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("pair", help="scan for and remember a Claude Status ESP32")
    sub.add_parser("run", help="start the BLE bridge daemon (foreground)")
    sub.add_parser("status", help="show the currently paired device")
    sub.add_parser("install-launchagent", help="start the daemon automatically at login (macOS)")
    sub.add_parser("uninstall-launchagent", help="undo install-launchagent")
    args = parser.parse_args()

    commands = {
        "pair": cmd_pair,
        "run": cmd_run,
        "status": cmd_status,
        "install-launchagent": cmd_install_launchagent,
        "uninstall-launchagent": cmd_uninstall_launchagent,
    }
    sys.exit(commands[args.command](args))


if __name__ == "__main__":
    main()
