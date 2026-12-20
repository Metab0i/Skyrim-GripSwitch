"""Post-process already-generated Nemesis patch files.

generate_patch.py needs vanilla hkx XMLs (Nemesis cached_behaviors) which
may not be on disk. This script applies the same change to the generated
#gripswitch$*.txt state infos in place: Every GS_ wrapper gets directional
event transitions (state 0 -> #gripswitch$2 = GripSwitchTo1H,
state 1 -> #gripswitch$3 = GripSwitchTo2H), matching use_trans=True in
generate_patch.py. It also rewrites the eventId inside the $2/$3 transition
arrays themselves, so a stale toggle event cannot survive regeneration.

Idempotent: files already carrying a transitions reference are untouched.
"""

from __future__ import annotations

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent / "Nemesis_Engine" / "mod" / "gripswitch"
TRANS_TO_1 = "#gripswitch$2"  # GripSwitchTo1H -> state 1 (1H)
TRANS_TO_0 = "#gripswitch$3"  # GripSwitchTo2H -> state 0 (2H)


def patch_metadata() -> None:
    """Rename the toggle event in graph metadata and duplicate single-entry
    MOD_CODE blocks that must now carry both directional events."""
    for path in sorted(ROOT.rglob("*.txt")):
        text = path.read_text(encoding="utf-8")
        new = text.replace(
            "<hkcstring>GripSwitchEvent</hkcstring>",
            "<hkcstring>GripSwitchTo1H</hkcstring>\n\t\t\t\t<hkcstring>GripSwitchTo2H</hkcstring>",
        ).replace("$eventID[GripSwitchEvent]$", "$eventID[GripSwitchTo1H]$")
        # eventInfos: duplicate the flags-only MOD_CODE hkobject (one per event).
        m = re.search(
            r'(<!-- MOD_CODE ~gripswitch~ OPEN -->\n\t\t\t\t<hkobject>\n\t\t\t\t\t<hkparam name="flags">0</hkparam>\n\t\t\t\t</hkobject>\n)(<!-- CLOSE -->)',
            new,
        )
        if m and "GripSwitchTo2H" not in new.split("eventInfos", 1)[-1][:2000]:
            pass  # eventInfos block is identified by its position; handled below
        # Weap_IdleState transitions array: duplicate the To1H hkobject as To2H.
        if "$eventID[GripSwitchTo1H]$" in new and "GripSwitchTo2H" not in new:
            m = re.search(
                r'(<!-- MOD_CODE ~gripswitch~ OPEN -->\n)(\t\t\t\t<hkobject>\n(?:.*\n)*?\t\t\t\t</hkobject>)(?=\n<!-- CLOSE -->)',
                new,
            )
            if m and "$eventID[GripSwitchTo1H]$" in m.group(2):
                dup = m.group(2).replace("GripSwitchTo1H", "GripSwitchTo2H")
                new = new[: m.end()] + "\n" + dup + new[m.end():]
        if new != text:
            path.write_text(new, encoding="utf-8", newline="\n")
            print(f"  metadata {path.relative_to(ROOT)}")

    # eventInfos: normalize the MOD_CODE region inside the eventInfos param
    # to ONE block holding exactly two flags hkobjects (one per event).
    # Replacing the whole span repairs any mangling from earlier runs
    # (glued CLOSE/OPEN lines, orphan hkobjects, extra duplicates).
    canon = (
        "<!-- MOD_CODE ~gripswitch~ OPEN -->\n"
        "\t\t\t\t<hkobject>\n"
        "\t\t\t\t\t<hkparam name=\"flags\">0</hkparam>\n"
        "\t\t\t\t</hkobject>\n"
        "\t\t\t\t<hkobject>\n"
        "\t\t\t\t\t<hkparam name=\"flags\">0</hkparam>\n"
        "\t\t\t\t</hkobject>\n"
        "<!-- CLOSE -->"
    )
    for path in sorted(ROOT.rglob("*.txt")):
        text = path.read_text(encoding="utf-8")
        m = re.search(r'<hkparam name="eventInfos" numelements="\d+">', text)
        if not m:
            continue
        # Bound the param block by nested-hkparam depth.
        depth, i = 1, m.end()
        while depth:
            o = text.find("<hkparam", i); c = text.find("</hkparam>", i)
            if c == -1:
                break
            if o != -1 and o < c:
                depth += 1; i = o + 8
            else:
                depth -= 1; i = c + 10
        body = text[m.end():i]
        opens = [mm.start() for mm in re.finditer(r'<!-- MOD_CODE ~gripswitch~ OPEN -->', body)]
        closes = [mm.end() for mm in re.finditer(r'<!-- CLOSE -->', body)]
        if not opens or not closes:
            continue
        new_body = body[: opens[0]] + canon + body[closes[-1]:]
        if new_body != body:
            path.write_text(text[: m.end()] + new_body + text[i:], encoding="utf-8", newline="\n")
            print(f"  eventInfos normalized {path.relative_to(ROOT)}")

    # numelements must match the actual entry count or hkxcmd over-reads
    # into the next param and the whole graph fails to load (A-pose).
    # eventNames/eventInfos each gained two entries over vanilla.
    for path in sorted(ROOT.rglob("*.txt")):
        text = path.read_text(encoding="utf-8")
        new = text
        for param, needle in (("eventNames", "<hkcstring>"), ("eventInfos", '<hkparam name="flags">')):
            m = re.search(rf'<hkparam name="{param}" numelements="(\d+)">', new)
            if not m:
                continue
            depth, i = 1, m.end()
            while depth:
                o = new.find("<hkparam", i); c = new.find("</hkparam>", i)
                if c == -1:
                    break
                if o != -1 and o < c:
                    depth += 1; i = o + 8
                else:
                    depth -= 1; i = c + 10
            actual = new[m.end():i].count(needle)
            if int(m.group(1)) != actual:
                new = new[: m.start(1)] + str(actual) + new[m.end(1):]
                print(f"  numelements {path.relative_to(ROOT)} {param}: {m.group(1)} -> {actual}")
        if new != text:
            path.write_text(new, encoding="utf-8", newline="\n")


def main() -> int:
    patch_metadata()
    # Rewrite eventId in the shared transition arrays first: $2 must be
    # GripSwitchTo1H and $3 GripSwitchTo2H (absolute, not a toggle).
    for name, event in (("#gripswitch$2.txt", "GripSwitchTo1H"), ("#gripswitch$3.txt", "GripSwitchTo2H")):
        for path in sorted(ROOT.rglob(name)):
            text = path.read_text(encoding="utf-8")
            new = re.sub(r'<hkparam name="eventId">\$eventID\[[^\]]+\]\$</hkparam>',
                         f'<hkparam name="eventId">$eventID[{event}]$</hkparam>', text)
            if new != text:
                path.write_text(new, encoding="utf-8", newline="\n")
                print(f"  eventId {path.relative_to(ROOT)} -> {event}")
    changed = 0
    for path in sorted(ROOT.rglob("#gripswitch$*.txt")):
        text = path.read_text(encoding="utf-8")
        if "<hkparam name=\"transitions\">null</hkparam>" not in text:
            continue
        m_name = re.search(r'<hkparam name="name">(GS_[^<]+)</hkparam>', text)
        m_state = re.search(r'<hkparam name="stateId">(\d+)</hkparam>', text)
        if not (m_name and m_state):
            continue
        label = m_name.group(1)
        # Only the two-state GS_ wrapper state infos (GS_<label>_2H/_1H).
        if not label.endswith("_2H") and not label.endswith("_1H"):
            continue
        target = TRANS_TO_1 if m_state.group(1) == "0" else TRANS_TO_0
        new = text.replace(
            '<hkparam name="transitions">null</hkparam>',
            f'<hkparam name="transitions">{target}</hkparam>',
            1,
        )
        if new != text:
            path.write_text(new, encoding="utf-8", newline="\n")
            changed += 1
            print(f"  patched {path.relative_to(ROOT)} ({label} -> {target})")
    print(f"patched {changed} state infos")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
