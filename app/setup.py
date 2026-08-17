"""Builds Claude Status.app (a real, double-clickable menu bar app) via
py2app. Distinct from `pip install -e .`, which is what you use for
day-to-day development (`claude-status-menubar` picks up source changes
immediately) — this is the packaging step for sharing the app with someone
else.

Usage:
    python3 setup.py py2app
"""
from setuptools import setup

APP = ["app_main.py"]
DATA_FILES = []
OPTIONS = {
    "argv_emulation": False,
    "packages": [
        "rumps", "bleak", "claude_status",
        # bleak's CoreBluetooth backend leans on these PyObjC bridges;
        # modulegraph doesn't always pick them all up on its own.
        "objc", "AppKit", "Foundation", "CoreBluetooth", "libdispatch",
    ],
    "plist": {
        "CFBundleName": "Claude Status",
        "CFBundleDisplayName": "Claude Status",
        "CFBundleIdentifier": "com.claude-status.menubar",
        "CFBundleShortVersionString": "0.1.0",
        "LSUIElement": True,  # menu bar only, no Dock icon (belt-and-suspenders with the runtime call in menubar.py)
        "NSBluetoothAlwaysUsageDescription":
            "Claude Status se connecte en Bluetooth à l'écran ESP32 pour lui envoyer le statut de tes sessions Claude Code.",
    },
}

setup(
    app=APP,
    name="Claude Status",
    data_files=DATA_FILES,
    options={"py2app": OPTIONS},
    # py2app rejects install_requires outright; pyproject.toml's
    # [project.dependencies] would otherwise flow through as that via
    # setuptools' PEP 621 support. Not needed anyway — deps are already
    # installed in this venv, and `packages` above bundles them.
    install_requires=[],
)
