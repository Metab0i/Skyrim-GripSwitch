Scriptname DSerCombatGameplayOverhaulNPCRemove extends activemagiceffect  

spell property CGONPC auto

Event OnEffectStart(Actor akTarget, Actor akCaster)
	;/string NPCName
	actor NPCRef = akTarget
	
	if NPCRef.GetActorBase().GetName()
		NPCName = NPCRef.GetActorBase().GetName()
	else
		NPCName = (NPCRef as objectReference).GetBaseObject()
	endIf
	
	debug.trace("[CGO] CGO NPC Spell removed from " + NPCName)
	/;
	akTarget.RemoveSpell(CGONPC)
EndEvent
