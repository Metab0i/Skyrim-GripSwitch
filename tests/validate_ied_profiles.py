#!/usr/bin/env python3
"""Offline structural & semantic validator for GripSwitch IED profile JSONs."""
from __future__ import annotations

import json
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
PROFILES_DIR = REPO_ROOT / "ied" / "SKSE" / "Plugins" / "IED" / "Profiles"


def validate_node_override(path: Path) -> list[str]:
    errs: list[str] = []
    obj = json.loads(path.read_text(encoding="utf-8"))
    if obj.get("version") != 2:
        errs.append(f"{path.name}: expected version==2, got {obj.get('version')!r}")
    data = obj.get("data")
    if not isinstance(data, dict):
        return [f"{path.name}: missing data object"]
    allowed_data_keys = {"flags", "data", "pdata", "hdata"}
    bad_keys = set(data.keys()) - allowed_data_keys
    if bad_keys:
        errs.append(f"{path.name}: invalid keys in data: {sorted(bad_keys)}")
    for node_name, sex_map in data.get("data", {}).items():
        for sex in ("m", "f"):
            entry = sex_map.get(sex)
            if not isinstance(entry, dict):
                errs.append(f"{path.name}: {node_name}.{sex} missing")
                continue
            offsets = entry.get("offsets")
            if offsets is not None:
                if not isinstance(offsets, dict) or offsets.get("version") != 3 or not isinstance(offsets.get("data"), list):
                    errs.append(f"{path.name}: {node_name}.{sex}.offsets must be {{'data': [...], 'version': 3}}")
    for node_name, sex_map in data.get("pdata", {}).items():
        for sex in ("m", "f"):
            entry = sex_map.get(sex)
            if not isinstance(entry, dict) or not isinstance(entry.get("target"), str):
                errs.append(f"{path.name}: pdata.{node_name}.{sex}.target must be a string")
    return errs


def validate_slot(path: Path) -> list[str]:
    errs: list[str] = []
    obj = json.loads(path.read_text(encoding="utf-8"))
    data = obj.get("data")
    if not isinstance(data, dict):
        return [f"{path.name}: missing data object"]
    for slot_key in ("2h_sword", "2h_sword_l", "2h_axe", "2h_axe_l"):
        if slot_key not in data:
            errs.append(f"{path.name}: missing required slot '{slot_key}'")
            continue
        for sex in ("m", "f"):
            s = data[slot_key].get(sex)
            if not isinstance(s, dict):
                errs.append(f"{path.name}: {slot_key}.{sex} missing")
                continue
            ao = s.get("ao")
            if ao is not None and (not isinstance(ao, dict) or not isinstance(ao.get("data"), list)):
                errs.append(f"{path.name}: {slot_key}.{sex}.ao must be {{'data': [...]}}")
    # Hips-specific semantic check: must use WeaponBack / WeaponBackLeft / WeaponBackAxeMaceLeft (not 1H WeaponSword/WeaponAxe/WeaponMace hacks)
    if "Hips" in path.name:
        forbidden = {"WeaponSword", "WeaponSwordLeft", "WeaponAxe", "WeaponAxeLeft", "WeaponMace", "WeaponMaceLeft"}
        for slot_key in ("2h_sword", "2h_sword_l", "2h_axe", "2h_axe_l"):
            for sex in ("m", "f"):
                s = data[slot_key][sex]
                def_node = s.get("node", {}).get("name", "")
                if def_node in forbidden:
                    errs.append(f"{path.name}: {slot_key}.{sex} default node must not use 1H hip node '{def_node}'")
                for a in s.get("ao", {}).get("data", []):
                    an = a.get("config", {}).get("node", {}).get("name", "")
                    if an in forbidden:
                        errs.append(f"{path.name}: {slot_key}.{sex} ao '{a.get('desc')}' must not use 1H hip node '{an}'")
    return errs


def validate_extra_gear_nodes(path: Path) -> list[str]:
    errs: list[str] = []
    arr = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(arr, list) or not arr:
        return [f"{path.name}: expected non-empty JSON array"]
    names = {e.get("name") for e in arr if isinstance(e, dict)}
    for req in ("WeaponBackLeftFSM", "WeaponBackAxeMaceLeftFSM"):
        if req not in names:
            errs.append(f"{path.name}: missing required ExtraGearNode '{req}'")
    for e in arr:
        if e.get("placement_id") != 5:
            errs.append(f"{path.name}: {e.get('name')} expected placement_id==5 (AtHip), got {e.get('placement_id')!r}")
    return errs


def main() -> int:
    errors: list[str] = []
    for p in sorted((PROFILES_DIR / "NodeOverrides").glob("*.json")):
        errors.extend(validate_node_override(p))
        if "Hips" in p.name:
            pdata = json.loads(p.read_text(encoding="utf-8")).get("data", {}).get("pdata", {})
            for k, tgt in (
                ("WeaponBack", "MOV WeaponBackFSM"),
                ("WeaponBackAxeMace", "MOV WeaponBackAxeMaceFSM"),
                ("WeaponBackLeft", "MOV WeaponBackLeftFSM"),
                ("WeaponBackAxeMaceLeft", "MOV WeaponBackAxeMaceLeftFSM"),
            ):
                for sex in ("m", "f"):
                    got = pdata.get(k, {}).get(sex, {}).get("target")
                    if got != tgt:
                        errors.append(f"{p.name}: pdata.{k}.{sex}.target expected '{tgt}', got {got!r}")
    for p in sorted((PROFILES_DIR / "Slot").glob("*.json")):
        errors.extend(validate_slot(p))
    ext_dir = REPO_ROOT / "ied" / "SKSE" / "Plugins" / "IED" / "SkeletonExtensions" / "ExtraGearNodes"
    for p in sorted(ext_dir.glob("*.json")):
        errors.extend(validate_extra_gear_nodes(p))
    if errors:
        for e in errors:
            print("FAIL:", e)
        return 1
    print("OK: all GripSwitch IED Slot, NodeOverrides & ExtraGearNodes profiles valid")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
