# GripSwitch contributor guide

GripSwitch is a Windows SKSE64 plugin for Skyrim SE/AE. It changes the player's grip in place without re-equipping. See [README.md](README.md) for user setup and [CHANGELOG.txt](CHANGELOG.txt) for release history.

## Where changes belong

| Path | Owns |
| --- | --- |
| `src/main.cpp` | Player equip/spell/bound hooks, manual and auto grip, draw/sheathe event handling, settings, and `GRPS` SKSE cosave. Start with `PlacementMode` for sheath issues. |
| `src/standalone_placement.*` | Standalone back/hip placement and draw support. |
| `src/ied_compat.h`, `ied/SKSE/Plugins/` | IED/Weapon Styles hooks and assets. `IED/Profiles/Slot` positions favorited displays; `IED/Profiles/NodeOverrides` positions equipped gear. Pair matching Back or Hips presets. `IED/SkeletonExtensions/ExtraGearNodes` and `SimpleDualSheath.ini` support left-hand 2H placement. |
| `behavior/generate_patch.py`, `behavior/Nemesis_Engine/mod/gripswitch/` | Generator and shipped graph patch. C++ and both POV graphs must agree on `iGripSwitchMode`, `GripSwitchTo1H`, and `GripSwitchTo2H`. |
| `src/diagnostics.h`, `src/test_ipc.h`, `tests/` | Runtime traces, SKSE test messaging, in-game cases (`plugin/test_runner.cpp`), Python launch/report wrapper, and offline IED profile validator. |

## Invariants

- Keep grip effects player-only. Never leave shared `TESObjectWEAP` metadata modified; existing temporary overrides are synchronous-call scoped. Preserve original 2H attack speed in 1H and dual-wield modes, including directional power attacks.
- Keep standalone back/hip and IED-managed paths separate. IED owns placement only when IED, OAR–IED Conditions, and `bIedIntegration` are active. Keep optional mods optional. Fix transforms in the appropriate preset, not by changing weapon type.
- Remember physical grips across swaps and reloads. Bound 2H summons start right-handed in 2H grip; never remember them. A dispelled weapon has no active effect, equipped instance, or inventory copy. Same-form dual wield needs two physical copies; a FormID alone does not identify a hand or instance.

## Build and deploy

Set `VCPKG_ROOT` and use MSVC x64. From the repo root:

```text
cmake --preset default
cmake --build --preset release
cmake --build --preset release --target package_mod
```

`GRIPSWITCH_BUILD_TESTS` defaults to `ON`; both DLLs land in `build/Release/`. `package_mod` uses the `CMakeLists.txt` version and includes the runtime DLL, behavior patch, and IED/SDS assets, not the test plugin.

After changing behaviors, deploy the generated patch and rerun Nemesis/Pandora on dev. Generate from clean decompiled vanilla XMLs with `python behavior/generate_patch.py <vanilla-xml-dir> <staging-dir>`. The generator deletes its output directory before validating inputs; omitting the destination targets the checked-in patch.

## Test and diagnose

Drive GripSwitch bug reproductions through the in-game harness, not desktop automation, OS key injection, or manual play. Extend the harness if it cannot reproduce the action.

Use Vortex `Mod Dev (AI)`, never the gameplay profile or save. Run `python tests/run_tests.py --stage` to build `build/vortex/GripSwitch Dev.zip` (runtime, behaviors, IED/SDS assets) and `GripSwitch Tests.zip` (test DLL only). Import or replace the respective Vortex mods, enable them only on dev, and deploy. Disable the release copy on dev; leave it alone on gameplay. Never write into deployed `Data` or edit a staged file in place: Vortex hardlinks can share the same bytes across profiles.

Confirm `Mod Dev (AI)` is active before passing `--dev-profile-active`: the deployment manifest verifies files, not the profile. Start Steam, select an exact dev save in open terrain, and let the runner launch SKSE with its temporary `GRIPSWITCH_TEST_CFG` outside `Data`. Normal launches leave the tests dormant. Override paths with `--skyrim-dir` and `--saves-dir`.

```text
python tests/run_tests.py --list-saves
python tests/run_tests.py --dev-profile-active --save "<name>" --filter offhand_native_2h_return --fail-fast
python tests/run_tests.py --dev-profile-active --save "<name>" --tier smoke
python tests/validate_ied_profiles.py
python tests/run_tests.py --stage --ied-preset both
python tests/run_tests.py --dev-profile-active --save "<name>" --ied-preset hips --filter ied_hip_regressions
```

- **Reproduce:** Select the nearest case with `--filter` (comma-separated substrings) and `--fail-fast`. If needed, add a focused `TestCase` to `BuildTestSuite()` in `tests/plugin/test_runner.cpp`, set up its own equipment and settings, then rebuild, stage, and redeploy. Full tier adds applicable 1P and moving variants; smoke runs a fixed 3P selection. `--rerun-failed` needs `--save`, overrides tier/filter, and reruns recorded failures only.
- **Drive:** Use existing equip, grip, draw, and movement helpers. Use `RunOnGameThread` for engine access. For input bugs, feed harness `ButtonEvent`s to the relevant native handler, as in `53_ied_ready_weapon_burst`; IPC shortcuts like `ToggleGrip` and `kSimMenuClick` do not exercise keyboard or menu dispatch.
- **Observe:** Use `SettleMs` for stable state and `EventMark`/`WaitForEvent` for transitions instead of fixed sleeps. Assert the action and its outcome with `TestContext` and `CaptureState`; for timing bugs, capture the transition rather than waiting it out. Diagnose with failure snapshots and wait hotspots in `tests/results.json` and the SKSE logs.
- **Shut down:** Omit `--no-exit`. The runner has no suite timeout and waits for Skyrim to exit. If you interrupt a run, it hangs, or you intentionally leave it open to inspect state, close the Skyrim process you launched and verify it exited before rerunning or handing off. Try a graceful close first; terminate only your confirmed test PID if unresponsive. Never stop a pre-existing game. Missing or incomplete results are not a pass.
- For an IED run, enable only the matching `GripSwitch Tests IED back` or `hips` overlay on dev. Set it to win both file conflicts against IED and deploy before running. Disable it and deploy again before ordinary play or testing without an override. `both` builds both overlays; run each separately. IED cases can log a skip but report `PASS`; check `GripSwitchTests.log`.
- Legacy migration: check Vortex ownership before removing old loose test files or restoring an affected mod from its archive. If SDS is customized, merge the bundled `[2HSword]` and `[2HAxe]` sections in a dev-only Vortex override.
- Read `GripSwitchTests.log` and `GripSwitch.log` under `Documents/My Games/Skyrim Special Edition/SKSE/`. For `F4` dumps, enable `[General]` → `bDebugLogging = true` in a dev-only GripSwitch INI override. Inspect draw begin/attach/complete events and clips, not just final idle.
- Inspect placement screenshots for clipping and overlap across favorited, single/dual-equipped, and outfit cases. Preset runs write to `tests/screenshots/<timestamp>/<preset>/`; `--screenshots <dir>` changes the root. Pillow enables PNG contact sheets.
