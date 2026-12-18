#!/usr/bin/env python3
"""Automated in-game test runner for GripSwitch.

Requires an explicit --save <name> (no hardcoded character or save).
Use --list-saves to inspect available Skyrim SE saves.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_SKYRIM_DIR = Path(r"D:\Steam\steamapps\common\Skyrim Special Edition")
DEFAULT_SAVES_DIR = Path.home() / "Documents" / "My Games" / "Skyrim Special Edition" / "Saves"
DEFAULT_CMAKE = Path(
    r"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
)


def list_saves(saves_dir: Path) -> list[Path]:
    if not saves_dir.is_dir():
        return []
    return sorted(saves_dir.glob("*.ess"), key=lambda p: p.stat().st_mtime, reverse=True)


def normalize_save_name(raw: str, saves_dir: Path) -> str:
    name = raw.strip()
    if name.lower().endswith(".ess"):
        name = name[:-4]
    candidate = saves_dir / f"{name}.ess"
    if not candidate.is_file():
        # Allow passing a full path
        p = Path(raw)
        if p.is_file() and p.suffix.lower() == ".ess":
            return p.stem
        available = [s.stem for s in list_saves(saves_dir)[:10]]
        msg = f"Save '{raw}' not found in {saves_dir}."
        if available:
            msg += "\nRecent saves:\n  " + "\n  ".join(available)
        raise SystemExit(msg)
    return name


def build_and_deploy(skyrim_dir: Path) -> None:
    cmake = str(DEFAULT_CMAKE) if DEFAULT_CMAKE.is_file() else "cmake"
    subprocess.run(
        [cmake, "--build", str(REPO_ROOT / "build"), "--config", "Release"],
        check=True,
    )
    plugins_dir = skyrim_dir / "Data" / "SKSE" / "Plugins"
    for dll in ("GripSwitch.dll", "GripSwitchTests.dll"):
        src = REPO_ROOT / "build" / "Release" / dll
        if not src.is_file():
            raise SystemExit(f"Expected built plugin missing: {src}")
        shutil.copy2(src, plugins_dir / dll)


def kill_skyrim() -> None:
    subprocess.run(
        ["powershell", "-NoProfile", "-Command", "Get-Process SkyrimSE -ErrorAction SilentlyContinue | Stop-Process -Force"],
        check=False,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )


def skyrim_running() -> bool:
    r = subprocess.run(
        ["powershell", "-NoProfile", "-Command", "(Get-Process SkyrimSE -ErrorAction SilentlyContinue) -ne $null"],
        capture_output=True,
        text=True,
        check=False,
    )
    return r.stdout.strip().lower() == "true"


def print_report(data: dict) -> int:
    tests = data.get("tests", [])
    passed = data.get("passed", 0)
    failed = data.get("failed", 0)
    print(f"\nGripSwitch Test Results (save={data.get('save', '?')}): {passed} passed, {failed} failed\n")
    for tc in tests:
        status = "PASS" if tc["passed"] else "FAIL"
        print(f"  [{status}] {tc['name']} ({tc.get('duration_ms', 0)} ms)")
        for f in tc.get("failures", []):
            print(f"         -> {f['message']}")
            st = f.get("state", {})
            print(
                f"            ws={st.get('ws')} 1p={st.get('1p')} right={st.get('right')!r} left={st.get('left')!r} "
                f"bound_fx={st.get('bound_fx')} bound_inv={st.get('bound_inv')} "
                f"3P(rt={st.get('rt3')},re={st.get('re3')},lt={st.get('lt3')},m={st.get('mode3')},iSt={st.get('iState3')}) "
                f"1P(rt={st.get('rt1')},re={st.get('re1')},lt={st.get('lt1')},m={st.get('mode1')})"
            )
            print(f"            bones3={st.get('bones3')} bones1={st.get('bones1')}")
            clips3 = st.get("clips3", [])
            clips1 = st.get("clips1", [])
            if clips3:
                print(f"            clips3={clips3[:8]}")
            if clips1:
                print(f"            clips1={clips1[:8]}")
            evs = f.get("events", [])
            if evs:
                print(f"            events(last 8)={evs[-8:]}")
    return 0 if failed == 0 and passed > 0 else 1


def main() -> int:
    parser = argparse.ArgumentParser(description="Run GripSwitch automated in-game tests.")
    parser.add_argument("--save", help="Exact Skyrim SE save name (without .ess) to load dynamically.")
    parser.add_argument("--list-saves", action="store_true", help="List available saves and exit.")
    parser.add_argument("--filter", default="", help="Optional substring filter on test names.")
    parser.add_argument("--no-exit", action="store_true", help="Leave Skyrim running after tests complete.")
    parser.add_argument("--no-build", action="store_true", help="Skip building and deploying DLLs.")
    parser.add_argument("--timeout", type=int, default=600, help="Overall timeout in seconds (default: 600).")
    parser.add_argument("--skyrim-dir", type=Path, default=DEFAULT_SKYRIM_DIR)
    parser.add_argument("--saves-dir", type=Path, default=DEFAULT_SAVES_DIR)
    args = parser.parse_args()

    if args.list_saves:
        saves = list_saves(args.saves_dir)
        if not saves:
            print(f"No saves found in {args.saves_dir}")
            return 1
        for s in saves[:20]:
            print(s.stem)
        return 0

    if not args.save:
        parser.error("--save <save_name> is required (use --list-saves to see available saves).")

    save_name = normalize_save_name(args.save, args.saves_dir)
    plugins_dir = args.skyrim_dir / "Data" / "SKSE" / "Plugins"
    cfg_path = plugins_dir / "GripSwitchTests.cfg"
    results_path = REPO_ROOT / "tests" / "results.json"

    kill_skyrim()
    time.sleep(0.5)

    if not args.no_build:
        build_and_deploy(args.skyrim_dir)

    if results_path.exists():
        results_path.unlink()

    cfg_lines = [
        f"save={save_name}",
        f"filter={args.filter}",
        f"results={results_path}",
        f"exit_after={'0' if args.no_exit else '1'}",
    ]
    cfg_path.write_text("\n".join(cfg_lines) + "\n", encoding="utf-8")

    try:
        skse_loader = args.skyrim_dir / "skse64_loader.exe"
        if not skse_loader.is_file():
            raise SystemExit(f"SKSE loader not found: {skse_loader}")

        print(f"Launching Skyrim SE via SKSE (save={save_name}, filter={args.filter or '*'})...")
        subprocess.Popen([str(skse_loader)], cwd=str(args.skyrim_dir))

        deadline = time.time() + args.timeout
        saw_process = False
        while time.time() < deadline:
            if results_path.is_file():
                try:
                    partial = json.loads(results_path.read_text(encoding="utf-8"))
                    if partial.get("complete", False):
                        time.sleep(0.3)
                        break
                except (OSError, json.JSONDecodeError):
                    pass
            running = skyrim_running()
            if running:
                saw_process = True
            elif saw_process:
                if results_path.is_file():
                    print("WARNING: SkyrimSE.exe exited before completing all tests; showing partial results:")
                    break
                print("ERROR: SkyrimSE.exe exited before writing test results!", file=sys.stderr)
                return 2
            time.sleep(1.0)
        else:
            print(f"ERROR: Timed out after {args.timeout}s waiting for {results_path}", file=sys.stderr)
            kill_skyrim()
            return 3

        data = json.loads(results_path.read_text(encoding="utf-8"))
        return print_report(data)
    finally:
        # Remove trigger cfg so normal manual launches stay dormant
        if cfg_path.exists():
            cfg_path.unlink()


if __name__ == "__main__":
    raise SystemExit(main())
