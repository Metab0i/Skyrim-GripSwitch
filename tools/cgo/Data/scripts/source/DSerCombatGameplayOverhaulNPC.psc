Scriptname DSerCombatGameplayOverhaulNPC extends activemagiceffect  
;NPC script for Combat Gameplay Overhaul. Only runs on NPCs with character type behavior files, not animals, skeletons etc.

;Properties
DSerCombatGameplayOverhaulMCM property CombatGameplayOverhaulMCM auto

GlobalVariable Property DamageChange auto

sound property SwitchToSound auto
sound property SwitchBackSound auto

perk property DodgeRoll_iFrames auto
spell property DamageChange_Spell auto

actor NPCRef
string NPCName

;Equipslots
equipslot OneHandedSlot
equipslot TwoHandedSlot

bool bValidWeapon = false
bool bEquipEvents = true
float fMinUpdate = 5.0
float fMaxUpdate = 10.0

form FixedItem



Event OnEffectStart(Actor akTarget, Actor akCaster)
	;Fill the character reference
	NPCRef = akTarget
	
	utility.wait(1)
	
	if NPCRef.GetActorBase().GetName()
		NPCName = NPCRef.GetActorBase().GetName()
	else
		NPCName = (NPCRef as objectReference).GetBaseObject()
	endIf
	
	;debug.trace("[CGO] " + NPCName + " is a CGO NPC")
	
	;Fill the slot variables
	OneHandedSlot = Game.GetForm(0x00013F42) As EquipSlot
	TwoHandedSlot = Game.GetForm(0x00013F45) As EquipSlot
	
	If NPCRef.GetActorBase().GetSex() == 1
		;debug.trace("[CGO] Setting SHIELD and WEAPON scale for female.")
		netimmerse.SetNodeScale(NPCRef as objectreference, "SHIELD", CombatGameplayOverhaulMCM.fFemaleWeaponsScale, false)
		netimmerse.SetNodeScale(NPCRef as objectreference, "WEAPON", CombatGameplayOverhaulMCM.fFemaleWeaponsScale, false)
	EndIf
	
	SearchFor2HW()
	
	If !NPCRef.HasPerk(DodgeRoll_iFrames)
		NPCRef.AddPerk(DodgeRoll_iFrames)
	EndIf
	
	DamageChangeMaintenance()
	
	NPCRef.SetAnimationVariableFloat("fWeaponSpeedChange", 0.01 * CombatGameplayOverhaulMCM.fSpeedChange)
	NPCRef.SetAnimationVariableFloat("fAttackSpeedBoost", 0.01 * CombatGameplayOverhaulMCM.fSpeedBoost)
	NPCRef.SetAnimationVariableFloat("fLeanMult_ThirdPerson", CombatGameplayOverhaulMCM.fLeanMult_TP)
	NPCRef.SetAnimationVariableBool("bUnlockedPowerAttacks_NPC", CombatGameplayOverhaulMCM.bUnlockedPowerAttacks_NPC)
	
	If (NPCRef.GetCombatState() == 1 || NPCRef.IsWeaponDrawn()) && (CombatGameplayOverhaulMCM.bNPCsChangeGrip || CombatGameplayOverhaulMCM.bNPCsDodge)
		RegisterForSingleUpdate(Utility.RandomInt(1,10))
	EndIf
endEvent

Event OnEffectFinish(Actor akTarget, Actor akCaster)
	debug.trace("[CGO] NPC spell dispelled on " + NPCName)
EndEvent

Function SearchFor2HW()
	int i = NPCRef.GetNumItems() - 1
	
	While i >= 0
		form Item = NPCRef.GetNthForm(i)
		If Item as weapon && ((Item as weapon).GetEquipType() == TwoHandedSlot) && (((Item as weapon).GetWeaponType() == 5) || ((Item as weapon).GetWeaponType() == 6))
			;debug.trace("[CGO] Found " + (Item as Weapon).GetName() + " with two-handed slot on " + NPCName)
		ElseIf Item as weapon && ((Item as weapon).GetEquipType() == OneHandedSlot) && (((Item as weapon).GetWeaponType() == 5) || ((Item as weapon).GetWeaponType() == 6))
			;debug.trace("[CGO] Found " + (Item as Weapon).GetName() + " with one-handed slot on " + NPCName)
			(Item as weapon).SetEquipType(TwoHandedSlot)
			;utility.waitmenumode(2)
			If NPCRef.GetEquippedObject(1) == Item
				FixedItem = Item
				int ItemCount = NPCRef.GetItemCount(Item)
				NPCRef.RemoveItem(Item, ItemCount)
				utility.waitmenumode(0.25)
				NPCRef.AddItem(Item, ItemCount)
				NPCRef.EquipItem(Item)
				debug.trace("[CGO] Re-equipped " + (Item as Weapon).GetName() + " on " + NPCName + " after fixing slot")
			EndIf
		EndIf
		i -= 1
	EndWhile
EndFunction

Function DamageChangeMaintenance()
	If DamageChange_Spell && DamageChange
		DamageChange_Spell.SetNthEffectMagnitude(0, DamageChange.GetValue())
		DamageChange_Spell.SetNthEffectMagnitude(1, DamageChange.GetValue())
		DamageChange_Spell.SetNthEffectMagnitude(2, DamageChange.GetValue())
		NPCRef.RemoveSpell(DamageChange_Spell)
		utility.waitmenumode(0.25)
		NPCRef.AddSpell(DamageChange_Spell, false)
		;debug.trace("[CGO] Damage Change Successful on " + NPCName)
	EndIf
EndFunction


Event OnObjectEquipped(Form akBaseObject, ObjectReference akReference)
	;/
	If akBaseObject == FixedItem
		debug.trace("[CGO] " + NPCName + "equipped a fixed weapon")
	EndIf
	/;
	
	If akBaseObject as weapon && ((akBaseObject as weapon).GetEquipType() == OneHandedSlot) && (((akBaseObject as weapon).GetWeaponType() == 5) || ((akBaseObject as weapon).GetWeaponType() == 6))
		debug.trace("[CGO] Detected an unfixed 2H weapon equip on " + NPCName)
		SearchFor2HW()
	EndIf
	;/
	If akBaseObject as weapon && ((akBaseObject as weapon).GetEquipType() == TwoHandedSlot) && (((akBaseObject as weapon).GetWeaponType() == 5) || ((akBaseObject as weapon).GetWeaponType() == 6))
		debug.trace("[CGO] Equipped " + (akBaseObject as Weapon).GetName() + " with two-handed slot on " + NPCName)
	ElseIf akBaseObject as weapon && ((akBaseObject as weapon).GetEquipType() == OneHandedSlot) && (((akBaseObject as weapon).GetWeaponType() == 5) || ((akBaseObject as weapon).GetWeaponType() == 6))
		debug.trace("[CGO] Equipped " + (akBaseObject as Weapon).GetName() + " with one-handed slot on " + NPCName)
		(akBaseObject as weapon).SetEquipType(TwoHandedSlot)
		If NPCRef.GetEquippedObject(1) == akBaseObject
			NPCRef.UnequipItem(akBaseObject as weapon, true, true)
			utility.waitmenumode(0.25)
			NPCRef.EquipItem(akBaseObject as weapon, false, true)
			debug.trace("[CGO] Re-equipped " + (akBaseObject as Weapon).GetName() + " on " + NPCName)
		EndIf
	EndIf
	/;
EndEvent


Event OnCombatStateChanged(Actor akTarget, Int aeCombatState)
	If CombatGameplayOverhaulMCM.bNPCsChangeGrip || CombatGameplayOverhaulMCM.bNPCsDodge
		If aeCombatState == 1
			;SearchFor2HW()
			fMinUpdate = 2
			fMaxUpdate = 8
			NPCRef.RegisterForSingleUpdate(Utility.RandomFloat(fMinUpdate,fMaxUpdate))
		Else
			fMinUpdate = 5
			fMinUpdate = 10
			NPCRef.RegisterForSingleUpdate(Utility.RandomFloat(fMinUpdate,fMaxUpdate))
		EndIf
	EndIf
EndEvent

Event OnUpdate()

	;Grip Changing
	;Change grip if it's enabled (or if disabled and it has been changed), and they have weapons drawn
	If CombatGameplayOverhaulMCM.bNPCsChangeGrip && NPCRef.IsWeaponDrawn()
		If (NPCRef.GetEquippedObject(1) as weapon) && (NPCRef.GetEquippedObject(1) as weapon).GetWeaponType() >= 1 && (NPCRef.GetEquippedObject(1) as weapon).GetWeaponType() <= 4 && (NPCRef.GetEquippedObject(1) as weapon).GetWeaponType() != 2
			bValidWeapon = true
		Else
			bValidWeapon = false
		EndIf
		
		;Check whether the NPC is in combat
		If NPCRef.IsInCombat() && Utility.RandomInt() >= (98 - 10*((NPCRef as objectReference).GetAnimationVariableBool("IsAttacking") as int))
			ChangeGrip()
			;debug.trace(NPCName + " changed grip while in combat")
		ElseIf Utility.RandomInt() >= 98
			ChangeGrip()
			;debug.trace(NPCName + " changed grip while out of combat")
		EndIf
	ElseIf !CombatGameplayOverhaulMCM.bNPCsChangeGrip && NPCRef.GetAnimationVariableBool("bUseAltGrip")
		ChangeGrip()
	EndIf
	
	;Dodging
	;Dodge if it's enabled, and the NPC is in combat with a target that's close by and attacking
	If CombatGameplayOverhaulMCM.bNPCsDodge && NPCRef.GetCombatState() == 1 && (NPCRef.GetCombatTarget() as objectReference) &&(NPCRef.GetCombatTarget() as objectreference).GetAnimationVariableBool("IsAttacking") && \
	(NPCRef as objectreference).GetDistance(NPCRef.GetCombatTarget() as objectreference) > 0 && (NPCRef as objectreference).GetDistance(NPCRef.GetCombatTarget() as objectreference) < 300 && \ 
	Utility.RandomInt() >= 80
		debug.SendAnimationEvent(NPCRef, "DodgeRoll")
		;debug.trace(NPCName + " dodged an attack from " + NPCRef.GetCombatTarget().GetBaseObject().GetName())
	EndIf
	
	If CombatGameplayOverhaulMCM.bNPCsChangeGrip || CombatGameplayOverhaulMCM.bNPCsDodge
		RegisterForSingleUpdate(Utility.RandomFloat(fMinUpdate,fMaxUpdate))
	EndIf
EndEvent

Function ChangeGrip()
	;Change Grip
	If NPCRef.GetAnimationVariableBool("bUseAltGrip") == true
		;Switch grip to default
		NPCRef.SetAnimationVariableBool("bUseAltGrip", false)
	ElseIf bValidWeapon
		;Switch grip to alternate
		NPCRef.SetAnimationVariableBool("bUseAltGrip", true)
	EndIf
EndFunction
