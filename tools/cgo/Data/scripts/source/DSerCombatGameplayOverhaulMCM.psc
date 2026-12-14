Scriptname DSerCombatGameplayOverhaulMCM extends SKI_ConfigBase
;MCM Script for Combat Gameplay Overhaul

;Properties
DSerCombatGameplayOverhaul property CombatGameplayOverhaul auto

actor property PlayerRef auto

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
GlobalVariable Property OffHandUse2HGrip auto
GlobalVariable Property DodgeHasiFrames auto
GlobalVariable Property DodgeCostsStamina auto
GlobalVariable Property Combat360Hotkey auto
GlobalVariable Property SweepingHitboxes auto
GlobalVariable Property RefreshNPCScripts auto

Float Property fLeanMult_FP = 1.00 auto hidden
Float Property fLeanMult_TP = 1.00 auto hidden
Float Property fCameraNoiseMult = 1.00 auto hidden
Float Property fGreatswordAdjust = 0.00 auto hidden
Float Property fFemaleWeaponsScale = 1.15 auto hidden
Float Property fDamageChange = 20.0 auto hidden
Float Property fSpeedChange = 30.0 auto hidden
Float Property fSpeedBoost = 30.0 auto hidden

Int Property iBlockingHotkey = 0 auto hidden

bool Property bGripNotifications = true auto hidden
bool Property bNPCsChangeGrip = true auto hidden
bool Property bNPCsDodge = true auto hidden
bool Property bUnlockedPowerAttacks_FP = true auto hidden
bool Property bUnlockedPowerAttacks_TP = true auto hidden
bool Property bUnlockedPowerAttacks_NPC = false auto hidden


;Variables
string[] HotkeyInputMethods
string[] DodgeInputMethods
int HotkeyInputMethodIndex = 0
int DodgeInputMethodIndex = 0
int iGripHotkey = 0
int iGripHotkey_ModifierHotkey = 0
int iDodgeHotkey = 0
int iDodgeHotkey_ModifierHotkey = 0
int iCombat360Hotkey = 0
bool bSkillsMatch = true
bool bPowerAttackCasting = true
bool bDodgeHasiFrames = false
bool bDodgeCostsStamina = true
bool bSweepingHitboxes = true


Event OnConfigInit()
	;Initialize the input type arrays
	HotkeyInputMethods = new string[3]
	HotkeyInputMethods[0] = "Hotkey (Tap)"
	HotkeyInputMethods[1] = "Hotkey (Double-Tap)"
	HotkeyInputMethods[2] = "Hotkey + Modifier"
	DodgeInputMethods = new string[3]
	DodgeInputMethods[0] = "Sneak (Non-scripted)"
	DodgeInputMethods[1] = "Hotkey (Tap)"
	;DodgeInputMethods[2] = "Hotkey (Double-Tap)"
	;DodgeInputMethods[3] = "Hotkey + Modifier"
	;DodgeInputMethods[4] = "Double-Tap Direction"
EndEvent

Event OnPlayerLoadGame()
	self.OnConfigInit()
EndEvent

event OnPageReset(string page)
	SetTitleText("Combat Gameplay Overhaul")
	SetCursorFillMode(TOP_TO_BOTTOM)
	SetCursorPosition(0)
	if page == ""
		self.LoadCustomContent("CGO.dds", 0.0, 4.0)
		return
	elseIf page == "Settings"
		self.UnloadCustomContent()
		self.SetTitleText("Settings")

		AddHeaderOption(" Unlocked Grip")
		AddMenuOptionST("GRIP_HOTKEY_INPUT_TYPE_STATE", " Input Type", HotkeyInputMethods[HotkeyInputMethodIndex])
		If HotkeyInputMethodIndex == 2
			AddKeyMapOptionST("GRIP_MODIFIER_STATE", " Modifier", iGripHotkey_ModifierHotkey, OPTION_FLAG_WITH_UNMAP)
		EndIf
		AddKeyMapOptionST("GRIP_HOTKEY_STATE", " Hotkey", iGripHotkey, OPTION_FLAG_WITH_UNMAP)
		If HotkeyInputMethodIndex != 2
			AddEmptyOption()
		EndIf
		
		AddToggleOptionST("GRIP_MESSAGES_STATE", " Grip Notifications", bGripNotifications)
		AddToggleOptionST("SWEEPING_HITBOXES_STATE", " Sweeping 2H Hitboxes", bSweepingHitboxes)
		AddToggleOptionST("GRIP_CHANGING_NPCS_STATE", " NPCs Change Grip", bNPCsChangeGrip)
		AddToggleOptionST("SKILLS_MATCH_STATE", " Skill Matches Grip", bSkillsMatch)
		AddToggleOptionST("POWER_ATTACK_CASTING_STATE", " Power Attacks Cast Staffs", bPowerAttackCasting)
		AddSliderOptionST("DAMAGE_CHANGE_STATE", " Damage Change", fDamageChange, "{0}%")
		AddSliderOptionST("SPEED_CHANGE_STATE", " Speed Change", fSpeedChange, "{0}%")
		AddSliderOptionST("SPEED_BOOST_STATE", " Stationary Speed Boost", fSpeedBoost, "{0}%")
		AddSliderOptionST("GREATSWORD_ADJUST_STATE", " Adjust Height on Shoulder", fGreatswordAdjust, "{0}")
		AddEmptyOption()
		
		AddHeaderOption(" Dual Wield Blocking")
		AddKeyMapOptionST("BLOCKING_HOTKEY_STATE", " Hotkey", iBlockingHotkey, OPTION_FLAG_WITH_UNMAP)
		AddEmptyOption()
		
		AddHeaderOption(" Unlocked Movement")
		AddToggleOptionST("UNLOCKED_POWER_ATTACKS_FP_STATE", " Power Attacks (1st Person)", bUnlockedPowerAttacks_FP)
		AddToggleOptionST("UNLOCKED_POWER_ATTACKS_TP_STATE", " Power Attacks (3rd Person)", bUnlockedPowerAttacks_TP)
		AddToggleOptionST("UNLOCKED_POWER_ATTACKS_NPC_STATE", " Power Attacks (NPCs)", bUnlockedPowerAttacks_NPC)
		
		SetCursorPosition(1)
		AddHeaderOption(" Dodge Roll")
		AddMenuOptionST("DODGE_INPUT_TYPE_STATE", " Input Type", DodgeInputMethods[DodgeInputMethodIndex])
		If DodgeInputMethodIndex != 0
			If DodgeInputMethodIndex == 3
				AddKeyMapOptionST("DODGE_MODIFIER_STATE", " Modifier", iDodgeHotkey_ModifierHotkey, OPTION_FLAG_WITH_UNMAP)
			EndIf
			AddKeyMapOptionST("DODGE_HOTKEY_STATE", " Hotkey", iDodgeHotkey, OPTION_FLAG_WITH_UNMAP)
			If DodgeInputMethodIndex != 3
				AddEmptyOption()
			EndIf
		EndIf
		AddToggleOptionST("DODGE_IFRAMES_STATE", " Enable iFrames", bDodgeHasiFrames)
		AddToggleOptionST("DODGE_COSTS_STAMINA_STATE", " Dodge Costs Stamina", bDodgeCostsStamina)
		AddToggleOptionST("DODGE_NPC_STATE", " NPCs Dodge", bNPCsDodge)
		AddEmptyOption()
		
		AddHeaderOption(" Leaning")
		AddSliderOptionST("LEAN_MULT_FIRST_PERSON_STATE", " Lean Multiplier (1st Person)", fLeanMult_FP, "x{2}")
		AddSliderOptionST("LEAN_MULT_THIRD_PERSON_STATE", " Lean Multiplier (3rd Person)", fLeanMult_TP, "x{2}")
		AddEmptyOption()

		AddHeaderOption(" Camera Noise")
		AddSliderOptionST("CAMERA_NOISE_MULT_STATE", " Camera Noise Mult (1st Person)", fCameraNoiseMult, "x{2}")
		
		AddEmptyOption()
		AddHeaderOption(" 360 Combat")
		AddKeyMapOptionST("COMBAT_360_HOTKEY_STATE", " 360 Combat Hotkey", iCombat360Hotkey, OPTION_FLAG_WITH_UNMAP)
	endIf
	
	SetCursorPosition(0)
	
	;/ OPTIONS
	AddToggleOptionST("MY_TOGGLE", "Toggle option", toggleVal)
	AddTextOptionST("MY_TEXT", "Text option", textVal)
	AddSliderOptionST("MY_SLIDER", "Slider option", sliderVal)
	AddMenuOptionST("MY_MENU", "Menu option", menuEntries[menuIdx])
	AddColorOptionST("MY_COLOR", "Color option", colorVal)
	AddKeyMapOptionST("MY_KEYMAP", "Keymap option", keyCode)
	/;
endEvent

state GRIP_HOTKEY_INPUT_TYPE_STATE
	event OnMenuOpenST()
		SetMenuDialogStartIndex(HotkeyInputMethodIndex)
		SetMenuDialogDefaultIndex(0)
		SetMenuDialogOptions(HotkeyInputMethods)
	endEvent

	event OnMenuAcceptST(int index)
		HotkeyInputMethodIndex = index
		if HotkeyInputMethodIndex == 0
			GripHotkey_DoubleTapEnabled.SetValue(0)
			GripHotkey_ModifierEnabled.SetValue(0)
			CombatGameplayOverhaul.UnregisterForKey(iGripHotkey_ModifierHotkey)
		elseif HotkeyInputMethodIndex == 1
			GripHotkey_DoubleTapEnabled.SetValue(1)
			GripHotkey_ModifierEnabled.SetValue(0)
			CombatGameplayOverhaul.UnregisterForKey(iGripHotkey_ModifierHotkey)
		elseif HotkeyInputMethodIndex == 2
			GripHotkey_DoubleTapEnabled.SetValue(0)
			GripHotkey_ModifierEnabled.SetValue(1)
			CombatGameplayOverhaul.RegisterForKey(iGripHotkey_ModifierHotkey)
		endIf
		SetMenuOptionValueST(HotkeyInputMethods[HotkeyInputMethodIndex])
		ForcePageReset()
	endEvent

	event OnDefaultST()
		HotkeyInputMethodIndex = 0
		GripHotkey_DoubleTapEnabled.SetValue(0)
		GripHotkey_ModifierEnabled.SetValue(0)
		CombatGameplayOverhaul.UnregisterForKey(iGripHotkey_ModifierHotkey)
		SetMenuOptionValueST(HotkeyInputMethods[HotkeyInputMethodIndex])
		ForcePageReset()
	endEvent

	event OnHighlightST()
		SetInfoText("Set the input type for the grip change hotkey." \
		+ "\n'Hotkey (Tap)' is a regular hotkey." \
		+ "\n'Hotkey (Double_Tap)' triggers on double taps within 0.2s" \
		+ "\n'Hotkey + Modifier' makes the hotkey active only when a modifier key is pressed.")
	endEvent
endState

state GRIP_MODIFIER_STATE
	event OnKeyMapChangeST(int newKeyCode, string conflictControl, string conflictName)
		CombatGameplayOverhaul.UnregisterForKey(iGripHotkey_ModifierHotkey)
		iGripHotkey_ModifierHotkey = newKeyCode
		SetKeyMapOptionValueST(iGripHotkey_ModifierHotkey)
		CombatGameplayOverhaul.RegisterForKey(iGripHotkey_ModifierHotkey)
		GripHotkey_ModifierHotkey.SetValue(iGripHotkey_ModifierHotkey)
	endEvent
	
	event OnDefaultST()
		CombatGameplayOverhaul.UnregisterForKey(iGripHotkey_ModifierHotkey)
		iGripHotkey_ModifierHotkey = 0
		SetKeyMapOptionValueST(iGripHotkey_ModifierHotkey)
		GripHotkey_ModifierHotkey.SetValue(iGripHotkey_ModifierHotkey)
	endEvent

	event OnHighlightST()
		SetInfoText("Set the modifier key. Your hotkey will only function when this modifier key is pressed. Esc means it's not set up yet.")
	endEvent
endState

state GRIP_HOTKEY_STATE
	event OnKeyMapChangeST(int newKeyCode, string conflictControl, string conflictName)
		CombatGameplayOverhaul.UnregisterForKey(iGripHotkey)
		iGripHotkey = newKeyCode
		SetKeyMapOptionValueST(iGripHotkey)
		CombatGameplayOverhaul.RegisterForKey(iGripHotkey)
		GripHotkey.SetValue(iGripHotkey)
	endEvent
	
	event OnDefaultST()
		CombatGameplayOverhaul.UnregisterForKey(iGripHotkey)
		iGripHotkey = 0
		SetKeyMapOptionValueST(iGripHotkey)
		GripHotkey.SetValue(iGripHotkey)
	endEvent

	event OnHighlightST()
		SetInfoText("Set the hotkey used to switch between grips. Esc means it's not set up yet.")
	endEvent
endState

state GRIP_MESSAGES_STATE
	event OnSelectST()
		bGripNotifications = !bGripNotifications
		SetToggleOptionValueST(bGripNotifications)
	endEvent

	event OnDefaultST()
		bGripNotifications = true
		SetToggleOptionValueST(bGripNotifications)
	endEvent

	event OnHighlightST()
		SetInfoText("If enabled, grip notifications will pop up when you change grip (1H, 2H, Staff)" \
		+ "\nIf disabled, there are no grip notifications.")
	endEvent
endState

state SWEEPING_HITBOXES_STATE
	event OnSelectST()
		bSweepingHitboxes = !bSweepingHitboxes
		SetToggleOptionValueST(bSweepingHitboxes)
		SweepingHitboxes.SetValue(bSweepingHitboxes as int)
	endEvent

	event OnDefaultST()
		bSweepingHitboxes = true
		SetToggleOptionValueST(bSweepingHitboxes)
		SweepingHitboxes.SetValue(bSweepingHitboxes as int)
	endEvent

	event OnHighlightST()
		SetInfoText("If enabled, player attacks in 2H grip hit multiple enemies in a 180 degree arc." \
		+ "\nIf disabled, player attacks in 2H grip won't hit multiple enemies, and won't hit in a 180 degree arc. The vanilla arc is 35 degrees.")
	endEvent
endState

state GRIP_CHANGING_NPCS_STATE
	event OnSelectST()
		bNPCsChangeGrip = !bNPCsChangeGrip
		SetToggleOptionValueST(bNPCsChangeGrip)
	endEvent

	event OnDefaultST()
		bNPCsChangeGrip = true
		SetToggleOptionValueST(bNPCsChangeGrip)
	endEvent

	event OnHighlightST()
		SetInfoText("If enabled, NPCs can change grips with one-handed weapons, excluding daggers." \
		+ "\nIf disabled, NPCs cannot change grips." \
		+ "\nNPCs may need to re-enter combat for changes to take effect.")
	endEvent
endState

state DODGE_INPUT_TYPE_STATE
	event OnMenuOpenST()
		SetMenuDialogStartIndex(DodgeInputMethodIndex)
		SetMenuDialogDefaultIndex(0)
		SetMenuDialogOptions(DodgeInputMethods)
	endEvent

	event OnMenuAcceptST(int index)
		DodgeInputMethodIndex = index
		DodgeInputType.SetValue(DodgeInputMethodIndex)
		SetMenuOptionValueST(DodgeInputMethods[DodgeInputMethodIndex])
		ForcePageReset()
	endEvent

	event OnDefaultST()
		DodgeInputMethodIndex = 0
		DodgeInputType.SetValue(0)
		SetMenuOptionValueST(DodgeInputMethods[DodgeInputMethodIndex])
		ForcePageReset()
	endEvent

	event OnHighlightST()
		SetInfoText("Set the input type for the dodge roll." \
		+ "\n'Sneak' modifies the sneak controls. Dodge when moving, toggle sneaking when stationary. This option is non-scripted, not affected by script lag." \
		+ "\n'Hotkey' methods adds a scripted hotkey for dodge rolls. Subject to script lag.")
	endEvent
endState

state DODGE_HOTKEY_STATE
	event OnKeyMapChangeST(int newKeyCode, string conflictControl, string conflictName)
		CombatGameplayOverhaul.UnregisterForKey(iDodgeHotkey)
		iDodgeHotkey = newKeyCode
		SetKeyMapOptionValueST(iDodgeHotkey)
		CombatGameplayOverhaul.RegisterForKey(iDodgeHotkey)
		DodgeHotkey.SetValue(iDodgeHotkey)
	endEvent
	
	event OnDefaultST()
		CombatGameplayOverhaul.UnregisterForKey(iDodgeHotkey)
		iDodgeHotkey = 0
		SetKeyMapOptionValueST(iDodgeHotkey)
		DodgeHotkey.SetValue(iDodgeHotkey)
	endEvent

	event OnHighlightST()
		SetInfoText("Set the hotkey for dodging. Esc means it's not set up yet.")
	endEvent
endState

state DODGE_IFRAMES_STATE
	event OnSelectST()
		bDodgeHasiFrames = !bDodgeHasiFrames
		SetToggleOptionValueST(bDodgeHasiFrames)
		DodgeHasiFrames.SetValue(bDodgeHasiFrames as int)
	endEvent

	event OnDefaultST()
		bDodgeHasiFrames = false
		SetToggleOptionValueST(bDodgeHasiFrames)
		DodgeHasiFrames.SetValue(bDodgeHasiFrames as int)
	endEvent

	event OnHighlightST()
		SetInfoText("If enabled, dodge rolls for the player will have 13 frames of physical & spell damage invulnerability." \
		+ "\nIf disabled, dodge rolls have no i-frames.")
	endEvent
endState

state DODGE_COSTS_STAMINA_STATE
	event OnSelectST()
		bDodgeCostsStamina = !bDodgeCostsStamina
		SetToggleOptionValueST(bDodgeCostsStamina)
		DodgeCostsStamina.SetValue(bDodgeCostsStamina as int)
	endEvent

	event OnDefaultST()
		bDodgeCostsStamina = true
		SetToggleOptionValueST(bDodgeCostsStamina)
		DodgeCostsStamina.SetValue(bDodgeCostsStamina as int)
	endEvent

	event OnHighlightST()
		SetInfoText("If enabled, dodge rolls cost 10 stamina." \
		+ "\nIf disabled, dodge rolls have no stamina cost.")
	endEvent
endState

state DODGE_NPC_STATE
	event OnSelectST()
		bNPCsDodge = !bNPCsDodge
		SetToggleOptionValueST(bNPCsDodge)
	endEvent

	event OnDefaultST()
		bNPCsDodge = true
		SetToggleOptionValueST(bNPCsDodge)
	endEvent

	event OnHighlightST()
		SetInfoText("If enabled, NPCs can dodge attacks from their combat target." \
		+ "\nIf disabled, NPCs will not dodge due to CGO, they may use dodges from other mods." \
		+ "\nNPCs may need to re-enter combat for changes to take effect.")
	endEvent
endState

state SKILLS_MATCH_STATE
	event OnSelectST()
		bSkillsMatch = !bSkillsMatch
		SetToggleOptionValueST(bSkillsMatch)
		SkillsMatch.SetValue(bSkillsMatch as int)
	endEvent

	event OnDefaultST()
		bSkillsMatch = true
		SetToggleOptionValueST(bSkillsMatch)
		SkillsMatch.SetValue(bSkillsMatch as int)
	endEvent

	event OnHighlightST()
		SetInfoText("Each weapon has an associated skill that's used to calculate how much damage your weapon will do, and determine where xp goes on a successful attack." \ 
		+ "\nIf enabled, the skill associated with your weapon switches when you change grip." \
		+ "\nIf disabled, the skill of your weapon will not switch when changing grip." \
		+ "\nFor staffs, the default skill is the magic school (Destruction, Restoration, etc.)")
	endEvent
endState

state POWER_ATTACK_CASTING_STATE
	event OnSelectST()
		bPowerAttackCasting = !bPowerAttackCasting
		SetToggleOptionValueST(bPowerAttackCasting)
		PowerAttackCasting.SetValue(bPowerAttackCasting as int)
	endEvent

	event OnDefaultST()
		bPowerAttackCasting = true
		SetToggleOptionValueST(bPowerAttackCasting)
		PowerAttackCasting.SetValue(bPowerAttackCasting as int)
	endEvent

	event OnHighlightST()
		SetInfoText("If enabled, staffs will cast their spell when power attacking. This works for any staff with spell effects from the base game or dlcs." \
		+ "\nIf disabled, staffs won't cast their spell when power attacking.")
	endEvent
endState

state DAMAGE_CHANGE_STATE
	event OnSliderOpenST()
		SetSliderDialogStartValue(fDamageChange)
		SetSliderDialogDefaultValue(20)
		SetSliderDialogRange(-50.0, 50.0)
		SetSliderDialogInterval(10.0)
	endEvent

	event OnSliderAcceptST(float value)
		fDamageChange = value
		SetSliderOptionValueST(fDamageChange)
		DamageChange.SetValue(0.01*fDamageChange)
		CombatGameplayOverhaul.DamageChangeMaintenance()
		ForcePageReset()
	endEvent

	event OnDefaultST()
		fDamageChange = 20.0
		SetSliderOptionValueST(fDamageChange)
		DamageChange.SetValue(0.01*fDamageChange)
		CombatGameplayOverhaul.DamageChangeMaintenance()
		ForcePageReset()
	endEvent

	event OnHighlightST()
		if(fDamageChange >= 0.0000)
			SetInfoText("Your one-handed weapons do " + (fDamageChange as int) + "% more damage while in two hands.\nYour two-handed weapons do " + (fDamageChange as int) + "% less damage while in one hand.")
		elseIf(fDamageChange < 0.0000)
			SetInfoText("Your one-handed weapons do " + (-1*(fDamageChange as int)) + "% less damage while in two hands.\nYour two-handed weapons do " + (-1*(fDamageChange as int)) + "% more damage while in one hand.")
		endIf
	endEvent
endState

state SPEED_CHANGE_STATE
	event OnSliderOpenST()
		SetSliderDialogStartValue(fSpeedChange)
		SetSliderDialogDefaultValue(30)
		SetSliderDialogRange(-50.0, 50.0)
		SetSliderDialogInterval(10.0)
	endEvent

	event OnSliderAcceptST(float value)
		fSpeedChange = value
		SetSliderOptionValueST(fSpeedChange)
		PlayerRef.SetAnimationVariableFloat("fWeaponSpeedChange", 0.01 * fSpeedChange)
		RefreshNPCScripts.SetValue(1)
		ForcePageReset()
	endEvent

	event OnDefaultST()
		fSpeedChange = 30.0
		SetSliderOptionValueST(fSpeedChange)
		PlayerRef.SetAnimationVariableFloat("fWeaponSpeedChange", 0.01 * fSpeedChange)
		RefreshNPCScripts.SetValue(1)
		ForcePageReset()
	endEvent

	event OnHighlightST()
		If(fSpeedChange >= 0.0000)
			SetInfoText("Your one-handed weapons swing " + (fSpeedChange as int) + "% faster while in two hands.\nYour two-handed weapons swing " + (fSpeedChange as int) + "% slower while in one hand.")
		ElseIf(fSpeedChange < 0.0000)
			SetInfoText("Your one-handed weapons swing " + (-1*(fSpeedChange as int)) + "% slower while in two hands.\nYour two-handed weapons swing " + (-1*(fSpeedChange as int)) + "% faster while in one hand.")
		EndIf
	endEvent
endState

state SPEED_BOOST_STATE
	event OnSliderOpenST()
		SetSliderDialogStartValue(fSpeedBoost)
		SetSliderDialogDefaultValue(30)
		SetSliderDialogRange(0.0, 50.0)
		SetSliderDialogInterval(10.0)
	endEvent

	event OnSliderAcceptST(float value)
		fSpeedBoost = value
		SetSliderOptionValueST(fSpeedBoost)
		PlayerRef.SetAnimationVariableFloat("fAttackSpeedBoost", 0.01 * fSpeedBoost)
		RefreshNPCScripts.SetValue(1)
		ForcePageReset()
	endEvent

	event OnDefaultST()
		fSpeedBoost = 30.0
		SetSliderOptionValueST(fSpeedBoost)
		PlayerRef.SetAnimationVariableFloat("fAttackSpeedBoost", 0.01 * fSpeedBoost)
		RefreshNPCScripts.SetValue(1)
		ForcePageReset()
	endEvent

	event OnHighlightST()
		SetInfoText("Weapons swing " + (fSpeedBoost as int) + "% faster while you aren't moving. This is calculated as a flat increase, it doesn't stack with other attack boosts.")
	endEvent
endState

state GREATSWORD_ADJUST_STATE
	event OnSliderOpenST()
		SetSliderDialogStartValue(fGreatswordAdjust)
		SetSliderDialogDefaultValue(0)
		SetSliderDialogRange(-10, 20)
		SetSliderDialogInterval(1)
	endEvent

	event OnSliderAcceptST(float value)
		fGreatswordAdjust = value
		SetSliderOptionValueST(fGreatswordAdjust, "{0}")
		PlayerRef.SetAnimationVariableFloat("fGreatswordAdjust", fGreatswordAdjust)
	endEvent

	event OnDefaultST()
		fGreatswordAdjust = 0
		SetSliderOptionValueST(fGreatswordAdjust, "{0}")
		PlayerRef.SetAnimationVariableFloat("fGreatswordAdjust", fGreatswordAdjust)
	endEvent

	event OnHighlightST()
		SetInfoText("Adjusts the height of your weapon on the shoulder in 2H grip. Used to fix clipping or floating. + is Higher, - is Lower.")
	endEvent
endState

state BLOCKING_HOTKEY_STATE
	event OnKeyMapChangeST(int newKeyCode, string conflictControl, string conflictName)
		CombatGameplayOverhaul.UnregisterForKey(iBlockingHotkey)
		iBlockingHotkey = newKeyCode
		SetKeyMapOptionValueST(iBlockingHotkey)
		CombatGameplayOverhaul.RegisterForKey(iBlockingHotkey)
	endEvent
	
	event OnDefaultST()
		CombatGameplayOverhaul.UnregisterForKey(iBlockingHotkey)
		iBlockingHotkey = 0
		SetKeyMapOptionValueST(iBlockingHotkey)
	endEvent

	event OnHighlightST()
		SetInfoText("Set the hotkey used to perform dual wield blocking. Esc means it's not set up yet.")
	endEvent
endState

state UNLOCKED_POWER_ATTACKS_FP_STATE
	event OnSelectST()
		bUnlockedPowerAttacks_FP = !bUnlockedPowerAttacks_FP
		SetToggleOptionValueST(bUnlockedPowerAttacks_FP)
		PlayerRef.SetAnimationVariableBool("bUnlockedPowerAttacks_FirstPerson", bUnlockedPowerAttacks_FP)
	endEvent

	event OnDefaultST()
		bUnlockedPowerAttacks_FP = true
		SetToggleOptionValueST(bUnlockedPowerAttacks_FP)
		PlayerRef.SetAnimationVariableBool("bUnlockedPowerAttacks_FirstPerson", bUnlockedPowerAttacks_FP)
	endEvent

	event OnHighlightST()
		SetInfoText("If enabled, movement is unlocked, you can move freely while performing power attacks in first person." \
		+ "\nIf disabled, movement is locked, you'll move in the direction of your power attacks in first person.")
	endEvent
endState

state UNLOCKED_POWER_ATTACKS_TP_STATE
	event OnSelectST()
		bUnlockedPowerAttacks_TP = !bUnlockedPowerAttacks_TP
		SetToggleOptionValueST(bUnlockedPowerAttacks_TP)
		PlayerRef.SetAnimationVariableBool("bUnlockedPowerAttacks_ThirdPerson", bUnlockedPowerAttacks_TP)
	endEvent

	event OnDefaultST()
		bUnlockedPowerAttacks_TP = true
		SetToggleOptionValueST(bUnlockedPowerAttacks_TP)
		PlayerRef.SetAnimationVariableBool("bUnlockedPowerAttacks_ThirdPerson", bUnlockedPowerAttacks_TP)
	endEvent

	event OnHighlightST()
		SetInfoText("If enabled, movement is unlocked, you can move freely while performing power attacks in third person." \
		+ "\nIf disabled, movement is locked, you'll move in the direction of your power attacks in third person.")
	endEvent
endState

state UNLOCKED_POWER_ATTACKS_NPC_STATE
	event OnSelectST()
		bUnlockedPowerAttacks_NPC = !bUnlockedPowerAttacks_NPC
		SetToggleOptionValueST(bUnlockedPowerAttacks_NPC)
		RefreshNPCScripts.SetValue(1)
	endEvent

	event OnDefaultST()
		bUnlockedPowerAttacks_NPC = true
		SetToggleOptionValueST(bUnlockedPowerAttacks_NPC)
		RefreshNPCScripts.SetValue(1)
	endEvent

	event OnHighlightST()
		SetInfoText("If enabled, movement is unlocked, NPCs move freely while performing power attacks." \
		+ "\nIf disabled, movement is locked, NPCs move in the direction of their power attacks.")
	endEvent
endState

state LEAN_MULT_FIRST_PERSON_STATE
	event OnSliderOpenST()
		SetSliderDialogStartValue(fLeanMult_FP)
		SetSliderDialogDefaultValue(1.00)
		SetSliderDialogRange(0.00, 2.00)
		SetSliderDialogInterval(0.25)
	endEvent

	event OnSliderAcceptST(float value)
		fLeanMult_FP = value
		SetSliderOptionValueST(fLeanMult_FP, "x{2}")
		PlayerRef.SetAnimationVariableFloat("fLeanMult_FirstPerson", fLeanMult_FP)
	endEvent

	event OnDefaultST()
		fLeanMult_FP = 1.00
		SetSliderOptionValueST(fLeanMult_FP, "x{2}")
		PlayerRef.SetAnimationVariableFloat("fLeanMult_FirstPerson", fLeanMult_FP)
	endEvent

	event OnHighlightST()
		SetInfoText("How much the character will lean due to acceleration and turning while in first person perspective.")
	endEvent
endState

state LEAN_MULT_THIRD_PERSON_STATE
	event OnSliderOpenST()
		SetSliderDialogStartValue(fLeanMult_TP)
		SetSliderDialogDefaultValue(1.00)
		SetSliderDialogRange(0.00, 2.00)
		SetSliderDialogInterval(0.25)
	endEvent

	event OnSliderAcceptST(float value)
		fLeanMult_TP = value
		SetSliderOptionValueST(fLeanMult_TP, "x{2}")
		PlayerRef.SetAnimationVariableFloat("fLeanMult_ThirdPerson", fLeanMult_TP)
		RefreshNPCScripts.SetValue(1)
	endEvent

	event OnDefaultST()
		fLeanMult_TP = 1.00
		SetSliderOptionValueST(fLeanMult_TP, "x{2}")
		PlayerRef.SetAnimationVariableFloat("fLeanMult_ThirdPerson", fLeanMult_TP)
		RefreshNPCScripts.SetValue(1)
	endEvent

	event OnHighlightST()
		SetInfoText("How much the character and NPCs will lean due to acceleration and turning while in third person perspective.")
	endEvent
endState

state CAMERA_NOISE_MULT_STATE
	event OnSliderOpenST()
		SetSliderDialogStartValue(fCameraNoiseMult)
		SetSliderDialogDefaultValue(1.00)
		SetSliderDialogRange(0.00, 2.00)
		SetSliderDialogInterval(0.25)
	endEvent

	event OnSliderAcceptST(float value)
		fCameraNoiseMult = value
		SetSliderOptionValueST(fCameraNoiseMult, "x{2}")
		PlayerRef.SetAnimationVariableFloat("fRandomNoiseMult", fCameraNoiseMult)
	endEvent

	event OnDefaultST()
		fCameraNoiseMult = 1.00
		SetSliderOptionValueST(fCameraNoiseMult, "x{2}")
		PlayerRef.SetAnimationVariableFloat("fRandomNoiseMult", fCameraNoiseMult)
	endEvent

	event OnHighlightST()
		SetInfoText("Controls the idle movement of the camera in first person.")
	endEvent
endState

state COMBAT_360_HOTKEY_STATE
	event OnKeyMapChangeST(int newKeyCode, string conflictControl, string conflictName)
		CombatGameplayOverhaul.UnregisterForKey(iCombat360Hotkey)
		iCombat360Hotkey = newKeyCode
		SetKeyMapOptionValueST(iCombat360Hotkey)
		CombatGameplayOverhaul.RegisterForKey(iCombat360Hotkey)
		Combat360Hotkey.SetValue(iCombat360Hotkey)
	endEvent
	
	event OnDefaultST()
		CombatGameplayOverhaul.UnregisterForKey(iCombat360Hotkey)
		iCombat360Hotkey = 0
		SetKeyMapOptionValueST(iCombat360Hotkey)
		Combat360Hotkey.SetValue(iCombat360Hotkey)
	endEvent

	event OnHighlightST()
		SetInfoText("Set the hotkey used to switch between default and 360 combat. This feature is incomplete, only working for basic attacks with vanilla races. Esc means it's not set up yet.")
	endEvent
endState

;/
THIS STATE IS UNNECESSARY, 2H WEAPONS CHANGE BACK TO LR SLOT AUTOMATICALLY ON EACH GAME LOAD

state FIX_WEAPONS_STATE
	event OnSelectST()
		SetTextOptionValueST("RUNNING")
		int numForms = SlotChangedWeapons.GetSize()
		int count = 0
		equipslot TwoHandedSlot = Game.GetForm(0x00013F45) As EquipSlot
		While count < numForms
			(SlotChangedWeapons.GetAt(count) as weapon).SetEquipType(TwoHandedSlot)
			debug.trace("[CGO] Reset " + (SlotChangedWeapons.GetAt(count) as weapon).GetName() + " to two-handed slot")
			count += 1
		EndWhile
		SlotChangedWeapons.Revert()
		
		int i = PlayerRef.GetNumItems() - 1
		While i >= 0
			form Item = PlayerRef.GetNthForm(i)
			If Item as weapon && ((Item as weapon).GetEquipType() != TwoHandedSlot) && ((Item as weapon).GetWeaponType() == 5 || (Item as weapon).GetWeaponType() == 6)
				(Item as weapon).SetEquipType(TwoHandedSlot)
				debug.trace("[CGO] Reset " + (Item as Weapon).GetName() + " to two-handed slot")
			EndIf
			i -= 1
		EndWhile
		SetTextOptionValueST("DONE")
	endEvent

	event OnHighlightST()
		SetInfoText("Run this before uninstalling CGO. Resets two-handed weapons back to using the LR slot. Affects any previously changed weapons and any changed weapons in the player's inventory.")
	endEvent
endState
/;
