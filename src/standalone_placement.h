#pragma once

namespace GripSwitch::StandalonePlacement
{
	bool MoveSheathedWeaponNode(RE::Actor* a_player, RE::TESObjectWEAP* a_weap, bool a_toHip, bool a_isLeft = false);
	bool AttachHipWeaponToHand(RE::Actor* a_player, RE::TESObjectWEAP* a_weap, bool a_isLeft = false);
}
