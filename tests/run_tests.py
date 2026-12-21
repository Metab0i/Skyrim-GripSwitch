#!/usr/bin/env python3
"""Automated in-game test runner for GripSwitch.

Requires an explicit --save <name> (no hardcoded character or save).
Use --list-saves to inspect available Skyrim SE saves.

There is no overall timeout: the runner waits until the game quits after the last test, or reports
partial results if the game exits early (crash). Each in-game wait has its own cap that fails the
check instead of hanging.
"""

from __future__ import annotations

import argparse
import ctypes
import json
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


def skyrim_pid() -> int | None:
    r = subprocess.run(
        ["tasklist", "/FI", "IMAGENAME eq SkyrimSE.exe", "/FO", "CSV", "/NH"],
        capture_output=True,
        text=True,
        check=False,
    )
    for line in r.stdout.splitlines():
        cols = [c.strip('"') for c in line.split('","')]
        if len(cols) > 1 and cols[0].lower() == "skyrimse.exe":
            return int(cols[1])
    return None


def wait_for_exit(pid: int) -> None:
    """Block until the process exits (no timeout)."""
    SYNCHRONIZE = 0x00100000
    INFINITE = 0xFFFFFFFF
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.OpenProcess.restype = ctypes.c_void_p
    kernel32.OpenProcess.argtypes = [ctypes.c_uint32, ctypes.c_int, ctypes.c_uint32]
    kernel32.WaitForSingleObject.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
    kernel32.CloseHandle.argtypes = [ctypes.c_void_p]
    handle = kernel32.OpenProcess(SYNCHRONIZE, False, pid)
    if not handle:
        return
    try:
        kernel32.WaitForSingleObject(handle, INFINITE)
    finally:
        kernel32.CloseHandle(handle)


def failed_test_names(results_path: Path) -> list[str]:
    if not results_path.is_file():
        raise SystemExit(f"--rerun-failed: no previous results at {results_path}")
    data = json.loads(results_path.read_text(encoding="utf-8"))
    return [tc["name"] for tc in data.get("tests", []) if not tc.get("passed")]


def print_report(data: dict) -> int:
    tests = data.get("tests", [])
    passed = data.get("passed", 0)
    failed = data.get("failed", 0)
    print(f"\nGripSwitch Test Results (save={data.get('save', '?')}): {passed} passed, {failed} failed\n")
    for tc in tests:
        status = "PASS" if tc["passed"] else "FAIL"
        print(f"  [{status}] {tc['name']} ({tc.get('duration_ms', 0)} ms, waited {tc.get('wait_ms', 0)} ms)")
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
    if data.get("stopped_early"):
        print("\n  (stopped at first failure: --fail-fast)")
    total_ms = sum(tc.get("duration_ms", 0) for tc in tests)
    wait_ms = sum(tc.get("wait_ms", 0) for tc in tests)
    if total_ms:
        print(f"\n  Test time: {total_ms / 1000:.0f}s, of which in waits: {wait_ms / 1000:.0f}s")
    hotspots = data.get("wait_hotspots", [])
    if hotspots:
        print("  Top waits (tests/plugin/test_runner.cpp line: total, calls, ran to cap):")
        for h in hotspots[:10]:
            print(f"    {h['line']}: {h['ms'] / 1000:.1f}s, {h['calls']} calls, {h['capped']} capped")
    return 0 if failed == 0 and passed > 0 else 1


def main() -> int:
    parser = argparse.ArgumentParser(description="Run GripSwitch automated in-game tests.")
    parser.add_argument("--save", help="Exact Skyrim SE save name (without .ess) to load dynamically.")
    parser.add_argument("--list-saves", action="store_true", help="List available saves and exit.")
    parser.add_argument("--filter", default="", help="Comma-separated substrings of test names (area runs, e.g. bound,sheath).")
    parser.add_argument(
        "--tier",
        choices=("smoke", "full"),
        default="full",
        help="smoke: one 3P test per area; full: every test in 3P, 1P and moving (default).",
    )
    parser.add_argument("--rerun-failed", action="store_true", help="Run only the tests that failed in the last results.")
    parser.add_argument("--fail-fast", action="store_true", help="Stop after the first failing test.")
    parser.add_argument("--no-exit", action="store_true", help="Leave Skyrim running after tests complete.")
    parser.add_argument("--no-build", action="store_true", help="Skip building and deploying DLLs.")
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

    rerun: list[str] = []
    if args.rerun_failed:
        rerun = failed_test_names(results_path)
        if not rerun:
            print("No failed tests in the last results; nothing to rerun.")
            return 0

    kill_skyrim()
    time.sleep(0.5)

    if not args.no_build:
        build_and_deploy(args.skyrim_dir)

    if results_path.exists():
        results_path.unlink()

    cfg_lines = [
        f"save={save_name}",
        f"filter={args.filter}",
        f"tier={args.tier}",
        f"tests={','.join(rerun)}",
        f"fail_fast={'1' if args.fail_fast else '0'}",
        f"results={results_path}",
        f"exit_after={'0' if args.no_exit else '1'}",
    ]
    cfg_path.write_text("\n".join(cfg_lines) + "\n", encoding="utf-8")

    try:
        skse_loader = args.skyrim_dir / "skse64_loader.exe"
        if not skse_loader.is_file():
            raise SystemExit(f"SKSE loader not found: {skse_loader}")

        what = f"{len(rerun)} failed test(s)" if rerun else f"tier={args.tier}, filter={args.filter or '*'}"
        print(f"Launching Skyrim SE via SKSE (save={save_name}, {what})...", flush=True)
        # The loader starts the game and exits once SKSE is injected.
        subprocess.run([str(skse_loader)], cwd=str(args.skyrim_dir), check=False)
        pid = skyrim_pid()
        if pid is None:
            print("ERROR: SkyrimSE.exe did not start.", file=sys.stderr)
            return 2

        if args.no_exit:
            # The game stays up: watch for the final results instead of the process.
            while True:
                if results_path.is_file():
                    try:
                        if json.loads(results_path.read_text(encoding="utf-8")).get("complete", False):
                            break
                    except (OSError, json.JSONDecodeError):
                        pass
                if skyrim_pid() is None:
                    break
                time.sleep(1.0)
        else:
            wait_for_exit(pid)

        if not results_path.is_file():
            print("ERROR: SkyrimSE.exe exited before writing test results!", file=sys.stderr)
            return 2
        data = json.loads(results_path.read_text(encoding="utf-8"))
        if not data.get("complete", False):
            print("WARNING: SkyrimSE.exe exited before completing all tests; showing partial results:")
            print_report(data)
            return 2
        return print_report(data)
    finally:
        # Remove trigger cfg so normal manual launches stay dormant
        if cfg_path.exists():
            cfg_path.unlink()


if __name__ == "__main__":
    raise SystemExit(main())
