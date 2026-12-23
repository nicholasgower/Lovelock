"""Keep test runs away from the player's own settings.

Without --prefs or SIMEARTH_PREFS the game reads and writes host.ini in the user's
settings folder.  Importing this module points that folder at an empty one under work/
for this process and everything it starts, so a test can neither change the player's
settings nor depend on them.  It is removed when the process ends.

Import it in every script that starts the game.
"""
from __future__ import annotations

import atexit
import os
import shutil
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1] / "work" / "test_settings" / str(os.getpid())


def env(name: str) -> dict[str, str]:
    """A folder of its own for one run, for scripts that run several at once."""
    folder = ROOT / name
    folder.mkdir(parents=True, exist_ok=True)
    return {"APPDATA": str(folder), "XDG_CONFIG_HOME": str(folder)}


shutil.rmtree(ROOT, ignore_errors=True)     # left by a killed run with this number
os.environ.update(env("shared"))
# Without a file the game writes one, and two runs at once would get in each other's way.
for _name in {"Lovelock", "lovelock"}:      # Windows, Linux
    (ROOT / "shared" / _name).mkdir(exist_ok=True)
    (ROOT / "shared" / _name / "host.ini").touch()
atexit.register(shutil.rmtree, ROOT, ignore_errors=True)
