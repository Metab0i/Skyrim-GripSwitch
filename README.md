# GripSwitch

![GripSwitch](media/thumbnail.latest.jpg)

SKSE64 plugin for Skyrim Special Edition / Anniversary Edition that allows players to switch an equipped two-handed weapon (physical or bound) between two-handed and one-handed grips without sheathing or re-equipping, and to wield two-handed weapons in the left hand or dual-wield two-handed weapons, freeing the left hand for spells, shields, torches, or off-hand weapons.

[![GripSwitch Demo](https://img.youtube.com/vi/BWPxGEaJ6Bc/hqdefault.jpg)](https://youtu.be/BWPxGEaJ6Bc)

## Features

### Configurable Features

- **Rebindable grip toggle hotkey** (`iToggleKey = 34` / `G`, `iToggleDevice = 0` / keyboard): supports any keyboard key or mouse button.
- **Auto-grip switch** (`bAutoGripSwitch = true`, *on by default*): automatically switches a wielded 2H weapon to 1H when equipping a left-hand spell, shield, torch, or 1H weapon (and vice versa), and reverts back to 2H when the left hand is unequipped.
- **Left-hand & dual-wield 2H weapons** (`bAllowLeftHand2H = true`, *on by default*): equip physical 2H weapons directly in the left hand (solo, with a right-hand 1H weapon or spell, or dual-wielding two 2H weapons, including two copies of the same weapon), with full left-hand and dual attacks, auto-grip integration, and SKSE cosave persistence.
- **1H sheathing position** (`bSheathOnHip = false`, *hip sheathing off by default*): sheathes 1H-gripped 2H weapons on the back with full 2H back-sheathe and back-draw animations by default, or enable **Sheathe 1H grip on hip** (`bSheathOnHip = true`) to sheathe on the hip with 1H animations. Disabled automatically while IED + Weapon Styles integration is active so IED controls sheath placement without conflicts.
- **IED / Weapon Styles integration** (`bIedIntegration = true`, *on by default*): enables soft integration with Immersive Equipment Displays, Simple Dual Sheath, and Weapon Styles when those mods are installed.
- **Remember weapon grip** (`bRememberWeaponGrip = true`, *on by default*): remembers 1H grip per physical weapon across unequip/re-equip and saves/loads via SKSE cosave serialization (bound weapons are excluded).
- **Notifications & debug logging** (`bShowNotification = true`, `bDebugLogging = false`): toggleable HUD notifications and diagnostic logging (`F4` state dump), all configurable in SKSE Menu Framework or `Data/SKSE/Plugins/GripSwitch.ini` under `[General]`.

### Immersive Sheathing

Optional soft integration with **Simple Dual Sheath**, **Immersive Equipment Displays (IED)**, **Weapon Styles**, and **OAR - IED Conditions** (no hard dependency; auto-activates when detected):

- **Equipped & favorited 2H display on back or hip**: displays right-hand and left-hand 2H weapons (equipped and favorited) on opposite sides of the back or hip without overlapping, including dual-wielded 2H loadouts.
- **Weapon Styles draw/sheathe animations**: hooks OAR - IED Conditions (`IED_HasEquipmentSlot` and `IED_NodeEquippedPlacement`) so gripped right-hand and left-hand 2H weapons trigger the matching Weapon Styles draw and sheathe animations cleanly on both initial and subsequent draws.
- **Bundled IED presets**: ships matching ready-to-merge profiles (`GripSwitch - 2hw Back` and `GripSwitch - 2hw Hips`) for both `Profiles/Slot/` and `Profiles/NodeOverrides/` packaged directly into `Data/SKSE/Plugins/IED/Profiles/`.
- **Conflict-free control**: automatically disables GripSwitch's built-in hip-sheathe toggle while IED integration is active and guides you to switch placement in IED (uncheck **IED / Weapon Styles integration** to fall back to standalone mode).

### Other Features

- **Seamless 2H ↔ 1H toggle** with no equip/sheathe animation.
- **Full left-hand support** in 1H mode: equip and cast spells, dual-wield off-hand weapons, summon 1H bound weapons, or use shields/torches while keeping the 2H weapon in the right hand.
- **Zero NPC impact**: never persistently modifies `TESObjectWEAP` forms, so NPCs sharing the same weapon are unaffected.
- **Preserved 2H swing speed & 1H blocking**: keeps the weapon's original 2H swing speed in 1H grip and left-hand/dual-wield attacks (including standing, side, and backwards power attacks) and supports blocking/bashing with an empty left hand.
- **Bound 2H weapon support**: toggle grip on Bound Battleaxe (and modded `BoundItemEffect` 2H weapons), cast spells or block in 1H mode without dispelling, recast cleanly without stacking effects, and dispel on sheathe.
- **Modded animation support**: uses your installed OAR 1H weapon idle and combat animations automatically (player-only).

## Requirements

- **Skyrim SE / AE** (built with CommonLibSSE-NG)
- **SKSE64**
- **Address Library for SKSE Plugins**
- **Nemesis** (or **Pandora**): required to generate the included `GripSwitch` behavior patch (`behavior/Nemesis_Engine/mod/gripswitch/`).
- **SKSE Menu Framework** *(optional)*: provides the in-game settings page with live key/mouse rebinding; without it, configure via `GripSwitch.ini`.

### Optional (Recommended for Immersive Sheathing)

- **[Simple Dual Sheath](https://www.nexusmods.com/skyrimspecialedition/mods/50049)**: enables left-hand weapon sheathing and custom 2H left-hand sheath nodes.
- **[Immersive Equipment Displays (IED)](https://www.nexusmods.com/skyrimspecialedition/mods/62001)**: manages visible equipped/favorited 2H gear placement using GripSwitch's bundled Slot presets.
- **[Weapon Styles - Draw-Sheathe animations for IED](https://www.nexusmods.com/skyrimspecialedition/mods/85085)**: provides matching draw/sheathe animations for back and hip placements.
- **[Open Animation Replacer - IED Conditions - OAR 3.x Update](https://www.nexusmods.com/skyrimspecialedition/mods/191990)** *(recommended)*: required by Weapon Styles. Use this updated build instead of the older release, which no longer works on current OAR 3.x / AE.

## Installation

1. Install **Address Library for SKSE Plugins**.
2. Install the release archive with Vortex or Mod Organizer 2 (or extract into `Data/`). The archive includes `GripSwitch.dll`, the Nemesis patch, and both **GripSwitch - 2hw Back** and **GripSwitch - 2hw Hips** presets for IED’s **Display manager** and **Gear positioning**. The presets appear when IED is installed, but are not applied automatically.
3. Run **Nemesis** (or Pandora), check **GripSwitch**, update engine, and launch behavior engine.
4. Launch Skyrim through SKSE. If `Data/SKSE/Plugins/GripSwitch.ini` does not exist yet, it is automatically generated on first launch with default settings (and updated automatically whenever you change settings in SKSE Menu Framework):

```ini
[General]
iToggleKey = 34
iToggleDevice = 0
bShowNotification = true
bRememberWeaponGrip = true
bAutoGripSwitch = true
bSheathOnHip = false
bAllowLeftHand2H = true
bIedIntegration = true
bDebugLogging = false
```

### Immersive Sheathing Setup (Optional)

1. Install **[Simple Dual Sheath](https://www.nexusmods.com/skyrimspecialedition/mods/50049)**, **[Immersive Equipment Displays](https://www.nexusmods.com/skyrimspecialedition/mods/62001)**, **[Weapon Styles - Draw-Sheathe animations for IED](https://www.nexusmods.com/skyrimspecialedition/mods/85085)**, and **[Open Animation Replacer - IED Conditions - OAR 3.x Update](https://www.nexusmods.com/skyrimspecialedition/mods/191990)** (plus their own prerequisites such as Open Animation Replacer).
2. In `Data/SKSE/Plugins/SimpleDualSheath.ini`, enable left-hand 2H sheathing for the player:

```ini
[2HSword]
Flags=Player
SheathNode=WeaponBackLeft

[2HAxe]
Flags=Player
SheathNode=WeaponBackAxeMaceLeft
```

3. Launch Skyrim, press **Backspace** to open the IED menu, and make sure **View -> Display manager** is enabled:

![Step 1: Open Display manager in IED](media/ied_step1_display_manager.jpg)

4. In **Display manager - Equipment**, select **Global -> Player**, open the **Preset** dropdown, and choose **GripSwitch - 2hw Back** (back sheathing) or **GripSwitch - 2hw Hips** (hip sheathing):

![Step 2: Select GripSwitch IED preset](media/ied_step2_select_preset.jpg)

5. Click **Merge** to apply the preset:

![Step 3: Click Merge to apply preset](media/ied_step3_merge_preset.jpg)

6. In the IED top bar, enable **View -> Gear positioning**, select **Global -> Player**, choose the matching preset (**GripSwitch - 2hw Hips** for hip, or **GripSwitch - 2hw Back** to revert to back) from the **Preset** dropdown, and click **Merge**. Display manager controls unequipped/favorited displays; Gear positioning moves equipped 2H weapons so Weapon Styles and GripSwitch draw and sheathe them from the matching position.
7. *(Optional)* To switch back to GripSwitch's built-in hip toggle instead of IED, uncheck **IED / Weapon Styles integration** (`bIedIntegration = false`) in SKSE Menu Framework or `GripSwitch.ini`.

## How It Works

### Core Functionality

When toggling a two-handed weapon to one-handed grip, GripSwitch updates player state in place without unequipping/re-equipping and without persistently mutating `TESObjectWEAP`:

1. **Behavior graph & sheath node**: sets `iGripSwitchMode = 1` and notifies `GripSwitchTo1H` / `GripSwitchTo2H` (driven by the included `GripSwitch` Nemesis behavior patch), updates hand graph variables so the weapon stays in the right hand with full 1H idle, locomotion, block, and attack animations, and moves the sheathed weapon node between hip (1H) and back (2H) according to `bSheathOnHip`.
2. **Player-only hooks (zero NPC impact)**: shifts only the player's `AIProcess::equippedForms` from `BothHands` to `RightHand` and clears `AIProcess::equippedObjects[kLeft]`. Runtime hooks handle the rest strictly for the player:
   - `OpenAnimationReplacer` (`IsEquippedTypeCondition::EvaluateImpl`): reports 1H weapon type for the player so modded OAR 1H animations apply without affecting NPCs.
   - `PlayerCharacter::ActorValueOwner::GetActorValue` (`kWeaponSpeedMult` / `kLeftWeaponSpeedMult`) & `hkbClipGenerator::Activate`: scales both normal and unbound power-attack swing speeds so 2H weapons keep their original 2H swing speed in right-hand 1H, left-hand 2H, and dual-wield attacks.
   - `AttackBlockHandler::ProcessButton`: temporarily scopes 1H weapon metadata only for the synchronous input call so blocking and bashing work with an empty left hand.
   - `PlayerCharacter::NotifyAnimationGraph`: when `bSheathOnHip = false`, temporarily switches to 2H graph variables around `Unequip` and `WeapEquip` so 1H-gripped two-handed weapons play full 2H back-sheathe and back-draw animations, then restores 1H variables on `WeaponSheathe` / `WeapEquip_Out`.
3. **Equip/bound hooks, IED compatibility & cosave**: Detours hooks on `ActorEquipManager::EquipObject`, `UnequipObject`, and `DoEquipSpell` handle weapon swaps, left-hand/dual-wield 2H equips, 2H bound summons, off-hand equips, and optional auto-grip switching (suppressing Skyrim's InventoryMenu right-hand auto-restore and scoping 1H metadata during left-hand equips); a vtable hook on `BoundItemEffect::ProcessEvent` prevents off-hand equips from dispelling a bound 2H weapon while preserving sheathe dispel; optional runtime hooks (`src/ied_compat.h`) on OAR - IED Conditions translate gripped 2H equipment slots and back/hip placement hints for Weapon Styles; SKSE cosave callbacks (`GRPS`) persist active right-hand 1H grip, remembered per-weapon 1H grip, and left-hand 2H state across saves.

### Testing Modality

Because Skyrim behavior-graph and animation bugs rarely reproduce outside the live engine, GripSwitch includes an optional, unattended in-game SKSE test harness (`tests/plugin/test_runner.cpp` + `tests/run_tests.py`, excluded from release packages):

- **Architecture & IPC**: `GripSwitchTests.dll` is built behind `-DGRIPSWITCH_BUILD_TESTS=ON` and stays completely dormant unless `tests/run_tests.py` writes a temporary `GripSwitchTests.cfg` (cleaned up on exit). On launch, it loads any user-supplied `--save`, drives GripSwitch over SKSE's messaging interface (`src/test_ipc.h`: toggle grip, toggle settings in memory without touching `GripSwitch.ini`, query internal state), runs the suite on a worker thread synchronized with the game thread, writes structured results to `tests/results.json`, and exits Skyrim cleanly.
- **Live engine assertions**: Instead of relying on screenshots or manual observation, each test inspects live engine state directly:
  - **Animation graph**: active 1st-person and 3rd-person Havok `.hkx` clips (`hkbBehaviorGraph::activeNodes`) and graph variables (`iGripSwitchMode`, `iRightHandType`, `iRightHandEquipped`, `iLeftHandType`, `iState`) to catch H2H fallbacks and leaked 2H idle/run clips.
  - **Event timeline**: records `BSAnimationGraphEvent` streams (`BeginWeaponDraw`, `weaponDraw`, `BeginWeaponSheathe`, `WeaponSheathe`, `preHitFrame`, `weaponSwing`, `HitFrame`, `attackStop`, `blockStartOut`, `blockStop`) to verify draw/sheathe animation type, detect double-draw cut-offs, verify swing/block completion, and catch infinite swing-restart loops.
  - **3D skeleton & effects**: checks 3P `NiNode` attachments (`WEAPON`, `WeaponBack`, `WeaponMace`/`WeaponAxe`/`WeaponSword`, `SHIELD`, `Torch`) and active bound-weapon magic effects (`boundEffectCount`) to catch invisible/detached weapons, wrong sheath placement, and stacked or prematurely dispelled bound weapons.
  - **Movement injection**: drives `PlayerControls::data.moveInputVec` and `running` on the game thread to test standing, walking, running, and rapid 4-diagonal erratic strafing during swings and unsheathes without needing window focus.
- **Condition-based waits**: after each action, tests wait until GripSwitch reports no pending follow-up tasks or open timing windows and the player's equipment, graph, and clip state has held still, instead of sleeping a fixed time. The runner has no suite timeout: it returns when Skyrim exits after the last test, and `results.json` lists per-test wait time plus the slowest wait sites.
- **Debugging & regression workflow**: `--filter <substring>` runs isolated tests in under a minute during root-cause debugging, `--tier smoke` runs one 3rd-person test per area as a quick check, `--rerun-failed` repeats only the last run's failures, and `--fail-fast` stops at the first failure. Every failure dumps a full JSON snapshot (graph variables, active 1P/3P clips, bone counts, and recent animation events) alongside `GripSwitch.log`. Once an isolated fix passes, the full 44-test suite (1P, 3P, and moving) runs end-to-end across static and bound 2H weapons, left-hand and dual-wield 2H loadouts, manual and auto-grip, hip and back sheathing, IED/Weapon Styles integration, left-hand torch/shield/spell/dagger, remembered swaps, and movement to catch regressions before release.

## Building from Source

Requires CMake 3.21+, MSVC (VS 2022 Build Tools), and vcpkg (`simpleini`, `detours`):

```bash
cmake -B build -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release
cmake --build build --config Release --target package_mod
```

Outputs: `build/Release/GripSwitch.dll` and Nexus-ready archive `build/GripSwitch-*.*.*.zip`.

## Credits

- **Combat Gameplay Overhaul (CGO)** and **Dynamic Grip**: sources of inspiration and ideas for grip-switching behavior and mechanics.
