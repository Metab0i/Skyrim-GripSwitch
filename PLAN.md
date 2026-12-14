# Status and next steps

## Where it stands (2025-12-14 ~01:40)

Built, installed, load-verified. Gameplay behaviour not yet tested.

- Repo `D:/Dev/TwoHandedLeftCast`: `CMakeLists.txt`, `vcpkg.json`, `src/PCH.h`, `src/main.cpp`,
  `extern/SKSEMenuFramework.h` (vendored API header, resolves the framework DLL by name — no import lib),
  `dist/SKSE/Plugins/TwoHandedLeftCast.ini`, `README.md`.
- CommonLibSSE-NG v20.1.0 pinned in `lib/commonlibsse-ng` (tag checkout + `extern/openvr` submodule).
  The published prebuilt bundle is built with MSVC 19.52; this machine has 19.44, so NG builds from source
  (~6 min first time, incremental after).
- `build/Release/TwoHandedLeftCast.dll` (596 KB). Exports `SKSEPlugin_Load`, `SKSEPlugin_Query`,
  `SKSEPlugin_Version`. Address Library mode; `Data/SKSE/Plugins/versionlib-1-7-104-0.bin` is present.
- Installed by hand (not Vortex-managed): `Data/SKSE/Plugins/TwoHandedLeftCast.dll` + `.ini`.
- Verified in-game (two launches, log `Documents/My Games/Skyrim Special Edition/SKSE/TwoHandedLeftCast.log`):
  plugin loads, equip slots resolve, input + equip sinks register, menu page registers.
- Form IDs confirmed against `Skyrim.esm`: `0x13F42` RightHand, `0x13F43` LeftHand,
  **`0x13F45` BothHands**, `0x13F44` EitherHand; 2H weapons carry `ETYP=0x13F45`.

## Open risks (what the next test must answer)

| # | Risk | Fallback |
|---|---|---|
| 1 | Changing `equipSlot` on the base form does not clear the actor's left-hand equip entry, so casting stays blocked | Unequip from the left slot only (already coded); if that is a no-op, equip a hidden dummy into `LeftHand` |
| 2 | The left-slot unequip dispels a bound weapon | Equip the dummy instead of unequipping; never touch the right-hand entry |
| 3 | After reverting, the left hand stays empty so 2H block does not come back | Force a slot re-evaluation (`EquipObject` on the same weapon, or `EquipObjectInSlot`) |
| 4 | Engine picks 1H animations once the slot is RightHand despite `animationType` intact | Decide with the user: keep `RightHand` + accept, or hook the animation selection |
| 5 | Base form is shared: NPCs with the same weapon record see the change | Equip-event revert covers unequip; verify with an NPC nearby |
| 6 | `bAutoRevertOnSheathe` only ticks on input events | Acceptable (default off) or add a main-loop hook |

## Next session

0. Sanity: `cmake --build build --config Release`, then `sha256sum` the built and the installed DLL -
   they must match (`e95143c9...`). Startup log now also prints
   `equip slots: right=... left=... both=...`, and the menu page registers only when the framework
   module is actually loaded, not merely present on disk.
1. Vortex -> switch to the **AI dev profile** (SkyLink toolkit installed), deploy.
2. Install the plugin as a Vortex mod for that profile instead of a loose file in `Data`, so
   deploy/purge cycles cannot leave a stale DLL behind.
3. Drive the game through SkyLink (no screenshots-only loops):
   - `player.equipitem 13981` (Iron Greatsword) → press G → check notification + log state line
     (`right=`, `left=`, `tracked=`) → cast a left-hand spell to prove the hand is free.
   - Bound Battleaxe: summon, G, cast left-hand spell, confirm no dispel.
   - G again → confirm revert, then confirm block works (risk 3).
   - Equip another weapon while toggled (unequip path), save + load while toggled.
4. Fix what the logs show, rebuild (`cmake --build build --config Release`), repeat.
5. Then: MCM-equivalent polish (notification wording), README update, commit.
