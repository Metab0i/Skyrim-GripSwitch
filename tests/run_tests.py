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
import os
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile

REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_SKYRIM_DIR = Path(r"D:\Steam\steamapps\common\Skyrim Special Edition")
DEFAULT_SAVES_DIR = Path.home() / "Documents" / "My Games" / "Skyrim Special Edition" / "Saves"
DEFAULT_CMAKE = Path(
    r"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
)
IED_INI = "SKSE/Plugins/ImmersiveEquipmentDisplays.ini"
IED_USER_CONFIG = "SKSE/Plugins/IED/DefaultConfigUser.json"
FORCE_DEFAULT = re.compile(rb"^([ \t]*ForceDefaultConfig[ \t]*=[ \t]*)([^\r\n;#]*)", re.IGNORECASE | re.MULTILINE)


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


def stage_archives(skyrim_dir: Path, presets: list[str], no_build: bool) -> None:
    build = REPO_ROOT / "build"
    if not no_build:
        cmake = str(DEFAULT_CMAKE) if DEFAULT_CMAKE.is_file() else "cmake"
        subprocess.run(
            [cmake, "--build", str(build), "--config", "Release", "--target", "stage_mod", "GripSwitchTests"],
            check=True,
        )
    stage = build / "package"
    test_dll = build / "Release" / "GripSwitchTests.dll"
    if not (stage / "SKSE" / "Plugins" / "GripSwitch.dll").is_file() or not test_dll.is_file():
        raise SystemExit("Missing build artifacts. Configure build/ with GRIPSWITCH_BUILD_TESTS=ON and rerun --stage without --no-build.")
    out = build / "vortex"
    out.mkdir(parents=True, exist_ok=True)
    with ZipFile(out / "GripSwitch Dev.zip", "w", ZIP_DEFLATED) as archive:
        for path in sorted(stage.rglob("*")):
            if path.is_file():
                archive.write(path, path.relative_to(stage).as_posix())
    with ZipFile(out / "GripSwitch Tests.zip", "w", ZIP_DEFLATED) as archive:
        archive.write(test_dll, "SKSE/Plugins/GripSwitchTests.dll")
    for preset in presets:
        ini_path = skyrim_dir / "Data" / IED_INI
        ini, count = FORCE_DEFAULT.subn(rb"\g<1>true", ini_path.read_bytes())
        if count != 1:
            raise SystemExit(f"Expected a single ForceDefaultConfig setting in {ini_path}.")
        preset_data = build_ied_preset_default_config(skyrim_dir, preset)
        with ZipFile(out / f"GripSwitch Tests IED {preset}.zip", "w", ZIP_DEFLATED) as archive:
            archive.writestr(IED_INI, ini)
            archive.writestr(IED_USER_CONFIG, json.dumps(preset_data, indent=2))
    print(f"Import archives from {out} into Vortex; enable and deploy them only on your dev profile.")


def verify_deployment(skyrim_dir: Path, preset: str) -> None:
    data = skyrim_dir / "Data"
    manifest_path = data / "vortex.deployment.json"
    if not manifest_path.is_file():
        raise SystemExit("Vortex deployment manifest missing. Deploy the dev profile first.")
    manifest = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
    staging = Path(manifest["stagingPath"])
    owners = {item["relPath"].replace("\\", "/").casefold(): item["source"] for item in manifest["files"]}
    if (data / "SKSE/Plugins/GripSwitchTests.cfg").exists():
        raise SystemExit("Legacy GripSwitchTests.cfg in Skyrim Data. Remove the old runner's config before testing.")
    archives = {
        "GripSwitch Dev": None,
        "GripSwitch Tests": ("SKSE/Plugins/GripSwitchTests.dll",),
    }
    if preset:
        archives[f"GripSwitch Tests IED {preset}"] = (IED_INI, IED_USER_CONFIG)
    for name, files in archives.items():
        archive_path = REPO_ROOT / "build" / "vortex" / f"{name}.zip"
        if not archive_path.is_file():
            raise SystemExit(f"Missing {archive_path}. Run --stage first.")
        with ZipFile(archive_path) as archive:
            if files is None:
                # SDS can be customized in a separate dev override.
                files = tuple(rel for rel in archive.namelist()
                              if rel.startswith("SKSE/") and not rel.endswith("/SimpleDualSheath.ini"))
            for rel in files:
                source = owners.get(rel.casefold())
                deployed = data / rel
                expected = archive.read(rel)
                if (not source or not (staging / source / rel).is_file() or not deployed.is_file()
                        or deployed.read_bytes() != expected or (staging / source / rel).read_bytes() != expected):
                    raise SystemExit(f"{rel} does not match the Vortex-staged {name} archive. Install and deploy it on dev first.")
    if not preset:
        ini = data / IED_INI
        if ini.is_file() and any(m[2].strip().lower() == b"true" for m in FORCE_DEFAULT.finditer(ini.read_bytes())):
            raise SystemExit("IED ForceDefaultConfig is enabled. Disable the override before an ordinary run.")
        config = data / IED_USER_CONFIG
        if config.is_file():
            deployed = config.read_bytes()
            for archive_path in (REPO_ROOT / "build" / "vortex").glob("GripSwitch Tests IED *.zip"):
                with ZipFile(archive_path) as archive:
                    if archive.read(IED_USER_CONFIG) == deployed:
                        raise SystemExit("An IED test default config is deployed. Disable its override before an ordinary run.")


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

def build_ied_preset_default_config(skyrim_dir: Path, preset: str) -> dict:
    """Clone IED DefaultConfig.json and merge GripSwitch Back or Hips Slot + NodeOverrides into default_player."""
    ied_dir = skyrim_dir / "Data" / "SKSE" / "Plugins" / "IED"
    base_path = ied_dir / "DefaultConfig.json"
    cfg = json.loads(base_path.read_text(encoding="utf-8"))
    profile_name = "GripSwitch - 2hw Hips.json" if preset == "hips" else "GripSwitch - 2hw Back.json"
    slot_profile = json.loads(
        (REPO_ROOT / "ied" / "SKSE" / "Plugins" / "IED" / "Profiles" / "Slot" / profile_name).read_text(encoding="utf-8")
    )
    no_profile = json.loads(
        (REPO_ROOT / "ied" / "SKSE" / "Plugins" / "IED" / "Profiles" / "NodeOverrides" / profile_name).read_text(encoding="utf-8")
    )

    # Merge Slot (Display manager) entries for player
    dp_slot = cfg["data"]["slot"]["data"]["default_player"]["data"]
    for k, v in slot_profile.get("data", {}).items():
        dp_slot[k] = v

    # Merge NodeOverrides (Gear positioning) transform + placement entries for player
    dp_tf = cfg["data"]["transforms"]["data"]["default_player"]["data"]
    if "data" in no_profile.get("data", {}):
        dp_tf.setdefault("data", {})
        for k, v in no_profile["data"]["data"].items():
            dp_tf["data"][k] = v
    if "pdata" in no_profile.get("data", {}):
        dp_tf.setdefault("pdata", {})
        for k, v in no_profile["data"]["pdata"].items():
            dp_tf["pdata"][k] = v
    return cfg


def print_ied_diagnostics(log_path: Path) -> None:
    if not log_path.is_file():
        return
    lines = [
        ln.strip()
        for ln in log_path.read_text(encoding="utf-8", errors="replace").splitlines()
        if "NODE_DUMP" in ln or "DRAW_TRACE" in ln
    ]
    if not lines:
        return
    print("\n=== IED Node & Draw Diagnostics ===")
    for ln in lines:
        idx = ln.find("NODE_DUMP")
        if idx < 0:
            idx = ln.find("DRAW_TRACE")
        print(" ", ln[idx:])

def process_screenshots(shot_dir: Path, log_path: Path) -> None:
    """Convert captured .bmp files to cropped character-centered .pngs and build labeled contact sheets."""
    if not shot_dir.is_dir():
        return
    bmps = sorted(shot_dir.glob("*.bmp"))
    if not bmps:
        return
    try:
        from PIL import Image, ImageDraw
    except ImportError:
        print(f"Screenshots saved as BMPs in {shot_dir} (Pillow not installed for contact sheets)")
        return

    # Parse NODE_DUMP lines by case label for sheet annotations
    dumps: dict[str, str] = {}
    if log_path.is_file():
        for ln in log_path.read_text(encoding="utf-8", errors="replace").splitlines():
            idx = ln.find("NODE_DUMP [")
            if idx >= 0:
                rest = ln[idx + len("NODE_DUMP ["):]
                end = rest.find("]: ")
                if end > 0:
                    dumps[rest[:end]] = rest[end + 3:].strip()

    # Convert BMP -> center-cropped PNG focusing on the character + weapons
    cases: dict[str, dict[str, Path]] = {}
    for bmp in bmps:
        stem = bmp.stem
        parts = stem.rsplit("_", 1)
        if len(parts) == 2 and parts[1] in ("back", "rside", "lside"):
            case_name, angle = parts
        else:
            case_name, angle = stem, "view"
        png = bmp.with_suffix(".png")
        with Image.open(bmp) as im:
            w, h = im.size
            # Character is centered; crop vertical band 700x820 around center for crisp weapon visibility
            cw = min(w, int(h * 0.78))
            ch = min(h, int(h * 0.92))
            left = max(0, (w - cw) // 2)
            top = max(0, (h - ch) // 2)
            cropped = im.crop((left, top, left + cw, top + ch))
            cropped.save(png, optimize=True)
        bmp.unlink()
        cases.setdefault(case_name, {})[angle] = png

    # Build contact sheets (4 cases per sheet, 3 angles per row: back | rside | lside)
    angles = ("back", "rside", "lside")
    tile_w, tile_h = 340, 400
    header_h = 34
    rows_per_sheet = 4
    sorted_cases = sorted(cases.keys())
    sheet_paths: list[Path] = []
    for s_idx in range(0, len(sorted_cases), rows_per_sheet):
        batch = sorted_cases[s_idx:s_idx + rows_per_sheet]
        sheet = Image.new("RGB", (tile_w * 3, (tile_h + header_h) * len(batch)), (24, 24, 28))
        draw = ImageDraw.Draw(sheet)
        for r_idx, cname in enumerate(batch):
            y0 = r_idx * (tile_h + header_h)
            dump_txt = dumps.get(cname, "")
            # Shorten dump to fit banner
            banner = f"{cname}   {dump_txt}"
            if len(banner) > 155:
                banner = banner[:152] + "..."
            draw.rectangle([0, y0, tile_w * 3, y0 + header_h], fill=(38, 40, 48))
            draw.text((8, y0 + 10), banner, fill=(240, 240, 245))
            for c_idx, ang in enumerate(angles):
                p = cases[cname].get(ang)
                if not p or not p.is_file():
                    continue
                with Image.open(p) as im:
                    im_r = im.resize((tile_w, tile_h), Image.Resampling.LANCZOS)
                    sheet.paste(im_r, (c_idx * tile_w, y0 + header_h))
                    draw.rectangle([c_idx * tile_w + 4, y0 + header_h + 4, c_idx * tile_w + 54, y0 + header_h + 20], fill=(0, 0, 0))
                    draw.text((c_idx * tile_w + 8, y0 + header_h + 6), ang, fill=(255, 220, 100))
        sp = shot_dir / f"sheet_{s_idx // rows_per_sheet + 1:02d}.png"
        sheet.save(sp, optimize=True)
        sheet_paths.append(sp)
    print(f"\nScreenshots ({len(bmps)} frames, {len(sorted_cases)} cases) -> {shot_dir}")
    for sp in sheet_paths:
        print(f"  contact sheet: {sp}")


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
    parser.add_argument(
        "--ied-preset",
        choices=("back", "hips", "both"),
        default="",
        help="Stage Back/Hips Vortex overrides, or verify one deployed override for a run (both is staging-only).",
    )
    parser.add_argument("--screenshots", default="", help="Screenshot root (defaults to tests/screenshots for IED runs).")
    parser.add_argument("--no-screenshots", action="store_true", help="Disable screenshot capture.")
    parser.add_argument("--stage", action="store_true", help="Build Vortex archives without deploying or launching.")
    parser.add_argument("--no-build", action="store_true", help="With --stage, package existing build artifacts.")
    parser.add_argument("--dev-profile-active", action="store_true", help="Confirm the Vortex dev profile is active and deployed before launch.")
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
    if args.stage:
        presets = ["back", "hips"] if args.ied_preset == "both" else ([args.ied_preset] if args.ied_preset else [])
        stage_archives(args.skyrim_dir, presets, args.no_build)
        return 0
    if args.no_build or args.ied_preset == "both":
        parser.error("--no-build and --ied-preset both require --stage; run each deployed preset separately.")
    if not args.dev_profile_active:
        parser.error("Deploy the dev profile in Vortex, then pass --dev-profile-active to run.")

    if not args.save:
        parser.error("--save <save_name> is required (use --list-saves to see available saves).")

    save_name = normalize_save_name(args.save, args.saves_dir)
    preset = args.ied_preset
    results_path = REPO_ROOT / "tests" / "results.json"

    rerun: list[str] = []
    if args.rerun_failed:
        rerun = failed_test_names(results_path)
        if not rerun:
            print("No failed tests in the last results; nothing to rerun.")
            return 0

    if skyrim_pid() is not None:
        raise SystemExit("Skyrim is already running. Close it before starting a dev test run.")
    verify_deployment(args.skyrim_dir, preset)
    skse_loader = args.skyrim_dir / "skse64_loader.exe"
    if not skse_loader.is_file():
        raise SystemExit(f"SKSE loader not found: {skse_loader}")

    test_log = Path.home() / "Documents" / "My Games" / "Skyrim Special Edition" / "SKSE" / "GripSwitchTests.log"
    shot_dir = None
    if not args.no_screenshots and (args.screenshots or preset):
        base_shots = Path(args.screenshots).resolve() if args.screenshots else REPO_ROOT / "tests" / "screenshots"
        shot_dir = base_shots / time.strftime("%Y-%m-%d_%H-%M-%S") / (preset or "default")
        shot_dir.mkdir(parents=True, exist_ok=True)
        print(f">>> Screenshots folder: {shot_dir}", flush=True)
    cfg_lines = [
        f"save={save_name}",
        f"filter={args.filter}",
        f"tier={args.tier}",
        f"tests={','.join(rerun)}",
        f"fail_fast={'1' if args.fail_fast else '0'}",
        f"results={results_path}",
        f"exit_after={'0' if args.no_exit else '1'}",
        f"screenshots_dir={shot_dir if shot_dir else ''}",
    ]
    results_path.unlink(missing_ok=True)
    with tempfile.TemporaryDirectory(prefix="gripswitch-tests-") as temp_dir:
        cfg_path = Path(temp_dir) / "run.cfg"
        cfg_path.write_text("\n".join(cfg_lines) + "\n", encoding="utf-8")
        what = f"{len(rerun)} failed test(s)" if rerun else f"tier={args.tier}, filter={args.filter or '*'}"
        print(f"Launching Vortex-deployed Skyrim via SKSE (save={save_name}, {what}, preset={preset or 'none'})...", flush=True)
        subprocess.run([str(skse_loader)], cwd=str(args.skyrim_dir), check=True,
                       env={**os.environ, "GRIPSWITCH_TEST_CFG": str(cfg_path)})
        pid = skyrim_pid()
        if pid is None:
            print("ERROR: SkyrimSE.exe did not start.", file=sys.stderr)
            return 2
        if args.no_exit:
            while skyrim_pid() is not None:
                if results_path.is_file():
                    try:
                        if json.loads(results_path.read_text(encoding="utf-8")).get("complete", False):
                            break
                    except (OSError, json.JSONDecodeError):
                        pass
                time.sleep(1.0)
        else:
            wait_for_exit(pid)

    if not results_path.is_file():
        print("ERROR: SkyrimSE.exe exited before writing test results. Check GripSwitchTests.log.", file=sys.stderr)
        return 2
    data = json.loads(results_path.read_text(encoding="utf-8"))
    rc = print_report(data)
    if shot_dir:
        process_screenshots(shot_dir, test_log)
    print_ied_diagnostics(test_log)
    if not data.get("complete", False):
        print("WARNING: SkyrimSE.exe exited before completing all tests; results are partial.", file=sys.stderr)
        return 2

    return rc

if __name__ == "__main__":
    raise SystemExit(main())
