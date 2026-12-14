"""One-call ground truth for the TwoHandedLeftCast dev session.

Prints JSON with every layer we can observe:
  - player / combat / idle (SkyLink)
  - equipped items per hand (SkyLink; inventory equip entries)
  - menus open
  - recent equip / spell_cast / hit / combat / open_close events (SkyLink event feed)
  - the plugin's own last log lines (process equippedObjects, animation graph types, armed/tracked)

Usage:
  py -3 tools/state.py              # state + last 12 log lines
  py -3 tools/state.py --events 50  # more events
  py -3 tools/state.py --drain      # with the game in focus, inject F9 dump first via the agent, then read
"""

import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from skylink import C

LOG = Path(r"C:/Users/User/Documents/My Games/Skyrim Special Edition/SKSE/TwoHandedLeftCast.log")
EVENT_TYPES = "equip,spell_cast,hit,combat,open_close"


def log_tail(n=14):
    if not LOG.exists():
        return []
    lines = LOG.read_text(encoding="utf-8", errors="replace").splitlines()
    keep = [l for l in lines if " [" in l and ("[armed" in l or "[" in l)]
    # newest lines that carry our own state tags
    tags = ("[f9]", "[post-flip]", "[spell equip]", "[revert]", "[post-revert]", "[restore]",
            "[key]", "[restored]", "Equip", "Unequip", "blocked", "re-summoned", "re-asserted",
            "right hand casts", "summon restored", "Summon restored", "armed", "types=")
    keep = [l for l in keep if any(t in l for t in tags)]
    return keep[-n:]


def collect(events=30):
    c = C()
    out = {}
    for name, args in [
        ("get_player_info", {}),
        ("get_combat_state", {}),
        ("get_current_idle", {}),
        ("get_equipped_items", {}),
        ("get_menu_state", {}),
        ("poll_events", {"eventTypes": EVENT_TYPES, "maxEvents": events}),
    ]:
        try:
            out[name] = c.json(name, args)
        except Exception as e:  # keep going; a missing layer is data too
            out[name] = {"error": str(e)[:300]}
    out["plugin_log"] = log_tail()
    return out


if __name__ == "__main__":
    n = 30
    if "--events" in sys.argv:
        n = int(sys.argv[sys.argv.index("--events") + 1])
    print(json.dumps(collect(n), indent=1, ensure_ascii=False)[:20000])
