"""Where the F9 rows are, read from the C sources, so that tests name a row
instead of counting key presses."""
from __future__ import annotations

import re
from pathlib import Path

SRC = Path(__file__).resolve().parent.parent / "src" / "recomp"

# Row name -> offset from HOST_UI_SET_COUNT.
_IDS = {name: int(off or 0) for name, off in re.findall(
    r"#define HOST_UI_ROW_(\w+)\s+\(?HOST_UI_SET_COUNT(?: \+ (\d+))?\)?",
    (SRC / "host_ui.h").read_text(encoding="utf-8")) if name != "COUNT"}

# The actions that end every tab, top to bottom.
ACTIONS = sorted((n for n in _IDS if _IDS[n] <= _IDS["CLOSE"]), key=_IDS.get)


def ups_from_end(row: str) -> int:
    """Presses of Up that lead from the last row (End) to this one.  SHORTCUTS
    is on the Input tab only, just above the actions."""
    rows = ["SHORTCUTS", *ACTIONS]
    return len(rows) - 1 - rows.index(row)


def downs(key: str, start_ms: int) -> str:
    """UI script that goes from the first row of a tab to this setting, in steps
    of 5 ms.  Ends with a semicolon."""
    settings = (SRC / "host" / "host_settings.c").read_text(encoding="utf-8")
    rows = re.findall(r'\.key = "(\w+)".*?\.tab = (\w+),', settings, re.S)
    tab = dict(rows)[key]
    n = [k for k, t in rows if t == tab].index(key)
    return "".join(f"{start_ms + 5 * i}:key:DOWN;" for i in range(n))


def audio_rows() -> int:
    """Rows of the Audio tab: its settings, the two tones and the actions."""
    settings = (SRC / "host" / "host_settings.c").read_text(encoding="utf-8")
    tones = [n for n in ("SPEAKER_TONE", "TEST_TONE") if n in _IDS]
    return settings.count(".tab = HOST_TAB_AUDIO,") + len(tones) + len(ACTIONS)
