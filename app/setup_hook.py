"""Builds "Claude Status Hook.app" via py2app — a small standalone
executable, never meant to be opened by the user, that Claude Code's hooks
invoke directly (see hook_main.py). Built separately from setup.py's menu
bar app since it needs none of that app's heavier dependencies (no rumps,
bleak, or PyObjC/AppKit) — hook.py only touches the local filesystem and a
Unix socket.

Usage:
    python3 setup_hook.py py2app
"""
from setuptools import setup

APP = ["hook_main.py"]
OPTIONS = {
    "argv_emulation": False,
    "packages": ["claude_status"],
    "plist": {
        "CFBundleName": "Claude Status Hook",
        "CFBundleDisplayName": "Claude Status Hook",
        "CFBundleIdentifier": "com.claude-status.hook",
        "CFBundleShortVersionString": "0.1.0",
        "LSUIElement": True,
        "LSBackgroundOnly": True,
    },
}

setup(
    app=APP,
    name="Claude Status Hook",
    options={"py2app": OPTIONS},
    # py2app rejects install_requires outright; see setup.py's comment —
    # same reasoning applies here.
    install_requires=[],
)
