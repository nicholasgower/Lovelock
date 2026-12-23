"""Virtual-clock switch shared by the tests that boot the game headlessly.

The runtime can count time by guest work instead of the wall clock
(SIMEARTH_VCLOCK_NS, docs/PERFORMANCE.md).  Waits then cost nothing, scripted
events always land at the same point of the game, and a busy PC cannot make a
run miss one.  The watchdog also follows that clock, so exit codes, messages and
snapshots are the same as in real time.  docs/TESTING.md, "Virtual clock", lists
what still runs in real time.
"""
from __future__ import annotations

STEP_NS = 1000          # virtual time per guest call
LOOP_NS = 400000        # per loop poll: about what its 8192 iterations take
REAL_TIME = {"SIMEARTH_VCLOCK_NS": "0"}     # env for one run that needs the wall clock

_real_time = False


def add_argument(ap) -> None:
    ap.add_argument("--real-time", action="store_true",
                    help="boot the game on the wall clock instead of the "
                         "virtual clock (much slower)")


def configure(args) -> None:
    global _real_time
    _real_time = args.real_time


def env() -> dict[str, str]:
    """Clock settings for a game run; apply before the run's own settings."""
    if _real_time:
        return dict(REAL_TIME)
    return {"SIMEARTH_VCLOCK_NS": str(STEP_NS),
            "SIMEARTH_VCLOCK_LOOP_NS": str(LOOP_NS)}
