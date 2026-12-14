# Two-Handed Left Cast

SKSE plugin for Skyrim SE/AE. Lets a two-handed weapon stay equipped while the left hand casts:
the weapon is moved to the right-hand equip slot in place, so its two-handed attack animations
and its two-handed classification are untouched, and bound weapons are never dispelled.

Built against CommonLibSSE-NG (multi-runtime: SE 1.5.97, AE 1.6.x, AE 1.7.x).

## Behaviour

| State | Stance |
|---|---|
| Hotkey not pressed | Vanilla two-handed. Blocking works as usual. |
| Hotkey pressed, no left-hand spell | Still vanilla two-handed. Nothing about the weapon changes. |
| Hotkey pressed, spell equipped in the left hand | Weapon goes to the right hand, spell in the left. Attacks still two-handed; blocking is replaced by casting. |
| Left-hand spell removed | Weapon returns to both hands automatically, blocking returns, the hotkey stays enabled. |
| Hotkey pressed again | Casting disabled, both hands restored. |

The weapon is reverted to `BothHands` on toggle-off, on weapon unequip, before save/load/new game,
and optionally on sheathe.

## Requirements

- Visual Studio 2022 (MSVC v143) + Windows SDK
- CMake 3.21+
- vcpkg (set `VCPKG_ROOT`)
- SKSE64 for your game version
- Optional: [SKSE Menu Framework](https://www.nexusmods.com/skyrimspecialedition/mods/120352) for the in-game settings page

## Build

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" `
  -DVCPKG_TARGET_TRIPLET=x64-windows-static-md
cmake --build build --config Release
```

Output: `build/Release/TwoHandedLeftCast.dll`.

## Install

Copy into `Data/`:

```
SKSE/Plugins/TwoHandedLeftCast.dll
SKSE/Plugins/TwoHandedLeftCast.ini
```

The INI is written back when you rebind via the menu, so it must be writable.

## Configuration

`Data/SKSE/Plugins/TwoHandedLeftCast.ini`

| Key | Default | Meaning |
|---|---|---|
| `iToggleKey` | `34` (0x22, G) | DirectInput scancode, or mouse button index |
| `iToggleDevice` | `0` | `0` keyboard, `1` mouse |
| `bAutoRevertOnSheathe` | `0` | Restore both hands when the weapon is sheathed |
| `bShowNotification` | `1` | Top-left message on every state change |

With SKSE Menu Framework installed the same settings live under
**Mod Control Panel → Two-Handed Left Cast → Settings**, where you can press *Bind key* and
then hit any keyboard key or mouse button.

## How it works

- `TESObjectWEAP::SetEquipSlot()` is changed in place while the weapon stays equipped; the
  right-hand `ExtraDataList` is never touched, so bound weapons do not dispel.
- `weaponData.animationType` is untouched, so two-handed animations stay.
- `ActorEquipManager::EquipSpell` and `EquipObject` are hooked: when a left-hand spell is
  equipped while casting is enabled, the weapon moves to the right hand *before* the engine
  checks hand exclusivity.
- Opening the Magic or Favorites menu also moves the weapon pre-emptively, because the menu
  equips spells through a path that never reaches those hooks; closing the menu without a
  left-hand spell restores both hands.
- If a spell still lands in the left hand while the weapon is in `BothHands` (a hotkey mod, a
  script), the equip event re-slots the weapon into the right hand immediately afterwards.
  Bound weapons are excluded from that repair, since they dispel on the unequip it would need.
- The mirrored left-hand entry is cleared through the equip manager, so the game's own
  bookkeeping stays consistent.

Log: `Documents/My Games/Skyrim Special Edition/SKSE/TwoHandedLeftCast.log`.
