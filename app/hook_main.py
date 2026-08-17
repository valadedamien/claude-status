"""Entry point for the standalone "Claude Status Hook" helper app (see
setup_hook.py) — the actual executable Claude Code's hooks invoke. Built
separately from the menu bar app (setup.py) so hook commands in
settings.json can point at one fixed, predictable path
(/Applications/Claude Status Hook.app/Contents/MacOS/Claude Status Hook)
instead of a dev venv location that only exists on the machine the repo
happened to be cloned onto.
"""
import sys

from claude_status.hook import main

if __name__ == "__main__":
    sys.exit(main())
