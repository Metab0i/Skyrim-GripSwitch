# GripSwitch — changes for author review

Base: originally `v1.3.8`, commit `de4fee8` ("fix locomotion animation desync
on torch auto-grip and 2H re-equip while moving"); rebased onto upstream
`v2.0.0` (`ee94364`, master). The 2.0 left-hand/dual-wield changes were kept;
all `GripSwitchEvent` senders in `src/main.cpp` are now absolute
(`GripSwitchTo1H`/`GripSwitchTo2H`).

Built and in-game tested by the reporter against `de4fee8`; the final build
is `GripSwitch-1.3.8-event.zip` (`GripSwitch.dll` 823,808 bytes, Release,
VS 2026, `-DVCPKG_MANIFEST_MODE=OFF`). The rebase onto `v2.0.0` itself has
only been compile-checked, not yet in-game tested.

## TL;DR

Three independent double-hit bugs were fixed, plus the Nemesis patch
generation was made correct. The main one — a sheathed auto-cast
contaminating the 2H locomotion graph — is fixed by **deferring the
auto-grip until the weapon is drawn**, event-based, not polled.

## 1. Sheathed auto-cast double-hit (main bug)

**Symptom:** hotbar-casting a left-hand spell while sheathed auto-gripped
the 2H weapon to 1H and unsheathed; after the spell was unequipped and
auto-revert restored 2H, the next moving 2H attack fired hit events twice
(`preHitFrame`/`weaponSwing`/`HitFrame`, ~35–550 ms apart) until re-equip.
Drawn auto-cast was clean.

**Fix:** in the auto-grip entry points (`OnObject` ~line 1459 and
`OnSpell` ~line 1974 in `src/main.cpp`), if `WEAPON_STATE` is
`kSheathed`/`kWantToSheathe`/`kSheathing`, only *arm* the grip
(`g_armed` + `g_autoSwitched`) and defer. `g_tracked`,
`iGripSwitchMode`, `iRightHandType` and the OAR type stay 2H, so the
draw is a clean vanilla 2H draw with no back-draw sync.

The deferred grip is applied from `DrawAnimSink` on the existing
`WeapEquip_Out`/`WeapEquip_OutMoving` event (`TryApplyDeferredAutoGrip`,
~line 1579): `kDrawn` + weapon attached to hand + left hand non-empty,
then `EnterOneHandedGrip(player, true)`. Two bounded retries (+40 ms,
+100 ms) cover a lagging hand attach; a single 1.5 s safety shot covers
a draw that never fires the event. No polling loop. Deferred state is
cleared in `Revert()`, `ResetGripForSwitch()` and `ClearGripQuiet()`.

**Why this works:** previously `EnterOneHandedGrip` flipped mode while
sheathed, so the draw ran the back-draw path (`g_allowTwoHandDrawUntilMs`
→ `syncGrip` sending `GripSwitchTo1H`), leaving `GS_` wrappers entered
in state 1 that the later `Revert()` could not settle.

## 2. Burst equip swallowed a fresh right-hand equip

`g_suppressRightAutoRestoreMs` (150 ms) swallowed a fresh right-hand
equip in a left+right burst. Fix: `g_equipDepth` counter around vanilla
`g_equipObject`/`g_doEquipSpell`; the suppress block only fires when
`depth > 0` or the incoming form is already the right-hand occupant.
Test `33_burst_left_right_spell_no_wait`.

## 3. 1H → 2H revert left `GS_` wrappers in state 1

Attack/BlockHit `GS_` wrappers got `GripSwitchEvent` transitions
(previously entry-only via `startStateId`), and `Revert()` now sends
`GripSwitchTo2H` immediately and again at +200 ms. Test
`34_revert_to_2h_moving_swing_single`.

## 4. Absolute grip events

`GripSwitchEvent` (toggle) → `GripSwitchTo1H` / `GripSwitchTo2H`
(absolute): state 0 (`_2H`) transitions on `GripSwitchTo1H` → state 1;
state 1 (`_1H`) on `GripSwitchTo2H` → state 0. All 9 C++ senders made
directional; `isAutoLeft` removed from the direct-equip path in
`OnObject`. (Swap to 2H from spell confirmed working.)

## 5. Nemesis patch generation

- `behavior/generate_patch.py`: `use_trans = True` unconditionally
  (ManualSelector + `STATE_PAIRS`); `eventNames`/`eventInfos`
  `numelements` recomputed from actual entry counts (off-by-2 broke
  Nemesis/hkxcmd → A-pose); `eventInfos` MOD_CODE region normalised to
  one block with exactly two flags `hkobject`s.
- `behavior/patch_attack_transitions.py` (new): post-processor applying
  transitions to already-generated `.txt` files (vanilla XMLs not on
  disk). Idempotent; also rewrites `$2`/`$3` eventIds, metadata,
  `eventInfos` block, `numelements`. 60 more files; 0 transition-less
  remain.
- Regenerated `behavior/Nemesis_Engine/mod/gripswitch/**` (222 files).

## 6. Cleanup of failed experiments

Removed: the `ScheduleRevertRefresh` 2 s poll (dead, no caller), the
graph-1 `iState` coercion in `OnSetGraphVariableInt` (09:27 log still
doubled), the third `GripSwitchTo2H` send at +600 ms in `Revert()`,
and the `DumpActiveGs` attack-tag dump in `src/diagnostics.h` (proved
all `GS_` wrappers were in state 0). Kept: back-draw `syncGrip` loop,
`TryReassertOnDraw`/`TryApplyRememberedGrip`, `[anim]` debug logging.

## Tests

In-game suite (`tests/plugin/test_runner.cpp`):

- `33_burst_left_right_spell_no_wait`
- `34_revert_to_2h_moving_swing_single`
- `35_sheathed_autocast_moving_swing_single` (sheathe → left-spell equip
  → unequip → moving swing)

## Review notes / open items

- The `variableNames` array is declared 230 but has 231 entries
  (pre-existing since v1.3.8; `iGripSwitchMode` is last) — ruled out as
  root cause, left as-is.
- `OnObject`/`OnSpell` duplicate the sheathed-deferral block; consider
  a shared helper when touching these again.
- Verify the regenerated Nemesis patch with a fresh Nemesis run before
  release; the `.txt` files were regenerated with `patch_attack_transitions.py`
  against the committed patch, not re-generated from vanilla XMLs.
