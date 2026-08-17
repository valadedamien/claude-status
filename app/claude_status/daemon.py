"""Headless entry point (`claude-status run`) — same StatusBridge the menu
bar app uses, just without a UI on top. Useful for a server/headless setup;
the menu bar app is the recommended way to run this day-to-day since it
also shows connection status and lets you manage account folder mappings.
"""
from __future__ import annotations

import logging

from .bridge import StatusBridge

log = logging.getLogger("claude_status.daemon")


async def run_daemon() -> bool:
    """Returns False if there was nothing to run (no paired device) so
    `cmd_run` can exit nonzero instead of silently "succeeding" — normal
    exit (via Ctrl+C once serve_forever() is running) isn't reflected here,
    that's handled by cmd_run catching KeyboardInterrupt."""
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(name)s %(message)s")

    bridge = StatusBridge()
    if not bridge.load_paired_device():
        log.error("No paired device found. Run `claude-status pair` first.")
        return False

    log.info("target device %s", bridge.device_name)
    await bridge.serve_forever()
    return True
