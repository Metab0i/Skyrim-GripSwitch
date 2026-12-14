Scriptname DSerCombatGameplayOverhaul extends ReferenceAlias
;Player script for Combat Gameplay Overhaul

;======= PROPERTIES ===========
DSerCombatGameplayOverhaulMCM property CombatGameplayOverhaulMCM auto

Actor Property PlayerRef auto

GlobalVariable Property GripHotkey auto
GlobalVariable Property GripHotkey_DoubleTapEnabled auto
GlobalVariable Property GripHotkey_ModifierEnabled auto
GlobalVariable Property GripHotkey_ModifierHotkey auto
GlobalVariable Property DodgeInputType auto
GlobalVariable Property DodgeHotkey auto
GlobalVariable Property DodgeHotkey_DoubleTapEnabled auto
GlobalVariable Property DodgeHotkey_ModifierEnabled auto
GlobalVariable Property DodgeHotkey_ModifierHotkey auto
GlobalVariable Property SkillsMatch auto
GlobalVariable Property PowerAttackCasting auto
GlobalVariable Property DamageChange auto
GlobalVariable Property Combat360Hotkey auto
GlobalVariable Property RefreshNPCScripts auto

sound property SwitchToSound auto
sound property SwitchBackSound auto

formlist property StaffSpellFormList auto

spell property DamageChange_Spell auto
spell property CGONPCCloak auto
spell property DodgeRoll_StaminaDamage auto

magiceffect property CGONPCCloak_effect auto
magiceffect property DodgeRoll_StaminaDamage_effect auto

perk property DodgeRoll_iFrames auto
perk property SweepingAttacks auto

;======= VARIABLES ===========
;Equipment
weapon EquippedWeaponRight
weapon EquippedWeaponLeft
enchantment StaffEnch
spell StaffSpellEquivalent

;Weapon Types
int WeaponTypeRight

;Equipslots
equipslot OneHandedSlot
equipslot TwoHandedSlot

;Weapon Skill
string WeaponSkill

;Utility
bool ScriptRunning = false
bool NoEquipEvents = false
bool GripHotkey_DoubleTapReady = false
bool GripHotkey_ModifierIsHeld = false
bool DodgeHotkey_ModifierIsHeld = false
bool DelayOnObjectEquippedEvent = false
bool AttackControl_IsHeld = false
bool InMenu = false
float AttackControl_HoldTime = 0.0
;=============================


Event OnInit()
	utility.wait(2) ;wait until character creation is done (alternate start mod compatibility)
	
	OneHandedSlot = Game.GetForm(0x00013F42) As EquipSlot	;weapon slot for a one handed weapon
	TwoHandedSlot = Game.GetForm(0x00013F45) As EquipSlot	;weapon slot for a two handed weapon
	
	RegisterForKey(76) ;Register for Num5
	RegisterForAllMenus()
	
	;Add the iFrames and Sweeping Attacks perks
	If !PlayerRef.HasPerk(DodgeRoll_iFrames)
		PlayerRef.AddPerk(DodgeRoll_iFrames)
	EndIf
	If !PlayerRef.HasPerk(SweepingAttacks)
		PlayerRef.AddPerk(SweepingAttacks)
	EndIf
	
	;Check for right hand weapon and fill any necessary variables for grip changing
	If PlayerRef.GetEquippedObject(1) && PlayerRef.GetEquippedObject(1) as weapon
		weapon InitWeapon = PlayerRef.GetEquippedObject(1) as weapon
		;self.OnObjectEquipped(PlayerRef.GetEquippedObject(1), none)
		PlayerRef.UnequipItem(InitWeapon, false, true)
		utility.wait(0.25)
		PlayerRef.EquipItem(InitWeapon, false, true)
	EndIf
	
	debug.Notification("CGO has been installed.")
	
	;Find any two-handed weapons on the player and change their slot to one-handed
	SearchFor2HW()
EndEvent

Event OnPlayerLoadGame()
	DamageChangeMaintenance()
	Maintenance()
EndEvent

Function DamageChangeMaintenance()
	;Separate from regular maintenance because this function is also called by the MCM menu script
	DamageChange_Spell.SetNthEffectMagnitude(0, DamageChange.GetValue())
	DamageChange_Spell.SetNthEffectMagnitude(1, DamageChange.GetValue())
	DamageChange_Spell.SetNthEffectMagnitude(2, DamageChange.GetValue())
	PlayerRef.RemoveSpell(DamageChange_Spell)
	utility.waitmenumode(0.25)
	PlayerRef.AddSpell(DamageChange_Spell, false)
	;debug.trace("[CGO] Damage change spell maintenance complete.")
EndFunction

Function Maintenance()
	RegisterForKey(76) ;Register for Num5
	RegisterForAllMenus()
	
	;Add the iFrames and Sweeping Attacks perks if they're missing
	If !PlayerRef.HasPerk(DodgeRoll_iFrames)
		PlayerRef.AddPerk(DodgeRoll_iFrames)
	EndIf
	If !PlayerRef.HasPerk(SweepingAttacks)
		PlayerRef.AddPerk(SweepingAttacks)
	EndIf
	
	;Make sure the player has the player abilities
	If !PlayerRef.HasMagicEffect(CGONPCCloak_effect)
		PlayerRef.AddSpell(CGONPCCloak, false)
	EndIf
	If !PlayerRef.HasMagicEffect(DodgeRoll_StaminaDamage_effect)
		PlayerRef.AddSpell(DodgeRoll_StaminaDamage, false)
	EndIf
	
	
	SearchFor2HW()
	RefreshNPCScripts()
	debug.trace("[CGO] Maintenance complete.")
EndFunction

Function RegisterForAllMenus()
	RegisterForMenu("BarterMenu")
	RegisterForMenu("Book Menu")
	RegisterForMenu("Console")
	RegisterForMenu("Console Native UI Menu")
	RegisterForMenu("ContainerMenu")
	RegisterForMenu("Crafting Menu")
	RegisterForMenu("Credits Menu")
	RegisterForMenu("Cursor Menu")
	RegisterForMenu("Debug Text Menu")
	RegisterForMenu("Dialogue Menu")
	RegisterForMenu("Fader Menu")
	RegisterForMenu("FavoritesMenu")
	RegisterForMenu("GiftMenu")
	RegisterForMenu("HUD Menu")
	RegisterForMenu("InventoryMenu")
	RegisterForMenu("Journal Menu")
	RegisterForMenu("Kinect Menu")
	RegisterForMenu("LevelUp Menu")
	RegisterForMenu("Loading Menu")
	RegisterForMenu("Lockpicking Menu")
	RegisterForMenu("MagicMenu")
	RegisterForMenu("Main Menu")
	RegisterForMenu("MapMenu")
	RegisterForMenu("MessageBoxMenu")
	RegisterForMenu("Mist Menu")
	RegisterForMenu("Overlay Interaction Menu")
	RegisterForMenu("Overlay Menu")
	RegisterForMenu("Quantity Menu")
	RegisterForMenu("RaceSex Menu")
	RegisterForMenu("Sleep/Wait Menu")
	RegisterForMenu("StatsMenu")
	RegisterForMenu("TitleSequence Menu")
	RegisterForMenu("Top Menu")
	RegisterForMenu("Training Menu")
	RegisterForMenu("Tutorial Menu")
	RegisterForMenu("TweenMenu")
EndFunction

Function SearchFor2HW()
	int i = PlayerRef.GetNumItems() - 1
	
	While i >= 0
		form Item = PlayerRef.GetNthForm(i)
		If Item as weapon && ((Item as weapon).GetEquipType() == TwoHandedSlot) && ((Item as weapon).GetWeaponType() == 5 || (Item as weapon).GetWeaponType() == 6)
			(Item as weapon).SetEquipType(OneHandedSlot)
			;SlotChangedWeapons.AddForm(Item)
			;debug.notification("[CGO] Changed " + (Item as Weapon).GetName() + " to one-handed slot")
			debug.trace("[CGO] Changed " + (Item as Weapon).GetName() + " to one-handed slot")
		EndIf
		i -= 1
	EndWhile
EndFunction

Event OnItemAdded(Form akBaseItem, int aiItemCount, ObjectReference akItemReference, ObjectReference akSourceContainer)
	If akBaseItem as weapon && ((akBaseItem as weapon).GetEquipType() == TwoHandedSlot) && ((akBaseItem as weapon).GetWeaponType() == 5 || (akBaseItem as weapon).GetWeaponType() == 6)
		(akBaseItem as weapon).SetEquipType(OneHandedSlot)
		;SlotChangedWeapons.AddForm(akBaseItem)
		;debug.notification("[CGO] Changed " + (akBaseItem as Weapon).GetName() + " to one handed slot")
		debug.trace("[CGO] Changed " + (akBaseItem as Weapon).GetName() + " to one handed slot")
	EndIf
EndEvent

Event OnAnimationEvent(ObjectReference akSource, String asEventName)
	If asEventName == "HitFrame" && WeaponTypeRight == 8 && (PlayerRef as objectReference).GetAnimationVariableBool("bUseAltGrip")
		;Cast the staff spell during a power attack
		StaffSpellEquivalent.Cast(PlayerRef as ObjectReference)
		utility.waitmenumode(0.1)
		UnregisterForAnimationEvent(PlayerRef, "HitFrame")
	ElseIf asEventName == "HitFrame"
		;Disable HitFrame
		utility.waitmenumode(0.1)
		UnregisterForAnimationEvent(PlayerRef, "HitFrame")
	ElseIf asEventName == "preHitFrame"
		;Stop the enchantment from firing during an attack
		weapon SavedStaff = EquippedWeaponRight
		EquippedWeaponRight.SetEnchantment(none)
		utility.wait(0.5)
		If EquippedWeaponRight == SavedStaff
			EquippedWeaponRight.SetEnchantment(StaffEnch)
		endIf
	EndIf
EndEvent

Event OnUpdate()
	If GripHotkey_DoubleTapReady
		GripHotkey_DoubleTapReady = false
	ElseIf AttackControl_IsHeld
		;Handles power attacks and casting for staffs in greatsword grip
		AttackControl_HoldTime += 0.2
		if(AttackControl_HoldTime >= 0.4)
			;Check if there is an equivalent spell and enough charge to cast it
			bool CanCast = false
			if StaffSpellEquivalent && PowerAttackCasting.GetValue()
				if PlayerRef.GetAV("RightItemCharge") as int - StaffSpellEquivalent.GetEffectiveMagickaCost(PlayerRef) > 0
					PlayerRef.DamageAV("RightItemCharge", StaffSpellEquivalent.GetEffectiveMagickaCost(PlayerRef) as float)
					CanCast = true
				endIf
			endIf
			
			;Check movement direction and play the corresponding power attack
			if (PlayerRef as objectReference).GetAnimationVariableInt("iSyncIdleLocomotion") > 0
				if (PlayerRef as objectReference).GetAnimationVariableFloat("Direction") >= 0.875 || (PlayerRef as objectReference).GetAnimationVariableFloat("Direction") <= 0.125
					;Forward Power Attack
					debug.SendAnimationEvent(PlayerRef, "attackPowerStartForward")
				elseIf (PlayerRef as objectReference).GetAnimationVariableFloat("Direction") > 0.125 && (PlayerRef as objectReference).GetAnimationVariableFloat("Direction") < 0.375
					;Right Power Attack
					debug.SendAnimationEvent(PlayerRef, "attackPowerStartRight")
				elseIf (PlayerRef as objectReference).GetAnimationVariableFloat("Direction") >= 0.375 && (PlayerRef as objectReference).GetAnimationVariableFloat("Direction") <= 0.625
					;Backward Power Attack
					debug.SendAnimationEvent(PlayerRef, "attackPowerStartBackward")
				elseIf (PlayerRef as objectReference).GetAnimationVariableFloat("Direction") > 0.625 && (PlayerRef as objectReference).GetAnimationVariableFloat("Direction") < 0.875
					;Left Power Attack
					debug.SendAnimationEvent(PlayerRef, "attackPowerStartLeft")
				endIf
			else
				;In-Place Power Attack
				debug.SendAnimationEvent(PlayerRef, "attackPowerStartInPlace")
			endIf
			
			;Prepare to cast the staff
			If CanCast && PowerAttackCasting.GetValue()
				If StaffSpellEquivalent.GetNthEffectMagicEffect(0).GetCastingType() == 1 ;Fire and Forget
					RegisterForAnimationEvent(PlayerRef, "HitFrame")
				;ElseIf StaffSpellEquivalent.GetNthEffectMagicEffect(0).GetCastingType() == 2 ;Concentration
					;Disabled casting for concentration staffs, it doesn't look right
					;RegisterForAnimationEvent(PlayerRef, "HitFrame")
				EndIf
			EndIf
		else
			RegisterForSingleUpdate(0.2)
		endIf
	EndIf
EndEvent

Event OnControlDown(string control)
	If control == "Right Attack/Block" && !Utility.IsInMenuMode() && !(PlayerRef as objectReference).GetAnimationVariableBool("Isblocking") && !(PlayerRef as objectReference).GetAnimationVariableBool("IsBashing")
		;Used to make staffs attack
		;Changing the animation settings for ActionRightAttack in the CK doesn't work, so this is scripted instead
		AttackControl_HoldTime = 0.0
		AttackControl_IsHeld = true
		utility.wait(0.1)
		debug.SendAnimationEvent(PlayerRef, "attackStart")
		if AttackControl_IsHeld
			RegisterForSingleUpdate(0.2)
		endIf
	EndIf
EndEvent

Event OnControlUp(string control, float HoldTime)
	If control == "Right Attack/Block"
		;Stop the hold timer for the staff's power attack
		AttackControl_HoldTime = 0.0
		AttackControl_IsHeld = false
	EndIf
EndEvent

Event OnObjectEquipped(Form akBaseObject, ObjectReference akReference)
	;debug.notification("OnObjectEquipped: " + akBaseObject.GetName())
	
	If NoEquipEvents
		return
	EndIf
	
	;Wait for any unequip event to complete first
	utility.waitmenumode(0.1)

	While ScriptRunning || DelayOnObjectEquippedEvent
		utility.waitmenumode(0.1)
	EndWhile
	
	If akBaseObject && akBaseObject as Weapon && akBaseObject as Weapon == PlayerRef.GetEquippedWeapon()
		ScriptRunning = true
		weapon akWeapon = akBaseObject as Weapon
		
		If (PlayerRef.GetActorBase().GetSex() == 1)
			;debug.notification("[CGO] Setting SHIELD and WEAPON scale for female.")
			netimmerse.SetNodeScale(PlayerRef as objectreference, "SHIELD", CombatGameplayOverhaulMCM.fFemaleWeaponsScale, false)
			netimmerse.SetNodeScale(PlayerRef as objectreference, "WEAPON", CombatGameplayOverhaulMCM.fFemaleWeaponsScale, false)
		EndIf
		
		;Reset Grip when a new weapon is equipped in the right hand
		PlayerRef.SetAnimationVariableBool("bUseAltGrip", false)
		
		If (akWeapon.GetWeaponType() >= 1 && akWeapon.GetWeaponType() <= 6) || akWeapon.GetWeaponType() == 8
			;Set up the weapon variables
			EquippedWeaponRight = akWeapon
			WeaponTypeRight = EquippedWeaponRight.GetWeaponType()
			WeaponSkill = EquippedWeaponRight.GetSkill()
				
			If WeaponTypeRight == 8
				EquippedWeaponRight.SetBaseDamage(13)
				EquippedWeaponRight.SetReach(1.3)
				EquippedWeaponRight.SetSpeed(1.2)
				
				StaffEnch = akWeapon.GetEnchantment()
				
				weapon Staff = EquippedWeaponRight
				int ListSize = StaffSpellFormList.GetSize()
				int count = 0
				;Search the form list for the equivalent cast-able spell to the enchantment on the staff
				While (count < ListSize) && (PlayerRef.GetEquippedWeapon() == Staff) && (StaffEnch.GetNthEffectMagicEffect(0) != (StaffSpellFormList.GetAt(count) as spell).GetNthEffectMagicEffect(0))
					count += 1
				EndWhile
				
				If PlayerRef.GetEquippedWeapon() != Staff
					StaffSpellEquivalent = none
					;debug.notification("Swapped weapon before equivalent spell was found")
				elseIf (count < ListSize)
					StaffSpellEquivalent = StaffSpellFormList.GetAt(count) as spell
					;debug.notification("Equivalent spell found. Cost = " + StaffSpellEquivalent.GetEffectiveMagickaCost(PlayerRef) as int)
				else
					StaffSpellEquivalent = none
					If PowerAttackCasting.GetValue()
						debug.notification("No power attack casting for this staff")
					EndIf
				endIf
			ElseIf (WeaponTypeRight == 5 || WeaponTypeRight == 6) && (EquippedWeaponRight.GetEquipType() != OneHandedSlot)
				;Backup for weapons that aren't yet in onehandedslot
				NoEquipEvents = true
				PlayerRef.UnEquipItem(EquippedWeaponRight as form, false, true)
				EquippedWeaponRight.SetEquipType(OneHandedSlot)
				;SlotChangedWeapons.AddForm(EquippedWeaponRight as form)
				PlayerRef.EquipItem(EquippedWeaponRight as form, false, true)
				utility.waitmenumode(0.25)
				NoEquipEvents = false
			EndIf
		EndIf
		ScriptRunning = false
	EndIf
EndEvent

Event OnObjectUnequipped(Form akBaseObject, ObjectReference akReference)
	;debug.notification("OnObjectUnequipped: " + akBaseObject.GetName())

	If NoEquipEvents
		return
	EndIf
	
	If akBaseObject && akBaseObject as Weapon
		If (akBaseObject as Weapon).GetWeaponType() == 8
			DelayOnObjectEquippedEvent = true
			
			UnregisterForControl("Right Attack/Block")
			UnregisterForAnimationEvent(PlayerRef, "preHitFrame")
			
			;Reset the staff to normal
			If (akBaseObject as Weapon).GetEnchantment() == none && StaffEnch != none
				form NewObject = PlayerRef.GetEquippedObject(1) ;There's something in the right hand
				;debug.notification("[CGO] Fixing staff enchantment")
				;Should equip the staff then re-equip the new weapon, if there is one
				NoEquipEvents = true
				PlayerRef.EquipItem(akBaseObject, false, true)
				utility.waitmenumode(0.25)
				(akBaseObject as Weapon).SetEnchantment(StaffEnch)
				utility.waitmenumode(0.25)
				If NewObject
					NoEquipEvents = false
					PlayerRef.EquipItem(NewObject, false, true)
				Else
					PlayerRef.UnEquipItem(akBaseObject, false, true)
				EndIf
				utility.waitmenumode(0.25)
				NoEquipEvents = false
			EndIf
			
			DelayOnObjectEquippedEvent = false
		EndIf
		
		;Return Skill to normal    EquippedWeaponRight == PlayerRef.GetEquippedWeapon()
		If (akBaseObject == EquippedWeaponRight as form) && ((akBaseObject as Weapon).GetSkill() != WeaponSkill)
			(akBaseObject as Weapon).SetSkill(WeaponSkill)
			;debug.notification("Skill changed for " + akBaseObject.GetName() + " to " + WeaponSkill)
		EndIf
	EndIf
EndEvent

Event OnMenuOpen(String MenuName)
	InMenu = true
EndEvent

Event OnMenuClose(String MenuName)
	utility.wait(0.7)
	InMenu = false
	
	If RefreshNPCScripts.GetValue()
		RefreshNPCScripts()
	EndIf
EndEvent

Event OnKeyDown(int KeyCode)
	If KeyCode == GripHotkey_ModifierHotkey.GetValue()
		GripHotkey_ModifierIsHeld = true
		return
	EndIf

	If Utility.IsInMenuMode() || InMenu	;Don't accept hotkeys if you're in a menu
		return
	EndIf
	
	If KeyCode == 76 ;Num5 is used for testing different variables
		;debug.notification("iState = " + (PlayerRef as objectReference).GetAnimationVariableInt("iState") + "   iSyncSprintState = " + (PlayerRef as objectReference).GetAnimationVariableInt("iSyncSprintState"))
		;debug.notification("fAttackTimeLeft = " + (PlayerRef as objectReference).GetAnimationVariableFloat("fAttackTimeLeft") + "\nfAttackTimeRight = " + (PlayerRef as objectReference).GetAnimationVariableFloat("fAttackTimeRight"))
		;debug.notification("Weapon Skill = " + PlayerRef.GetEquippedWeapon().GetSkill())
		;debug.notification("iState = " + (PlayerRef as objectReference).GetAnimationVariableInt("iState") + "   IsSneaking = " + (PlayerRef as objectReference).GetAnimationVariableInt("IsSneaking") + "    iIsInSneak = " + (PlayerRef as objectReference).GetAnimationVariableInt("iIsInSneak"))
		;debug.notification("fPowerAttackLocomotionBlend = " + (PlayerRef as objectReference).GetAnimationVariableFloat("fPowerAttackLocomotionBlend") + "\nSpeed = " + (PlayerRef as objectReference).GetAnimationVariableFloat("Speed"))
		;debug.notification("weaponSpeedMult = " + (PlayerRef as objectReference).GetAnimationVariableFloat("weaponSpeedMult") + "\nfWeaponSpeedMult = " + (PlayerRef as objectReference).GetAnimationVariableFloat("fWeaponSpeedMult"))
		;debug.notification("bIsRolling = " + (PlayerRef as objectReference).GetAnimationVariableBool("bIsRolling") + "\nbNoStagger = " + (PlayerRef as objectReference).GetAnimationVariableBool("bNoStagger"))
		;debug.notification("walkBackRate = " + (PlayerRef as objectReference).GetAnimationVariableInt("walkBackRate") + "\nwalkBackRate = " + (PlayerRef as objectReference).GetAnimationVariableFloat("walkBackRate"))
		debug.notification("iWantBlock = " + (PlayerRef as objectReference).GetAnimationVariableInt("iWantBlock"))
	EndIf
	
	If KeyCode == CombatGameplayOverhaulMCM.iBlockingHotkey
		debug.SendAnimationEvent(PlayerRef, "blockStart")
		PlayerRef.SetAnimationVariableBool("bForceWantBlock", true)
	EndIf
	
	If KeyCode == DodgeHotkey.GetValue() && DodgeInputType.GetValue() != 0	;Keycode is dodge and sneak controls is off
		debug.SendAnimationEvent(PlayerRef, "DodgeRoll")
	EndIf
	
	If Keycode == Combat360Hotkey.GetValue()
		PlayerRef.SetAnimationVariableBool("bUse360Combat", !(PlayerRef.GetAnimationVariableBool("bUse360Combat")))
	EndIf
	
	If KeyCode == GripHotkey.GetValue() && GripHotkey_DoubleTapEnabled.GetValue() == 1 && !GripHotkey_DoubleTapReady
		GripHotkey_DoubleTapReady = true
		RegisterForSingleUpdate(0.2)
		return
	EndIf
	
	If ScriptRunning ;Don't run the script if it's already running
		return
	EndIf

	;Only allow hotkey presses when weapon is drawn and viable for grip change
	If EquippedWeaponRight && EquippedWeaponRight == PlayerRef.GetEquippedWeapon() && PlayerRef.IsWeaponDrawn() ; && \
	   ;!(PlayerRef as objectReference).GetAnimationVariableBool("IsEquipping") && !(PlayerRef as objectReference).GetAnimationVariableBool("IsUnequipping")
	   
		ScriptRunning = true

		If (KeyCode == GripHotkey.GetValue() && GripHotkey_ModifierEnabled.GetValue() == 0) || (KeyCode == GripHotkey.GetValue() && GripHotkey_ModifierEnabled.GetValue() == 1 && GripHotkey_ModifierIsHeld)
			;Change Grip
			If PlayerRef.GetAnimationVariableBool("bUseAltGrip") == true
				;Switch grip to default in behaviors
				PlayerRef.SetAnimationVariableBool("bUseAltGrip", false)
				
				If WeaponTypeRight >= 1 && WeaponTypeRight <= 4
					;One-Handed Weapons
					If CombatGameplayOverhaulMCM.bGripNotifications
						debug.notification("1H")
					EndIf
				ElseIf WeaponTypeRight == 5 || WeaponTypeRight == 6
					;Tow-Handed Weapons
					If CombatGameplayOverhaulMCM.bGripNotifications
						debug.notification("2H")
					EndIf
				ElseIf WeaponTypeRight == 8
					;Staffs
					If CombatGameplayOverhaulMCM.bGripNotifications
						debug.notification("Staff")
					EndIf
					UnregisterForControl("Right Attack/Block")
					UnregisterForAnimationEvent(PlayerRef, "preHitFrame")
				EndIf
				
				;Return Skill to normal
				If (SkillsMatch.GetValue() == 1) || (EquippedWeaponRight.GetSkill() != WeaponSkill)
					EquippedWeaponRight.SetSkill(WeaponSkill)
				EndIf
				
				If !(PlayerRef as objectReference).GetAnimationVariableBool("IsAttacking")
					SwitchBackSound.Play(PlayerRef as objectreference)
				EndIf
			Else
				;Switch grip to alternate in behaviors
				PlayerRef.SetAnimationVariableBool("bUseAltGrip", true)
				
				If WeaponTypeRight >= 1 && WeaponTypeRight <= 4
					;One-Handed Weapons
					If CombatGameplayOverhaulMCM.bGripNotifications
						debug.notification("2H")
					EndIf
					If SkillsMatch.GetValue() == 1
						EquippedWeaponRight.SetSkill("TwoHanded")
					EndIf
				ElseIf WeaponTypeRight == 5 || WeaponTypeRight == 6
					;Tow-Handed Weapons
					If CombatGameplayOverhaulMCM.bGripNotifications
						debug.notification("1H")
					EndIf
					If SkillsMatch.GetValue() == 1
						EquippedWeaponRight.SetSkill("OneHanded")
					EndIf
				ElseIf WeaponTypeRight == 8
					;Staffs
					If CombatGameplayOverhaulMCM.bGripNotifications
						debug.notification("2H")
					EndIf
					If SkillsMatch.GetValue() == 1
						EquippedWeaponRight.SetSkill("TwoHanded")
					EndIf
					RegisterForControl("Right Attack/Block")
					RegisterForAnimationEvent(PlayerRef, "preHitFrame")
				EndIf
				
				If !(PlayerRef as objectReference).GetAnimationVariableBool("IsAttacking")
					SwitchToSound.Play(PlayerRef as objectreference)
				EndIf
			EndIf
		EndIf
		
		ScriptRunning = false
	EndIf
EndEvent

Event OnKeyUp(int KeyCode, float HoldTime)
	If Utility.IsInMenuMode() || InMenu	;Wait until exiting the menu to execute the release
		utility.wait(0.1)
	EndIf
	
	If KeyCode == CombatGameplayOverhaulMCM.iBlockingHotkey
		debug.SendAnimationEvent(PlayerRef, "blockStop")
		PlayerRef.SetAnimationVariableBool("bForceWantBlock", false)
	EndIf
	
	If KeyCode == GripHotkey_ModifierHotkey.GetValue() && GripHotkey_ModifierEnabled.GetValue() == 1
		GripHotkey_ModifierIsHeld = false
	EndIf
EndEvent

Event OnRaceSwitchComplete()
	;debug.notification("Changed race to " + PlayerRef.GetRace().GetName() + ", reapplying anim variables from CGO")
	ReapplyAnimVariables()
EndEvent

Function ReapplyAnimVariables()
	PlayerRef.SetAnimationVariableFloat("fWeaponSpeedChange", 0.01 * CombatGameplayOverhaulMCM.fSpeedChange)
	PlayerRef.SetAnimationVariableFloat("fAttackSpeedBoost", 0.01 * CombatGameplayOverhaulMCM.fSpeedBoost)
	PlayerRef.SetAnimationVariableFloat("fRandomNoiseMult", CombatGameplayOverhaulMCM.fCameraNoiseMult)
	PlayerRef.SetAnimationVariableFloat("fGreatswordAdjust", CombatGameplayOverhaulMCM.fGreatswordAdjust)
	PlayerRef.SetAnimationVariableFloat("fLeanMult_FirstPerson", CombatGameplayOverhaulMCM.fLeanMult_FP)
	PlayerRef.SetAnimationVariableFloat("fLeanMult_ThirdPerson", CombatGameplayOverhaulMCM.fLeanMult_TP)
	PlayerRef.SetAnimationVariableBool("bUnlockedPowerAttacks_FirstPerson", CombatGameplayOverhaulMCM.bUnlockedPowerAttacks_FP)
	PlayerRef.SetAnimationVariableBool("bUnlockedPowerAttacks_ThirdPerson", CombatGameplayOverhaulMCM.bUnlockedPowerAttacks_TP)
EndFunction

Function RefreshNPCScripts()
	;debug.trace("[CGO] Starting Script Refresh for NPCs")
	utility.wait(5)
	RefreshNPCScripts.SetValue(0)
	debug.trace("[CGO] Finished Script Refresh for NPCs")
EndFunction
