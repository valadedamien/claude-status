"""macOS menu bar app: shows BLE connection status at a glance, lets you
(re)pair with the ESP32, and maps project folders to account labels (used
by claude-status-hook via accounts.py to tag sessions with an account
without needing any shell environment variable).

Runs the same StatusBridge as the headless daemon, on a background thread
with its own asyncio event loop — rumps needs the main thread for its
Cocoa run loop, so all bridge access from menu callbacks is marshalled
onto that background loop with run_coroutine_threadsafe.
"""
from __future__ import annotations

import asyncio
import json
import logging
import threading

import rumps

from . import accounts as accounts_mod
from . import hooks_install
from .ble import BleLink
from .bridge import StatusBridge
from .config import APP_DIR, LOG_FILE

log = logging.getLogger("claude_status.menubar")

ICON_DISCONNECTED = "◌"  # ◌ not paired
ICON_SEARCHING = "○"  # ○ paired, not currently connected
ICON_CONNECTED = "●"  # ● connected


def _pick_folder() -> str | None:
    from AppKit import NSOpenPanel

    panel = NSOpenPanel.openPanel()
    panel.setCanChooseDirectories_(True)
    panel.setCanChooseFiles_(False)
    panel.setAllowsMultipleSelection_(False)
    panel.setShowsHiddenFiles_(True)  # CLAUDE_CONFIG_DIR folders are dotfolders (~/.claude, ~/.claude-perso...)
    panel.setPrompt_("Choisir")
    panel.setMessage_("Choisis le dossier de config Claude Code de ce compte (ex: ~/.claude-perso)")
    if panel.runModal() == 1:  # NSModalResponseOK
        return str(panel.URL().path())
    return None


class ClaudeStatusApp(rumps.App):
    def __init__(self) -> None:
        super().__init__("Claude Status", title=ICON_DISCONNECTED, quit_button=None)

        self.bridge = StatusBridge()
        self.bridge.load_paired_device()

        self.status_item = rumps.MenuItem("Statut : ...")
        self.accounts_menu = rumps.MenuItem("Comptes")
        self.add_account_item = rumps.MenuItem("Ajouter un compte (dossier de config)…", callback=self.on_add_account)
        # Title and behavior toggle based on pairing state — see on_tick /
        # on_device_action. Never shows "search" while already paired, so it
        # can't look like it's failing to find a device it's already using.
        self.device_action_item = rumps.MenuItem("Rechercher un appareil…", callback=self.on_device_action)

        self.menu = [
            self.status_item,
            None,
            self.accounts_menu,
            self.add_account_item,
            None,
            self.device_action_item,
            None,
            rumps.MenuItem("Quitter", callback=self.on_quit),
        ]
        self._refresh_accounts_menu()

        self._loop: asyncio.AbstractEventLoop | None = None
        self._loop_ready = threading.Event()
        self._thread = threading.Thread(target=self._run_bridge, daemon=True)
        self._thread.start()
        self._loop_ready.wait(timeout=5)

        rumps.Timer(self.on_tick, 2).start()

    def _run_bridge(self) -> None:
        logging.basicConfig(level=logging.INFO, format="%(asctime)s %(name)s %(message)s", filename=str(LOG_FILE))
        self._loop = asyncio.new_event_loop()
        asyncio.set_event_loop(self._loop)
        self._loop_ready.set()
        self._loop.run_until_complete(self.bridge.serve_forever())

    def on_tick(self, _timer) -> None:
        if not self.bridge.is_paired:
            self.title = ICON_DISCONNECTED
            self.status_item.title = "Non appairé — «Rechercher un appareil…»"
            self.device_action_item.title = "Rechercher un appareil…"
        elif self.bridge.is_connected:
            self.title = ICON_CONNECTED
            self.status_item.title = f"Connecté à {self.bridge.device_name}"
            self.device_action_item.title = "Oublier cet appareil…"
        else:
            self.title = ICON_SEARCHING
            self.status_item.title = f"Recherche de {self.bridge.device_name}…"
            self.device_action_item.title = "Oublier cet appareil…"

    def on_device_action(self, _sender) -> None:
        if self.bridge.is_paired:
            self.on_forget(_sender)
        else:
            self.on_pair(_sender)

    def on_pair(self, _sender) -> None:
        if self._loop is None:
            return
        future = asyncio.run_coroutine_threadsafe(BleLink.discover(), self._loop)
        try:
            devices = future.result(timeout=10)
        except Exception:
            log.exception("BLE discovery failed")
            rumps.alert("Erreur pendant la recherche BLE.")
            return

        if not devices:
            rumps.alert("Aucun appareil trouvé. Vérifie qu'il est allumé et à proximité.")
            return

        if len(devices) == 1:
            chosen = devices[0]
        else:
            listing = "\n".join(f"{i}: {d.name}" for i, d in enumerate(devices))
            resp = rumps.Window(
                f"Plusieurs appareils trouvés :\n{listing}\n\nEntre le numéro :",
                "Choisir un appareil", cancel=True,
            ).run()
            if not resp.clicked:
                return
            try:
                chosen = devices[int(resp.text.strip())]
            except (ValueError, IndexError):
                rumps.alert("Sélection invalide.")
                return

        self.bridge.set_paired_device(chosen.address, chosen.name)
        rumps.alert(f"Appairé avec {chosen.name}.")

    def on_forget(self, _sender) -> None:
        name = self.bridge.device_name
        if rumps.alert(f"Oublier {name} ?", ok="Oublier", cancel="Annuler") != 1:
            return
        if self._loop is not None:
            future = asyncio.run_coroutine_threadsafe(self.bridge.forget_device(), self._loop)
            try:
                future.result(timeout=5)
            except Exception:
                log.exception("forget_device failed")
        self.on_tick(None)

    def on_add_account(self, _sender) -> None:
        path = _pick_folder()
        if not path:
            return
        resp = rumps.Window(
            f"Nom pour ce compte ({path}) :",
            "Nouveau compte", default_text="compte-perso", cancel=True,
        ).run()
        if not resp.clicked or not resp.text.strip():
            return
        accounts_mod.add_account(resp.text.strip(), path)
        try:
            hooks_install.install_hooks(path)
        except OSError:
            log.exception("failed to install hooks into %s", path)
            rumps.alert(
                f"Compte ajouté, mais impossible d'écrire les hooks dans {path}/settings.json "
                "— configure-les à la main (voir app/README.md)."
            )
        self._refresh_accounts_menu()

    def _refresh_accounts_menu(self) -> None:
        try:
            self.accounts_menu.clear()
        except AttributeError:
            pass  # fresh MenuItem, no submenu created yet — nothing to clear
        entries = accounts_mod.load_accounts()
        if not entries:
            self.accounts_menu.add(rumps.MenuItem("(aucun)"))
            return
        for entry in entries:
            title = f"{entry['label']}  —  {entry['path']}"
            self.accounts_menu.add(rumps.MenuItem(title, callback=self._make_remove_callback(entry["path"])))

    def _make_remove_callback(self, path: str):
        def _remove(_sender) -> None:
            if rumps.alert("Retirer ce mapping de compte ?", ok="Retirer", cancel="Annuler") == 1:
                accounts_mod.remove_account(path)
                try:
                    hooks_install.uninstall_hooks(path)
                except OSError:
                    log.exception("failed to uninstall hooks from %s", path)
                self._refresh_accounts_menu()
        return _remove

    def on_quit(self, _sender) -> None:
        rumps.quit_application()


def main() -> None:
    # The framework Python interpreter GUI apps need to run on is itself a
    # tiny bundle named "Python.app" — without this, that's the name/icon
    # shown in the Dock and Activity Monitor. Renaming the process and
    # making it a menu-bar-only "accessory" app (no Dock icon at all, same
    # as any other status-bar-only utility) fixes both.
    from AppKit import NSApplication, NSApplicationActivationPolicyAccessory
    from Foundation import NSProcessInfo

    NSProcessInfo.processInfo().setProcessName_("Claude Status")
    NSApplication.sharedApplication().setActivationPolicy_(NSApplicationActivationPolicyAccessory)

    APP_DIR.mkdir(parents=True, exist_ok=True)
    ClaudeStatusApp().run()


if __name__ == "__main__":
    main()
