# GripSwitch

SKSE64 plugin for Skyrim Special Edition / Anniversary Edition that switches an equipped two-handed weapon (physical or bound) between its two-handed and one-handed grip in place — without sheathing or re-equipping — freeing the left hand for spells, shields, torches, or off-hand weapons.

## Features

- **Seamless 2H ↔ 1H toggle** (default key: `G`, rebindable) with no equip/sheathe animation.
- **Full left-hand support** in 1H mode: equip and cast spells, summon 1H bound weapons, or use shields/torches while keeping the 2H weapon in the right hand.
- **Bound 2H weapon support**: toggle grip on Bound Battleaxe, cast spells in the left hand without dispelling it, and cleanly replace/reset when summoning a new 2H bound weapon.
- **Modded animation support**: uses your installed OAR/DAR 1H weapon idle and combat animations automatically.
- **Save persistence**: remembers 1H grip state across saves/loads via SKSE cosave serialization.
- **In-game settings**: configurable via SKSE Menu Framework or `Data/SKSE/Plugins/GripSwitch.ini`, including toggleable debug logging (`bDebugLogging=true` + `F4` state dump).

## Requirements

- **Skyrim SE / AE** (built with CommonLibSSE-NG)
- **SKSE64**
- **Address Library for SKSE Plugins**
- **Dynamic Grip Nemesis behavior patch** (`iDynamicGripMode` behavior graph support) — install Dynamic Grip's Nemesis patch and run Nemesis, then disable `DynamicGrip.dll` so GripSwitch owns the grip logic.
- **SKSE Menu Framework** *(optional)* — provides the in-game settings page; without it, configure via `GripSwitch.ini`.

## Installation

1. Install **Address Library** and run **Nemesis** with the Dynamic Grip behavior patch enabled.
2. If `Data/SKSE/Plugins/DynamicGrip.dll` is present, disable or remove it (keep the Nemesis-generated behavior files).
3. Copy `GripSwitch.dll` into `Data/SKSE/Plugins/`.
4. Launch Skyrim through SKSE. `Data/SKSE/Plugins/GripSwitch.ini` is created automatically on first run:

```ini
[General]
iToggleKey = 34
iToggleDevice = 0
bAutoRevertOnSheathe = false
bShowNotification = true
bDebugLogging = false
```

## How It Works

When toggling a two-handed weapon to one-handed grip, GripSwitch updates state in place instead of unequipping/re-equipping:

1. **Behavior graph**: sets `iDynamicGripMode = 2` (driven by the Nemesis behavior patch) and updates hand graph variables so the weapon stays in the right hand without triggering an equip animation.
2. **Weapon & process slots**: temporarily maps the weapon's `weaponData.animationType` to its 1H counterpart (so OAR/DAR 1H animations match) and shifts both `TESObjectWEAP::equipSlot` and `AIProcess::equippedForms` from `BothHands` to `RightHand`, clearing `AIProcess::equippedObjects[kLeft]`. Vanilla Skyrim's own conflict logic then allows left-hand spells/items in 1H mode and naturally dismisses the weapon when equipping a spell in 2H mode.
3. **Equip hooks & cosave**: Detours hooks on `ActorEquipManager::EquipObject` and `EquipSpell` cleanly reset grip state on right-hand/2H weapon swaps or 2H bound summons, and SKSE cosave callbacks (`GRPS`) restore 1H grip on save load.

## Building from Source

Requires CMake 3.21+, MSVC (VS 2022 Build Tools), and vcpkg (`simpleini`, `detours`):

```bash
cmake -B build -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release
```

Output: `build/Release/GripSwitch.dll`.
