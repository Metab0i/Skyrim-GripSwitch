# GripSwitch

![GripSwitch](media/thumbnail.jpg)

SKSE64 plugin for Skyrim Special Edition / Anniversary Edition that allows players to switch an equipped two-handed weapon (physical or bound) between two-handed and one-handed grips, without sheathing or re-equipping, freeing the left hand for spells, shields, torches, or off-hand weapons.

[![GripSwitch Demo](https://img.youtube.com/vi/EC714w_2API/hqdefault.jpg)](https://youtu.be/EC714w_2API)

## Features

- **Seamless 2H ↔ 1H toggle** (default key: `G`, rebindable) with no equip/sheathe animation.
- **Full left-hand support** in 1H mode: equip and cast spells, summon 1H bound weapons, or use shields/torches while keeping the 2H weapon in the right hand.
- **Bound 2H weapon support**: toggle grip on Bound Battleaxe (and modded `BoundItemEffect` 2H weapons), cast spells in the left hand without dispelling, recast cleanly without stacking effects, and dispel on sheathe.
- **Modded animation support**: uses your installed OAR/DAR 1H weapon idle and combat animations automatically.
- **Save persistence**: remembers 1H grip state across saves/loads via SKSE cosave serialization.
- **In-game settings**: configurable via SKSE Menu Framework or `Data/SKSE/Plugins/GripSwitch.ini`, including toggleable debug logging (`bDebugLogging=true` + `F4` state dump).

## Requirements

- **Skyrim SE / AE** (built with CommonLibSSE-NG)
- **SKSE64**
- **Address Library for SKSE Plugins**
- **Nemesis** (or **Pandora**): required to generate the included `GripSwitch` behavior patch (`behavior/Nemesis_Engine/mod/gripswitch/`).
- **SKSE Menu Framework** *(optional)*: provides the in-game settings page with live key/mouse rebinding; without it, configure via `GripSwitch.ini`.

## Installation

1. Install **Address Library for SKSE Plugins**.
2. Copy `GripSwitch.dll` into `Data/SKSE/Plugins/`.
3. Copy `behavior/Nemesis_Engine/` into `Data/Nemesis_Engine/`.
4. Run **Nemesis** (or Pandora), check **GripSwitch**, update engine, and launch behavior engine.
5. Launch Skyrim through SKSE. If `Data/SKSE/Plugins/GripSwitch.ini` does not exist yet, it is automatically generated on first launch with default settings (and updated automatically whenever you change settings in SKSE Menu Framework):

```ini
[General]
iToggleKey = 34
iToggleDevice = 0
bShowNotification = true
bDebugLogging = false
```

## How It Works

When toggling a two-handed weapon to one-handed grip, GripSwitch updates state in place instead of unequipping/re-equipping:

1. **Behavior graph**: sets `iGripSwitchMode = 1` and notifies `GripSwitchEvent` (driven by the included `GripSwitch` Nemesis behavior patch) while updating hand graph variables so the weapon stays in the right hand with full 1H idle, locomotion, block, and attack animations without triggering an equip animation.
2. **Weapon & process slots**: temporarily maps the weapon's `weaponData.animationType` to its 1H counterpart (so OAR/DAR 1H animations match) and shifts both `TESObjectWEAP::equipSlot` and `AIProcess::equippedForms` from `BothHands` to `RightHand`, clearing `AIProcess::equippedObjects[kLeft]`. Vanilla Skyrim's own conflict logic then allows left-hand spells/items in 1H mode and dismisses the weapon when equipping a spell in 2H mode.
3. **Hooks & cosave**: Detours hooks on `ActorEquipManager::EquipObject` and `EquipSpell` cleanly reset grip state on weapon swaps or 2H bound summons (and suppress vanilla's auto-restore of a previous right-hand spell when equipping a left-hand spell in 1H grip); a vtable hook on `BoundItemEffect::ProcessEvent` prevents left-hand spell equips from dispelling a bound 2H weapon while preserving sheathe dispel; SKSE cosave callbacks (`GRPS`) restore 1H grip on save load.

## Building from Source

Requires CMake 3.21+, MSVC (VS 2022 Build Tools), and vcpkg (`simpleini`, `detours`):

```bash
cmake -B build -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release
cmake --build build --config Release --target package_mod
```

Outputs: `build/Release/GripSwitch.dll` and Nexus-ready archive `build/GripSwitch-1.0.0.zip`.

## Credits

- **Combat Gameplay Overhaul (CGO)** and **Dynamic Grip**: sources of inspiration and ideas for grip-switching behavior and mechanics.
