Scriptname DSerCombatGameplayOverhaulNPCApply extends activemagiceffect  

spell property CGONPC auto

Event OnEffectStart(Actor akTarget, Actor akCaster)
	akTarget.AddSpell(CGONPC, true)
EndEvent
