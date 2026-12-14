# GripSwitch — methods tried, results, lessons

Goal: on a key press, move a two-handed weapon into the right hand, keep it drawn and visible,
free the left hand, and make stance/swing look one-handed.

State layers, because every failure so far is a disagreement between them:

1. **Form** (`TESObjectWEAP`): `weaponData.animationType`, `equipSlot`.
2. **Actor equip state**: `AIProcess::equippedObjects[Right/Left]`, inventory entries, `ExtraWorn`.
3. **Animation state**: graph variables `iRightHandType`, `iLeftHandType`, equipped flags.
4. **Render state**: the weapon's 3D node in the hand (biped object).

## Attempts

| # | Method | Changed | Observed | Lesson |
|---|---|---|---|---|
| 1 | Mutate `animationType` (6→3) + `SetEquipSlot(right)`, no equip | form only | 2H run animation, no swing, weapon on back | The animation state is not re-derived from the form. Editing metadata does nothing without an equip pass. Also mutates a shared record: every Iron Warhammer in the game. |
| 2 | Unequip(both) + equip(right), same frame, `applyNow=true`, `extra=nullptr` | state (right-only) | fists idle, 2H attack, no model | Without a worn `ExtraDataList` the item lands in the hand slot but no worn marker is set, so body/animation treat the hand as empty. |
| 3 | Same as 2, with worn extra resolved from `GetEquippedEntryData` | state | right hand + left empty, `drawn=true`, graph still `6/6`, no model | Engine bookkeeping is correct; the weapon node and animation state are not. |
| 4 | Deferred re-draw (`SetWeaponMagicDrawn(true)`, `DrawWeaponMagicHands(true)`, 4 frames) | nothing | already `drawn=true`, no change | Drawn state is not the missing piece. |
| 5 | OAR set: 160 vanilla 1hm clips served under `2hm_*` names (3P + 1P), condition `IsEquippedType(Type=0, Left hand=true)` | animation content | no visible change | Either the engine is playing a non-2hm family in this state, or the pose is wrong for a different reason (no weapon node). Does not distinguish which. |
| 6 | Queued swap (`queueEquip=true, applyNow=false`) with transient slot override | state | weapon fully unequipped | Queued work outlives the slot override; the reference mod's own comment says exactly this. Queued is unusable with a transient slot. |
| 7 | Two-phase: unequip frame N, equip frame N+1, `applyNow=true`, worn extra, transient slot per call | state | **untested** | Hypothesis: same-frame unequip+equip is coalesced into a slot edit, so the engine never runs a full equip (worn state, weapon node, animation state). |

## Reference implementation findings (Dynamic Two-Handed, github.com/vinymayan/Dynamic-Grip-NPC)

- Never mutates `animationType`. Handedness for the *look* comes from OAR condition types they ship.
- Hooks are **`write_call` trampolines inside** the engine routines, not detours at their entry:
  `RELOCATION_ID(37938)` + `0xe5` (SE) / `0x170` (AE) for equip, `RELOCATION_ID(37945)` + `0x138` / `0x1b9` for unequip.
  Their thunk intercepts the *inner apply call*, so the engine's own pipeline continues with the rewritten slot.
- Transient slot: `weapon->SetEquipSlot(slot)` → original call → `SetEquipSlot(originalSlot)`.
- Flags: equip `queue=false, force=false, sounds=true, applyNow=true`; unequip `queue=false, force=true, sounds=true, applyNow=true`.
- They resolve a worn `ExtraDataList` per hand and pass it to both halves.
- No draw calls anywhere in their mod.
- Inventory equips of a 2H weapon land visibly in one hand for them; a hotkey toggle exists only via their optional Input Manager.

## Open hypotheses, cheapest next

1. **H1 (two-frame split, attempt 7):** a fresh equip pass builds the node where a coalesced one does not. One build, already written. Cheapest.
2. **H2 (biped slot):** a 2H weapon's biped slot is "both hands", so an entry in the right-hand equip slot may never attach a model. Test by keeping the form's slot at `right` for a few seconds after the equip instead of restoring immediately.
3. **H3 (clip family):** the engine may play the unarmed family (`mt_*`) in this state, not `2hm_*`; the OAR set then has nothing to replace. Test by adding an OAR submod for `mt_idle`/`mt_walkforward`/`mt_runforward`/`mt_attack*` under the same condition and seeing which one changes the pose.
4. **H4 (interception point):** replicate the reference's `write_call` patch so our slot change is seen as the pipeline's own request. Most faithful, most work.

## Environment facts worth keeping

- OAR 3.2.1, SKSE Menu Framework installed on the AI dev profile; Item Stacking Tweaks not installed.
- OAR reads replacer mods only at startup.
- `IsEquippedType` evaluates `Actor::GetEquippedObject(left)`; a native 2H weapon reports the weapon in *both* views, our grip reports the left hand empty.
- Crash pattern seen twice: a stall/freeze inside `d3d11`/CommunityShaders render hooks, no CrashLogger report; unrelated to equip code as far as the stacks show.
- Log: `Documents\My Games\Skyrim Special Edition\SKSE\GripSwitch.log`.

## Later attempts

| # | Method | Changed | Observed | Lesson |
|---|---|---|---|---|
| 8 | `write_call` patch on the engine's inner equip call (`EquipObject+0x170` on AE), rewriting the slot to the right hand — the reference mod's actual mechanism | pipeline position | the patch fired (`inner equip: ... rewritten to the right hand`), result identical to 7: fists idle, 2H swing, left hand usable | Where in the pipeline the slot is changed is not the blocker. |
| 9 | Animation class change **plus** a real equip pass: `weaponData.animationType` 2H→1H, then unequip frame N / equip frame N+1 into the right hand, form slot left at `right` while the mode is on | form + state | **untested** | Hypothesis: the animation state is derived from the weapon's class, and a 2H class only has a 2H slot to look at, so a "2H class in the right-hand slot" is read as unarmed (idle) while the melee system still finds the weapon (2H swing, left hand free). This combination had never been tested: attempt 1 changed the class without an equip pass, attempts 2–8 did an equip pass without the class change. |

Observed signature of the "class mismatch" state (attempts 7 and 8), worth recognising again:
unarmed idle, 2H swings, left hand free, `get_equipped_items` reporting right-hand-only.
| 10 | Attempt 9 fixed to carry the inventory instance: the extra captured before the unequip is passed to the equip pass (the worn marker is gone by then, so `WornExtra` returns null and the equip lands on a bare stack) | form + state | **untested** | The equip pass had been running with `extra=0`, i.e. the same defect as attempt 2, which is why the weapon stayed on the back while the class change already produced a 1H stance. |

Signature of attempt 9 (class change works, equip does not): 1H stance, equip animation plays, weapon on the back, swings hit nothing, log `equip pass done ... extra=0x0`.

Ancillary: `bAlwaysActive=1` is already in `Skyrim.ini`, so alt-tab freezes are not the pause-on-focus case; they remain consistent with the CommunityShaders d3d11 device handling seen in the earlier stacks.
| 11 | Delay the equip pass by 120 ms on a worker thread so it cannot share a frame with the unequip | timing | passes now separate in the log; same result | Frame coalescing was not the cause. |
| 12 | `forceEquip=true` on the equip pass (the reference's remap path flags) | flags | same result | Force-equip is not the missing step. |
| 13 | `InventoryEntryData::SetWorn(true, false)` after the equip (log: `marked ... worn`), then `Set3DUpdateFlag(kModel)` + `AIProcess::Update3DModel` | worn state + 3D rebuild | same result | The worn marker is accepted but the weapon is still built as a back-slung mesh. |

Conclusion after 13 attempts: the engine bookkeeping accepts the state every time
(`GetEquippedObject(right) == weapon`, worn marker set, class 1H), the animation state reads `0/0`,
and the mesh is attached to the two-handed back node. The remaining explanation is a **node/biped
build** that is derived once and not rebuilt for a form whose class changed at run time — i.e. the
mesh was built as a 2H weapon and is never re-attached to the right-hand node.

Implication: a same-form, runtime re-slot cannot produce a correct one-handed weapon. The options
that do not fight that are (a) accept the reference mod's inventory-only behaviour, or (b) give the
player a **native one-handed clone form** of the weapon on toggle, so the engine builds the mesh,
nodes and animation state from a 1H form from the start.

## Reverse engineering the two working mods (14)

**Combat Gameplay Overhaul 33767** (Papyrus, no DLL, no SKSE plugin of its own):
- Grip change = `Weapon.SetEquipType(OneHandedSlot)` (same equipment-slot move we do), applied on hotkey, on item add, and by a `SearchFor2HW` sweep.
- Animation state = graph variables, e.g. `bUseAltGrip`, plus speed/lean variables.
- Ships 64 `.hkx` replacing `2hm_*` clips with one-handed-looking animations.
- Ships 3220 Nemesis behaviour patch files (`txt` XML) that add grip states to the graph.

**Dynamic Grip 110031** (`DynamicGrip.dll`, built with symbols):
- Thunk hooks: `EquipObject`, `UnEquipObject`, `BoundWeaponEquipObject`, `dupeEquipSlot`, `getEquipTypeIconDisplay`, `BlockNPCEquip`.
- Helpers: `mainFunctions::equipRightSlot`, `equipLeftSlot`, `unequipSlot`, `unequipLeftSlot`.
- Graph variables: `iDynamicGripMode`, `iLeftHandEquipped_DG`, plus `iRightHandType`/`iLeftHandType`/`iLeftHand`.
- Ships 1048 Nemesis patch files, 105 of them gated on `iDynamicGripMode`, across `0_master` and `1hm_behavior`.
- Ships **no** animations: its behaviour states reuse the game's own clips.

**Conclusion:** neither mod changes the weapon's animation class. Both do only the equip-slot move we already do, publish a graph variable, and let a **behaviour patch** animate the weapon and its mesh node. Vanilla has no state for "two-handed weapon in a one-handed slot", which is exactly our signature (`types=0/0`, mesh slung on the back). A plugin-only solution cannot produce the model in the hand; the behaviour layer is the missing half, not more engine calls.

## 15. Graph variables held, mesh still on the back (decisive measurement)

Keeper log over 3 seconds after a grip switch:

```
grip keeper 12: want right=3 read 3/0
...
grip keeper 1: want right=3 read 3/0
[equip pass] types=3/0 equipped=0/0
```

The animation state **did** become "one-handed weapon in the right hand, left empty" and stayed there.
The weapon mesh still rendered on the character's back and swings hit nothing.

That isolates the failure: `iRightHandType`/`iLeftHandType` drive the *clip selection*, not the mesh
node or the melee weapon. The in-hand representation is built by the equip pipeline and/or the
animation behaviour, and it is not rebuilt for a form whose slot was changed at run time outside that
pipeline. `iRightHandEquipped` reads `0/0` while the weapon is nominally in the right hand, which is
the mismatch in one number.

Both reference implementations ship a Nemesis behaviour patch for exactly this (1048 and 3220 graph
patch files); neither ships a way to do it from a plugin alone. The behaviour layer is not optional.

## 16. What actually works: the measured state from a working implementation

A state dump taken while Dynamic Grip's own toggle (Shift+X) was active in this game:

```
types=1/0            iRightHandType=1, iLeftHandType=0
equipped=6/0         iRightHandEquipped=6
grip=2               iDynamicGripMode=2   (not 1)
weapon 00013981 'Iron Warhammer' class=6 slot=00013F45 weapType=6
ai right='Iron Warhammer' left='none'
```

Reading of that:

- The weapon form is **untouched**: two-handed class 6, equip slot **both hands**.
- **No equip or unequip call happens at all** — which is why the transition is seamless.
- Only the left hand's process entry is dropped (`equippedObjects[kLeft] = null`).
- The animation state is published: mode 2, right-hand type 1, right-hand equipped 6.
- The generated behaviour patch (1048 files, gated on `iDynamicGripMode`) does the rest.

GripSwitch now reproduces exactly this in `bUseDynamicGripBehaviour=true` mode, and the mirror of it for the way back.

### Fixes that followed

- Our OAR replacement set (vanilla 1hm clips under `2hm_*` names) was **deleted**: it made the grip look vanilla and overrode the user's animation mods. With the behaviour patch in place it is unnecessary.
- `NotifyAnimationGraph("GripSwitchEvent")` + `"IdleForceDefaultState"` on revert **broke** the two-handed return (unarmed default stance, no attacks). Reverted; the remaining cosmetic issue is that the 2H idle keeps the one-handed-both-hands pose until the next movement or attack.
