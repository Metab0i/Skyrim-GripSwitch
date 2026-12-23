#include "PCH.h"
#include "diagnostics.h"
#include "standalone_placement.h"

namespace GripSwitch::StandalonePlacement
{
	namespace
	{
		const char* HipSheathNodeName(RE::TESObjectWEAP* a_weap)
		{
			if (!a_weap || a_weap->IsTwoHandedSword()) return "WeaponSword";
			if (a_weap->HasKeywordString("WeapTypeWarhammer")) return "WeaponMace";
			return "WeaponAxe";
		}

		const char* LeftHipSheathNodeName(RE::TESObjectWEAP* a_weap)
		{
			if (!a_weap || a_weap->IsTwoHandedSword()) return "WeaponSwordLeft";
			if (a_weap->HasKeywordString("WeapTypeWarhammer")) return "WeaponMaceLeft";
			return "WeaponAxeLeft";
		}

		RE::NiAVObject* FindEquippedWeaponPart(RE::Actor* a_player, RE::TESObjectWEAP* a_weap, bool a_isLeft)
		{
			if (!a_player || !a_weap) return nullptr;
			auto* biped = a_player->GetBiped(false).get();
			if (!biped) return nullptr;
			if (a_isLeft) {
				auto& obj = biped->objects[RE::BIPED_OBJECT::kShield];
				if (obj.item == a_weap && obj.partClone) {
					return obj.partClone.get();
				}
				return nullptr;
			}
			for (const auto slot : { RE::BIPED_OBJECT::kTwoHandMelee, RE::BIPED_OBJECT::kOneHandSword,
									 RE::BIPED_OBJECT::kOneHandAxe, RE::BIPED_OBJECT::kOneHandMace }) {
				auto& obj = biped->objects[slot];
				if (obj.item == a_weap && obj.partClone) {
					return obj.partClone.get();
				}
			}
			return nullptr;
		}
	}

	bool MoveSheathedWeaponNode(RE::Actor* a_player, RE::TESObjectWEAP* a_weap, bool a_toHip, bool a_isLeft)
	{
		if (!a_player || !a_weap || a_weap->IsBound()) return false;
		auto* root3D = a_player->Get3D(false);
		if (!root3D) return false;

		auto* part = FindEquippedWeaponPart(a_player, a_weap, a_isLeft);
		if (!part || !part->parent) return false;
		const char* handNodeName = a_isLeft ? "SHIELD" : "WEAPON";
		if (part->parent->name == handNodeName) return false;

		const char* targetName = nullptr;
		if (a_isLeft) {
			if (a_toHip) {
				targetName = LeftHipSheathNodeName(a_weap);
			} else {
				targetName = a_weap->IsTwoHandedSword() ? "WeaponBackLeft" : "WeaponBackAxeMaceLeft";
				if (!root3D->GetObjectByName(targetName)) {
					targetName = "WeaponBackLeft";
				}
			}
		} else {
			targetName = a_toHip ? HipSheathNodeName(a_weap) : "WeaponBack";
		}
		if (part->parent->name == targetName) return true;

		auto* targetObj = root3D->GetObjectByName(targetName);
		auto* targetNode = targetObj ? targetObj->AsNode() : nullptr;
		if (!targetNode) return false;

		RE::NiPointer<RE::NiAVObject> held{ part };
		if (auto* oldParent = part->parent) {
			oldParent->DetachChild(part);
		}
		targetNode->AttachChild(part, true);
		RE::NiUpdateData updateData{};
		targetNode->Update(updateData);
		Diag::Trace("moved sheathed {} {:08X} '{}' to {}",
			a_isLeft ? "left" : "right", a_weap->GetFormID(), a_weap->GetName(), targetName);
		return true;
	}

	bool AttachHipWeaponToHand(RE::Actor* a_player, RE::TESObjectWEAP* a_weap, bool a_isLeft)
	{
		if (!a_player || !a_weap || a_weap->IsBound()) return false;
		auto* root3D = a_player->Get3D(false);
		if (!root3D) return false;

		auto* part = FindEquippedWeaponPart(a_player, a_weap, a_isLeft);
		if (!part || !part->parent) return false;
		const auto& pName = part->parent->name;
		const bool onSheath = a_isLeft
			? (pName == "WeaponSwordLeft" || pName == "WeaponAxeLeft" || pName == "WeaponMaceLeft" ||
			   pName == "WeaponBackLeft" || pName == "WeaponBackAxeMaceLeft")
			: (pName == "WeaponSword" || pName == "WeaponAxe" || pName == "WeaponMace");
		if (!onSheath) {
			return false;
		}
		const char* handNodeName = a_isLeft ? "SHIELD" : "WEAPON";
		auto* handObj = root3D->GetObjectByName(handNodeName);
		auto* handNode = handObj ? handObj->AsNode() : nullptr;
		if (!handNode) return false;

		RE::NiPointer<RE::NiAVObject> held{ part };
		part->parent->DetachChild(part);
		handNode->AttachChild(part, true);
		RE::NiUpdateData updateData{};
		handNode->Update(updateData);
		Diag::Trace("attached hip-sheathed {} {:08X} '{}' to {}",
			a_isLeft ? "left" : "right", a_weap->GetFormID(), a_weap->GetName(), handNodeName);
		return true;
	}
}
