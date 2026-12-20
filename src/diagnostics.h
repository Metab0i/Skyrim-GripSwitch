#pragma once

#include "PCH.h"

#include <atomic>
#include <format>
#include <string_view>

namespace GripSwitch::Diag
{
	inline std::atomic<bool> g_enabled{ false };

	inline void SetEnabled(bool a_enabled) noexcept { g_enabled.store(a_enabled, std::memory_order_relaxed); }
	[[nodiscard]] inline bool IsEnabled() noexcept { return g_enabled.load(std::memory_order_relaxed); }

	inline std::int32_t GraphInt(RE::Actor* a_actor, const char* a_name)
	{
		std::int32_t value = -1;
		if (a_actor) {
			a_actor->GetGraphVariableInt(a_name, value);
		}
		return value;
	}

	inline void LogState(std::string_view a_tag, RE::FormID a_tracked)
	{
		if (!IsEnabled()) return;
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) return;

		auto* right = player->GetEquippedObject(false);
		auto* left = player->GetEquippedObject(true);
		auto* state = player->AsActorState();
		SKSE::log::info("[{}] right='{}' left='{}' tracked={:08X} drawn={}",
			a_tag,
			right ? right->GetName() : "none",
			left ? left->GetName() : "none",
			a_tracked,
			state ? state->IsWeaponDrawn() : false);
	}

	inline void LogGraph(std::string_view a_tag)
	{
		if (!IsEnabled()) return;
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) return;
		SKSE::log::info("[{}] types={}/{} equipped={}/{}",
			a_tag,
			GraphInt(player, "iRightHandType"),
			GraphInt(player, "iLeftHandType"),
			GraphInt(player, "iRightHandEquipped"),
			GraphInt(player, "iLeftHandEquipped"));
	}

	inline void LogEquippedForms(RE::Actor* a_actor, std::string_view a_tag)
	{
		if (!IsEnabled() || !a_actor) return;
		if (auto* process = a_actor->GetActorRuntimeData().currentProcess) {
			SKSE::log::info("[{}] equippedForms count={}", a_tag, process->equippedForms.size());
			for (std::uint32_t i = 0; i < process->equippedForms.size(); ++i) {
				const auto& eq = process->equippedForms[i];
				SKSE::log::info("  [{}] form={:08X} '{}' type={} slot={:08X}",
					i,
					eq.object ? eq.object->GetFormID() : 0u,
					eq.object ? eq.object->GetName() : "null",
					eq.object ? static_cast<int>(eq.object->GetFormType()) : -1,
					eq.slot ? eq.slot->GetFormID() : 0u);
			}
		}
	}

	inline void DumpAll(std::string_view a_tag, RE::FormID a_tracked)
	{
		if (!IsEnabled()) return;
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) return;

		LogState(a_tag, a_tracked);
		LogGraph(a_tag);
		SKSE::log::info("[{}] iGripSwitchMode={}",
			a_tag,
			GraphInt(player, "iGripSwitchMode"));

		if (auto* right = player->GetEquippedObject(false)) {
			if (auto* weapon = right->As<RE::TESObjectWEAP>()) {
				SKSE::log::info("[{}] weapon {:08X} '{}' class={} slot={:08X} weapType={}",
					a_tag,
					weapon->GetFormID(),
					weapon->GetName(),
					static_cast<int>(weapon->weaponData.animationType.get()),
					weapon->GetEquipSlot() ? weapon->GetEquipSlot()->GetFormID() : 0u,
					static_cast<int>(weapon->GetWeaponType()));
			}
		}
		if (auto* process = player->GetActorRuntimeData().currentProcess) {
			auto* r = process->equippedObjects[RE::AIProcess::Hands::kRight];
			auto* l = process->equippedObjects[RE::AIProcess::Hands::kLeft];
			SKSE::log::info("[{}] ai right='{}' left='{}'",
				a_tag, r ? r->GetName() : "none", l ? l->GetName() : "none");
		}
		LogEquippedForms(player, a_tag);
	}

	inline void LogEquipObject(RE::TESBoundObject* a_object, const RE::BGSEquipSlot* a_slot,
		RE::FormID a_armed, RE::FormID a_tracked)
	{
		if (!IsEnabled() || !a_object) return;
		SKSE::log::info("EquipObject '{}' slot={:08X} armed={:08X} tracked={:08X}",
			a_object->GetName(), a_slot ? a_slot->GetFormID() : 0u, a_armed, a_tracked);
	}

	inline void LogEquipSpell(RE::SpellItem* a_spell, const RE::BGSEquipSlot* a_slot,
		RE::FormID a_armed, RE::FormID a_tracked)
	{
		if (!IsEnabled() || !a_spell) return;
		SKSE::log::info("EquipSpell '{}' slot={:08X} armed={:08X} tracked={:08X}",
			a_spell->GetName(), a_slot ? a_slot->GetFormID() : 0u, a_armed, a_tracked);
	}

	inline void LogEquipEvent(bool a_equipped, RE::FormID a_baseObject, RE::FormID a_armed)
	{
		if (!IsEnabled()) return;
		if (auto* form = RE::TESForm::LookupByID(a_baseObject)) {
			SKSE::log::info("EquipEvent {} {:08X} '{}' armed={:08X}",
				a_equipped ? "ON" : "OFF", a_baseObject, form->GetName(), a_armed);
		}
	}

	template <class... Args>
	inline void Trace(std::format_string<Args...> a_fmt, Args&&... a_args)
	{
		if (!IsEnabled()) return;
		SKSE::log::info("{}", std::format(a_fmt, std::forward<Args>(a_args)...));
	}


	class AnimEventSink final : public RE::BSTEventSink<RE::BSAnimationGraphEvent>
	{
	public:
		static AnimEventSink* GetSingleton()
		{
			static AnimEventSink s;
			return &s;
		}

		RE::BSEventNotifyControl ProcessEvent(
			const RE::BSAnimationGraphEvent* a_event,
			RE::BSTEventSource<RE::BSAnimationGraphEvent>*) override
		{
			if (!IsEnabled() || !a_event || !a_event->tag.data()) {
				return RE::BSEventNotifyControl::kContinue;
			}
			const std::string_view tag{ a_event->tag.data(), a_event->tag.size() };
			if (tag.find("attack") != std::string_view::npos ||
				tag.find("Attack") != std::string_view::npos ||
				tag.find("GripSwitch") != std::string_view::npos ||
				tag.find("Move") != std::string_view::npos ||
				tag.find("Idle") != std::string_view::npos ||
				tag.find("weapon") != std::string_view::npos ||
				tag.find("Weapon") != std::string_view::npos ||
				tag.find("HitFrame") != std::string_view::npos ||
				tag.find("block") != std::string_view::npos) {
				auto* player = RE::PlayerCharacter::GetSingleton();
				std::int32_t rt = -1, re = -1, lt = -1, gm = -1, st = -1;
				if (player) {
					player->GetGraphVariableInt("iRightHandType", rt);
					player->GetGraphVariableInt("iRightHandEquipped", re);
					player->GetGraphVariableInt("iLeftHandType", lt);
					player->GetGraphVariableInt("iGripSwitchMode", gm);
					player->GetGraphVariableInt("iState", st);
				}
				SKSE::log::info("[anim] '{}' rt={} re={} lt={} mode={} iState={}",
					tag, rt, re, lt, gm, st);
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};
}
