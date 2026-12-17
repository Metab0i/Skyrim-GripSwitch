# GripSwitch Test Cases

## Baseline Invariants (`baseline*`)
Every scenario marked `baseline*` must verify all of the following in **both 3rd-person and 1st-person**, **standing and moving**:
1. **Idle / combat stance**: Correct fighting stance and OAR/modded idle clip (no unintended vanilla fallback, no H2H stance, no 2H hold while in 1H mode, no 1H/dual-wield hold when back in 2H mode).
2. **Sheathing**: Expected sheathing animation and sheath bone (`WeaponMace`/`WeaponAxe` on hip when `sheathOnHip=true`; `WeaponBack` + 2H sheathe animation when `sheathOnHip=false`).
3. **Unsheathing**: Expected unsheathing animation and hand attachment (`Weapon` bone attached, no double/cut-off draw, no 2H hold when unsheathing while walking or running).
4. **Swinging & speed**: Correct swing animation for active grip; 1H mode preserves the 2H weapon's swing speed.
5. **Erratic movement during swing**: Strafing side-to-side / forward-back while swinging commits to the swing (`weaponSwing` → `HitFrame` → `attackStop`) without endlessly re-initiating.
6. **Blocking**: Correct block animation and functional block (`blockStartOut` → `blockStop`) in 2H mode, 1H empty left hand, and 1H + shield.
7. **Control integrity**: Character never loses attack, block, sheathe, or jump ability after sheathing, unsheathing, equipping, unequipping, or switching grips.
8. **3D models & effects**: Weapon, shield, torch, and spell models/VFX appear on the expected bones and disappear cleanly on unequip/sheathe (no invisible weapon in hand, no orphaned model on back/hip/hand, no floating 1st-person left-hand spell).

---

## 1. 2H in 2H Mode (Control / No-Regression)
Test with both **2H Axe/Warhammer** (`kTwoHandAxe`, type 6) and **2H Greatsword** (`kTwoHandSword`, type 5):
- Unsheathing animation and hand attachment match vanilla 2H.
- Sheathing animation and back attachment match vanilla 2H.
- Swinging animation and swing speed match vanilla 2H (including erratic movement).
- Block animation and block state match vanilla 2H.
- With `autoGripSwitch=false`: equipping a spell, shield, torch, or 1H weapon in the left hand unequips the 2H weapon (vanilla behavior) without corrupting stance.

---

## 2. Manual Grip Switch (`G` Hotkey) — Static 2H
Test with both `kTwoHandAxe` and `kTwoHandSword`:
- **2H → 1H → 2H while drawn** (standing & moving): `baseline*` in both grips.
- **1H + left-hand item → switch back to 2H**:
  - With spell in left hand: spell unequips cleanly (including 1st-person left hand), `baseline*` in 2H.
  - With torch in left hand: torch unequips cleanly, `baseline*` in 2H.
  - With shield in left hand: shield unequips cleanly, `baseline*` in 2H.
  - With 1H weapon in left hand: off-hand weapon unequips cleanly, `baseline*` in 2H (attack & block still work).
- **1H + left-hand item → unequip 2H weapon**:
  - With torch / shield / spell in left hand: left-hand item stays functional (no H2H / dead torch / dead shield), 1st-person right-hand weapon model is removed.
- **Sheathe / unsheathe in 1H mode** (standing, walking, running) under both `sheathOnHip=true` and `sheathOnHip=false`: `baseline*`.
- **Hotkey while sheathed**: No empty-hand or stuck-on-hip/back desync on subsequent unsheathe.
- **No-op on genuine 1H weapons**: Pressing hotkey while holding a native 1H weapon (with empty left hand, spell, shield, or dual-wield) does nothing.

---

## 3. Automatic 1H Mode Switch (`autoGripSwitch=true`) — Static 2H
- All cases from **Section 1 (2H in 2H mode)**.
- **Equipping a torch** (from 2H drawn):
  - Auto-switches to 1H → `baseline*`.
  - Left hand does not lose torch state upon sheathing and unsheathing the weapon.
  - Unequipping torch (idle and mid-swing) → auto-reverts to 2H → `baseline*` (next swing is 2H, attack/block intact).
- **Equipping a spell** (from 2H drawn):
  - Auto-switches to 1H → cast spell + swing 2H → `baseline*`.
  - Unequipping spell → auto-reverts to 2H → `baseline*`.
- **Equipping a shield** (from 2H drawn):
  - Auto-switches to 1H → block + bash + swing → `baseline*`.
  - Unequipping shield → auto-reverts to 2H → `baseline*`.
- **Equipping a second weapon** (from 2H drawn):
  - Auto-switches to 1H → right swing + left swing + dual attack → `baseline*`.
  - Unequipping off-hand weapon → auto-reverts to 2H → `baseline*`.
- **Equipping 2H while left hand is already occupied** (torch, spell, shield, or 1H weapon already equipped, both rested and in combat stance):
  - Enters 1H grip directly → `baseline*`.
- **Rapid cycling**: Equip/unequip torch → shield → spell → 1H weapon back-to-back → no lost attack, block, or sheathe ability.

---

## 4. Bound 2H Weapons (Cast as Spell, e.g. Bound Battleaxe)
- **Manual 2H → 1H → 2H**: Weapon is not dispelled, single active magic effect (no stacking), model visible in 1st & 3rd person, `baseline*`.
- **1H + spell** (manual & auto-grip): Equipping, casting, and unequipping a left-hand spell does not dispel the bound weapon, does not stack effects, and preserves attack/block after unequip.
- **1H + torch / shield / 1H weapon** (manual & auto-grip): `baseline*`, attack/block preserved after unequipping left-hand item.
- **Sheathing bound 2H in 1H mode**:
  - Empty left hand: cleanly dispels bound weapon, jump/movement/re-cast remain intact.
  - With torch or shield in left hand: dispels bound weapon while torch/shield stays functional (does not turn into H2H/left fist).
- **Re-casting Bound Battleaxe (2H) from left hand while holding a 2H (static or bound) in 1H mode**: Cleanly replaces right-hand weapon with fresh 2H bound weapon, no effect stacking, no invisible 3rd-person model, no H2H.
- **Bound 1H weapon (Bound Sword) in left hand + 2H in 1H mode → switch back to 2H**: Dispels left-hand bound sword cleanly.

---

## 5. Remembered 1H Grip (`rememberGrip=true`) & Weapon Swapping
- Switch static 2H to 1H → unequip or swap to bow / 1H+shield → re-equip static 2H (both rested and in combat stance): restores 1H grip cleanly, `baseline*`.
- Bound 2H weapons are **not** remembered across dispel and recast.

---

## 6. Dual Wielding (Regression)
- Native 1H + 1H dual wield: equipping left-hand weapon does not unequip right-hand weapon, both hands swing and block/dual-attack normally.

---

## 7. Save / Reload Persistence (Cosave)
- Save while static 2H is in 1H mode (both drawn and sheathed) → reload save → grip state, swing speed, animations, and hotkey toggle back to 2H work immediately.

---

## 8. NPC Isolation
- An NPC equipped with the same base 2H `TESObjectWEAP` form as the player remains in 2H grip when the player switches to 1H.

---

## 9. Configuration Matrix
Key suites (Sections 2–5) must pass across:
- `sheathOnHip`: `true` vs `false`
- `autoGripSwitch`: `true` vs `false`
- `rememberGrip`: `true` vs `false`
- Camera: 3rd-person vs 1st-person
