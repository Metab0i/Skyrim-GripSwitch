#include "PCH.h"
#include "diagnostics.h"

#include <algorithm>
#include <functional>
#include <thread>
#include <vector>

#include <SimpleIni.h>
#include <detours/detours.h>
#include <windows.h>

#include "SKSEMenuFramework.h"

namespace GripSwitch
{
	namespace
	{
		constexpr RE::FormID kRightHandSlot = 0x00013F42;
		constexpr RE::FormID kLeftHandSlot = 0x00013F43;
		constexpr RE::FormID kBothHandsSlot = 0x00013F45;

		constexpr const char* kIniPath = "Data/SKSE/Plugins/GripSwitch.ini";
		constexpr long        kDefaultKey = 0x22;  // G
		constexpr std::uint32_t kDumpKey = 0x3E;   // F4 (DX scancode)

		enum : std::uint32_t
		{
			kDeviceKeyboard = 0,
			kDeviceMouse = 1
		};
	}

	struct Settings
	{
		static Settings& Get()
		{
			static Settings instance;
			return instance;
		}

		void Load()
		{
			CSimpleIniA ini;
			ini.SetUnicode();
			if (ini.LoadFile(kIniPath) < 0) {
				Save();
				Diag::SetEnabled(debugLogging);
				return;
			}

			toggleKey = static_cast<std::uint32_t>(ini.GetLongValue("General", "iToggleKey", kDefaultKey));
			toggleDevice = static_cast<std::uint32_t>(ini.GetLongValue("General", "iToggleDevice", kDeviceKeyboard));
			autoRevertOnSheathe = ini.GetBoolValue("General", "bAutoRevertOnSheathe", false);
			showNotification = ini.GetBoolValue("General", "bShowNotification", true);
			debugLogging = ini.GetBoolValue("General", "bDebugLogging", false);
			Diag::SetEnabled(debugLogging);
		}

		void Save() const
		{
			CSimpleIniA ini;
			ini.SetUnicode();
			ini.LoadFile(kIniPath);
			ini.SetLongValue("General", "iToggleKey", static_cast<long>(toggleKey));
			ini.SetLongValue("General", "iToggleDevice", static_cast<long>(toggleDevice));
			ini.SetBoolValue("General", "bAutoRevertOnSheathe", autoRevertOnSheathe);
			ini.SetBoolValue("General", "bShowNotification", showNotification);
			ini.SetBoolValue("General", "bDebugLogging", debugLogging);
			ini.SaveFile(kIniPath);
		}

		std::uint32_t toggleKey{ static_cast<std::uint32_t>(kDefaultKey) };
		std::uint32_t toggleDevice{ kDeviceKeyboard };
		bool          autoRevertOnSheathe{ false };
		bool          showNotification{ true };
		bool          debugLogging{ false };
	};

	namespace
	{
		struct Slots
		{
			RE::BGSEquipSlot* right{};
			RE::BGSEquipSlot* left{};
			RE::BGSEquipSlot* both{};

			[[nodiscard]] bool ready() const { return right && left && both; }
		};

		Slots                   g_slots;
		std::atomic<RE::FormID> g_armed{ 0 };
		RE::FormID              g_tracked{ 0 };
		std::uint8_t            g_originalAnimType{ 0 };
		RE::FormID              g_convertedWeapon{ 0 };
		std::vector<RE::FormID> g_shiftedForms;
		std::atomic<bool>       g_capturing{ false };
		std::atomic<std::uint64_t> g_captureIgnoreUntilMs{ 0 };

		using EquipObjectFn = void (*)(RE::ActorEquipManager*, RE::Actor*, RE::TESBoundObject*, RE::ExtraDataList*,
			std::uint32_t, const RE::BGSEquipSlot*, bool, bool, bool, bool);
		using EquipSpellFn = void (*)(RE::ActorEquipManager*, RE::Actor*, RE::SpellItem*, const RE::BGSEquipSlot*);

		EquipObjectFn g_equipObject{};
		EquipSpellFn  g_equipSpell{};
	}

	std::string KeyName(std::uint32_t a_device, std::uint32_t a_code)
	{
		if (a_device == kDeviceMouse) {
			switch (a_code) {
			case 0: return "Mouse Left";
			case 1: return "Mouse Right";
			case 2: return "Mouse Middle";
			case 3: return "Mouse 4";
			case 4: return "Mouse 5";
			case 5: return "Mouse 6";
			case 6: return "Mouse 7";
			case 7: return "Mouse 8";
			default: return std::format("Mouse {}", a_code);
			}
		}

		static constexpr std::pair<std::uint32_t, const char*> kNames[] = {
			{ 0x01, "Escape" }, { 0x02, "1" }, { 0x03, "2" }, { 0x04, "3" }, { 0x05, "4" }, { 0x06, "5" },
			{ 0x07, "6" }, { 0x08, "7" }, { 0x09, "8" }, { 0x0A, "9" }, { 0x0B, "0" }, { 0x0C, "Minus" },
			{ 0x0D, "Equals" }, { 0x0E, "Backspace" }, { 0x0F, "Tab" }, { 0x10, "Q" }, { 0x11, "W" },
			{ 0x12, "E" }, { 0x13, "R" }, { 0x14, "T" }, { 0x15, "Y" }, { 0x16, "U" }, { 0x17, "I" },
			{ 0x18, "O" }, { 0x19, "P" }, { 0x1A, "Bracket Left" }, { 0x1B, "Bracket Right" },
			{ 0x1C, "Enter" }, { 0x1D, "Left Ctrl" }, { 0x1E, "A" }, { 0x1F, "S" }, { 0x20, "D" },
			{ 0x21, "F" }, { 0x22, "G" }, { 0x23, "H" }, { 0x24, "J" }, { 0x25, "K" }, { 0x26, "L" },
			{ 0x27, "Semicolon" }, { 0x28, "Apostrophe" }, { 0x29, "Grave" }, { 0x2A, "Left Shift" },
			{ 0x2B, "Backslash" }, { 0x2C, "Z" }, { 0x2D, "X" }, { 0x2E, "C" }, { 0x2F, "V" }, { 0x30, "B" },
			{ 0x31, "N" }, { 0x32, "M" }, { 0x33, "Comma" }, { 0x34, "Period" }, { 0x35, "Slash" },
			{ 0x36, "Right Shift" }, { 0x37, "Numpad *" }, { 0x38, "Left Alt" }, { 0x39, "Space" },
			{ 0x3A, "Caps Lock" }, { 0x3B, "F1" }, { 0x3C, "F2" }, { 0x3D, "F3" }, { 0x3E, "F4" }, { 0x3F, "F5" },
			{ 0x40, "F6" }, { 0x41, "F7" }, { 0x42, "F8" }, { 0x43, "F9" }, { 0x44, "F10" }, { 0x57, "F11" },
			{ 0x58, "F12" }, { 0x45, "Num Lock" }, { 0x46, "Scroll Lock" }, { 0x47, "Numpad 7" },
			{ 0x48, "Numpad 8" }, { 0x49, "Numpad 9" }, { 0x4A, "Numpad -" }, { 0x4B, "Numpad 4" },
			{ 0x4C, "Numpad 5" }, { 0x4D, "Numpad 6" }, { 0x4E, "Numpad +" }, { 0x4F, "Numpad 1" },
			{ 0x50, "Numpad 2" }, { 0x51, "Numpad 3" }, { 0x52, "Numpad 0" }, { 0x53, "Numpad ." },
			{ 0x9C, "Numpad Enter" }, { 0x9D, "Right Ctrl" }, { 0xB5, "Numpad /" }, { 0xB8, "Right Alt" },
			{ 0xDB, "Left Windows" }, { 0xDC, "Right Windows" }, { 0xDD, "Menu" },
		};

		for (const auto& [code, name] : kNames) {
			if (code == a_code) {
				return name;
			}
		}
		return std::format("Key 0x{:02X}", a_code);
	}

	namespace
	{
		void Notify(const std::string& a_text)
		{
			if (Settings::Get().showNotification) {
				RE::SendHUDMessage::ShowHUDMessage(a_text.c_str());
			}
			Diag::Trace("{}", a_text);
		}

		void AddDelayedTask(int a_ms, std::function<void()> a_fn)
		{
			std::thread([a_ms, fn = std::move(a_fn)] {
				std::this_thread::sleep_for(std::chrono::milliseconds(a_ms));
				SKSE::GetTaskInterface()->AddTask([fn] { fn(); });
			}).detach();
		}

		RE::ExtraDataList* WornExtra(RE::Actor* a_actor, RE::TESBoundObject* a_item)
		{
			for (const bool left : { false, true }) {
				auto* entry = a_actor->GetEquippedEntryData(left);
				if (!entry || entry->object != a_item || !entry->extraLists) {
					continue;
				}
				for (auto* list : *entry->extraLists) {
					if (!list) continue;
					if (left ? list->HasType<RE::ExtraWornLeft>() : list->HasType<RE::ExtraWorn>()) {
						return list;
					}
				}
			}
			return nullptr;
		}

		// Skyrim caches each equipped item's BGSEquipSlot* in AIProcess::equippedForms at equip time.
		// Shifting both the base form and equippedForms lets left-hand spells/items coexist in 1H mode
		// and lets vanilla conflict checks dismiss the 2H weapon naturally in 2H mode.
		void ShiftProcessEquipSlots(RE::Actor* a_player, RE::TESForm* a_weap, RE::BGSEquipSlot* a_targetSlot)
		{
			if (!a_player || !a_targetSlot) return;
			if (auto* process = a_player->GetActorRuntimeData().currentProcess) {
				for (auto& eq : process->equippedForms) {
					if (!eq.object) continue;
					if (eq.object == a_weap || (g_slots.both && eq.slot == g_slots.both)) {
						eq.slot = a_targetSlot;
						g_shiftedForms.push_back(eq.object->GetFormID());
					}
				}
			}
		}

		void RestoreProcessEquipSlots(RE::Actor* a_player, RE::TESForm* a_weap)
		{
			if (!a_player || !g_slots.both) return;
			if (auto* process = a_player->GetActorRuntimeData().currentProcess) {
				for (auto& eq : process->equippedForms) {
					if (!eq.object) continue;
					const auto fid = eq.object->GetFormID();
					if (eq.object == a_weap ||
						std::find(g_shiftedForms.begin(), g_shiftedForms.end(), fid) != g_shiftedForms.end()) {
						eq.slot = g_slots.both;
					}
				}
			}
			g_shiftedForms.clear();
		}

		void RestoreAnimType(RE::Actor* a_player = nullptr)
		{
			auto* actor = a_player ? a_player : RE::PlayerCharacter::GetSingleton();
			if (g_originalAnimType && g_convertedWeapon) {
				if (auto* prev = RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_convertedWeapon)) {
					prev->weaponData.animationType = static_cast<RE::WEAPON_TYPE>(g_originalAnimType);
					if (g_slots.both) {
						prev->SetEquipSlot(g_slots.both);
						RestoreProcessEquipSlots(actor, prev);
					}
					Diag::Trace("restored {:08X} '{}' animationType to {} and slot to BothHands",
						g_convertedWeapon, prev->GetName(), static_cast<int>(g_originalAnimType));
				} else {
					RestoreProcessEquipSlots(actor, nullptr);
				}
				g_originalAnimType = 0;
				g_convertedWeapon = 0;
			} else if (!g_shiftedForms.empty()) {
				RestoreProcessEquipSlots(actor, nullptr);
			}
		}

		void ClearSpells(RE::Actor* a_player)
		{
			if (!a_player) return;
			auto& rd = a_player->GetActorRuntimeData();
			for (auto hand : { RE::Actor::SlotTypes::kLeftHand, RE::Actor::SlotTypes::kRightHand }) {
				if (auto* magic = rd.selectedSpells[hand]) {
					if (auto* spell = magic->As<RE::SpellItem>()) {
						Diag::Trace("clearing spell {:08X} '{}' from hand {}",
							spell->GetFormID(), spell->GetName(), static_cast<int>(hand));
						a_player->DeselectSpell(spell);
					}
				}
			}
		}

		void ResetGripForSwitch(RE::Actor* a_player, const char* a_reason)
		{
			const auto id = g_tracked ? std::exchange(g_tracked, 0u) : g_armed.load();
			const auto savedType = static_cast<std::int32_t>(g_originalAnimType);
			g_armed.store(0);
			RestoreAnimType(a_player);
			if (a_player) {
				a_player->SetGraphVariableInt("iGripSwitchMode", 0);
				auto* prevWeap = id ? RE::TESForm::LookupByID<RE::TESObjectWEAP>(id) : nullptr;
				auto* rightNow = a_player->GetEquippedObject(false);
				if (prevWeap && rightNow == prevWeap && savedType > 0) {
					if (auto* process = a_player->GetActorRuntimeData().currentProcess) {
						process->equippedObjects[RE::AIProcess::Hands::kLeft] = prevWeap;
					}
					a_player->SetGraphVariableInt("iRightHandType", savedType);
					a_player->SetGraphVariableInt("iLeftHandType", savedType);
					a_player->SetGraphVariableInt("iRightHandEquipped", savedType);
					a_player->SetGraphVariableInt("iLeftHandEquipped", savedType);
				} else if (!rightNow) {
					a_player->SetGraphVariableInt("iRightHandType", 0);
					a_player->SetGraphVariableInt("iRightHandEquipped", 0);
				}
				a_player->NotifyAnimationGraph("GripSwitchEvent");
			}
		}

		bool Revert(const char* a_reason)
		{
			if (!g_tracked) {
				RestoreAnimType();
				return false;
			}

			auto* player = RE::PlayerCharacter::GetSingleton();
			const auto id = std::exchange(g_tracked, 0u);
			auto* weap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(id);

			RestoreAnimType(player);
			if (!player || !weap) {
				return false;
			}

			player->SetGraphVariableInt("iGripSwitchMode", 0);
			if (player->GetEquippedObject(false) == weap) {
				if (auto* leftObj = player->GetEquippedObject(true); leftObj && leftObj != weap && g_slots.ready()) {
					if (auto* spell = leftObj->As<RE::SpellItem>()) {
						player->DeselectSpell(spell);
					} else if (auto* bound = leftObj->As<RE::TESBoundObject>()) {
						auto* leftExtra = WornExtra(player, bound);
						Diag::Trace("grip off: unequipping left-hand '{}' ({:08X}, extra={})",
							bound->GetName(), bound->GetFormID(), static_cast<const void*>(leftExtra));
						RE::ActorEquipManager::GetSingleton()->UnequipObject(
							player, bound, leftExtra, 1, g_slots.left, false, true, true, true);
					}
				}
				if (auto* leftMagic = player->GetActorRuntimeData().selectedSpells[RE::Actor::SlotTypes::kLeftHand]) {
					if (auto* spell = leftMagic->As<RE::SpellItem>()) {
						player->DeselectSpell(spell);
					}
				}
				if (auto* process = player->GetActorRuntimeData().currentProcess) {
					process->equippedObjects[RE::AIProcess::Hands::kRight] = weap;
					process->equippedObjects[RE::AIProcess::Hands::kLeft] = weap;
				}
				const auto twoHand = static_cast<std::int32_t>(weap->weaponData.animationType.get());
				player->SetGraphVariableInt("iRightHandType", twoHand);
				player->SetGraphVariableInt("iLeftHandType", twoHand);
				player->SetGraphVariableInt("iRightHandEquipped", twoHand);
				player->SetGraphVariableInt("iLeftHandEquipped", twoHand);
				player->NotifyAnimationGraph("GripSwitchEvent");
				Diag::Trace("grip off: {:08X} restored to 2H (type={}), mode=0 ({})", id, twoHand, a_reason);
				Notify("Two-handed stance restored");
			} else {
				if (!player->GetEquippedObject(false)) {
					player->SetGraphVariableInt("iRightHandType", 0);
					player->SetGraphVariableInt("iRightHandEquipped", 0);
				}
				Diag::Trace("grip off: {:08X} already unequipped, cleared mode=0 ({})", id, a_reason);
			}
			Diag::LogState("grip off", g_tracked);
			Diag::LogGraph("grip off");
			return true;
		}

		void Disable(const char* a_reason)
		{
			if (g_armed.exchange(0) && !Revert(a_reason)) {
				Notify("Two-handed grip");
			}
		}

		void EnterOneHandedGrip(RE::Actor* a_player, bool a_preserveLeft = false)
		{
			if (!g_armed || g_tracked || !a_player) return;
			auto* weap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_armed.load());
			if (!weap || a_player->GetEquippedObject(false) != weap || weap->GetEquipSlot() != g_slots.both) {
				return;
			}

			g_tracked = weap->GetFormID();
			g_convertedWeapon = weap->GetFormID();

			const auto twoHand = static_cast<std::int32_t>(weap->weaponData.animationType.get());
			g_originalAnimType = static_cast<std::uint8_t>(twoHand);
			const auto oneHandType = weap->IsTwoHandedSword()
				? RE::WEAPON_TYPE::kOneHandSword
				: (weap->HasKeywordString("WeapTypeWarhammer")
					? RE::WEAPON_TYPE::kOneHandMace
					: RE::WEAPON_TYPE::kOneHandAxe);

			weap->weaponData.animationType = oneHandType;
			weap->SetEquipSlot(g_slots.right);
			Diag::LogEquippedForms(a_player, "pre-shift");
			ShiftProcessEquipSlots(a_player, weap, g_slots.right);
			Diag::LogEquippedForms(a_player, "post-shift");

			if (auto* process = a_player->GetActorRuntimeData().currentProcess) {
				process->equippedObjects[RE::AIProcess::Hands::kRight] = weap;
				if (!a_preserveLeft || process->equippedObjects[RE::AIProcess::Hands::kLeft] == weap) {
					process->equippedObjects[RE::AIProcess::Hands::kLeft] = nullptr;
				}
			}

			const auto* leftNow = a_player->GetEquippedObject(true);
			const bool clearLeftGraph = !a_preserveLeft || !leftNow || leftNow == weap;
			const auto oneHandInt = static_cast<std::int32_t>(oneHandType);
			a_player->SetGraphVariableInt("iGripSwitchMode", 1);
			a_player->SetGraphVariableInt("iRightHandType", oneHandInt);
			a_player->SetGraphVariableInt("iRightHandEquipped", oneHandInt);
			if (clearLeftGraph) {
				a_player->SetGraphVariableInt("iLeftHandType", 0);
				a_player->SetGraphVariableInt("iLeftHandEquipped", 0);
			}
			a_player->NotifyAnimationGraph("GripSwitchEvent");

			Diag::Trace("seamless grip: {:08X} left hand released, mode=1, weaponType {} -> {}, right type={}, equipped={}",
				g_convertedWeapon, twoHand, oneHandInt, oneHandInt, oneHandInt);
			Diag::LogGraph("grip");
		}

		bool Toggle()
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* ui = RE::UI::GetSingleton();
			if (!player || !ui || ui->GameIsPaused()) {
				return false;
			}
			if (!g_slots.ready()) {
				SKSE::log::error("equip slots are not resolved");
				return false;
			}

			Diag::DumpAll("toggle", g_tracked);

			if (!player->AsActorState()->IsWeaponDrawn()) {
				Notify("Draw your weapon to switch grip");
				return true;
			}

			if (g_armed) {
				Disable("toggle");
				return true;
			}

			auto* rightObj = player->GetEquippedObject(false);
			auto* weap = rightObj ? rightObj->As<RE::TESObjectWEAP>() : nullptr;
			if (!weap) {
				Notify("No weapon in the right hand");
				return true;
			}
			if (!weap->IsTwoHandedSword() && !weap->IsTwoHandedAxe()) {
				Notify("Only two-handed swords and axes can switch stance");
				return true;
			}
			if (weap->GetEquipSlot() != g_slots.both) {
				Notify("Weapon is already in a one-handed stance");
				return true;
			}

			g_armed = weap->GetFormID();
			EnterOneHandedGrip(player);
			Notify("One-handed grip");
			return true;
		}

		void OnObject(RE::ActorEquipManager* a_manager, RE::Actor* a_actor, RE::TESBoundObject* a_object,
			RE::ExtraDataList* a_extra, std::uint32_t a_count, const RE::BGSEquipSlot* a_slot,
			bool a_queue, bool a_force, bool a_sound, bool a_apply)
		{
			const bool isPlayer = a_actor == RE::PlayerCharacter::GetSingleton();
			if (isPlayer) {
				Diag::LogEquipObject(a_object, a_slot, g_armed.load(), g_tracked);
			}

			if (isPlayer && (g_armed || g_tracked) && a_object && g_slots.ready()) {
				if (auto* weap = a_object->As<RE::TESObjectWEAP>()) {
					const bool isTracked = weap->GetFormID() == g_tracked || weap->GetFormID() == g_armed.load();
					const bool leftOnly = a_slot && g_slots.left && a_slot->GetFormID() == g_slots.left->GetFormID();
					const bool isTwoHand = weap->IsTwoHandedSword() || weap->IsTwoHandedAxe() ||
					                       (g_slots.both && weap->GetEquipSlot() == g_slots.both) ||
					                       isTracked;
					if (weap->IsBound()) {
						if (isTwoHand) {
							const bool sameBoundRecast = isTracked;
							RE::FormID recastSpellId = 0;
							if (sameBoundRecast) {
								if (auto* leftMagic = a_actor->GetActorRuntimeData().selectedSpells[RE::Actor::SlotTypes::kLeftHand]) {
									if (auto* sp = leftMagic->As<RE::SpellItem>()) {
										recastSpellId = sp->GetFormID();
									}
								}
							}
							const auto prevId = g_tracked ? g_tracked : g_armed.load();
							ResetGripForSwitch(a_actor, "2H bound weapon summoned");
							ClearSpells(a_actor);
							if (prevId && prevId != weap->GetFormID()) {
								if (auto* prevWeap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(prevId)) {
									auto* prevExtra = WornExtra(a_actor, prevWeap);
									RE::ActorEquipManager::GetSingleton()->UnequipObject(
										a_actor, prevWeap, prevExtra, 1, g_slots.both, false, true, false, true);
								}
							}
							a_slot = g_slots.both;
							if (sameBoundRecast && recastSpellId) {
								const auto recastWeapId = weap->GetFormID();
								AddDelayedTask(120, [recastSpellId, recastWeapId] {
									auto* player = RE::PlayerCharacter::GetSingleton();
									auto* w = RE::TESForm::LookupByID<RE::TESObjectWEAP>(recastWeapId);
									auto* sp = RE::TESForm::LookupByID<RE::SpellItem>(recastSpellId);
									if (!player || !w || !sp) return;
									if (player->GetEquippedObject(false) != w) {
										if (auto* caster = player->GetMagicCaster(RE::MagicSystem::CastingSource::kRightHand)) {
											Diag::Trace("re-casting bound spell {:08X} '{}' after clean dispel",
												recastSpellId, sp->GetName());
											caster->CastSpellImmediate(sp, false, player, 1.0f, false, 0.0f, player);
										}
									}
								});
							}
						}
					} else if (!isTracked && !leftOnly) {
						ResetGripForSwitch(a_actor, "weapon switched");
					}
				}
			}

			g_equipObject(a_manager, a_actor, a_object, a_extra, a_count, a_slot, a_queue, a_force, a_sound, a_apply);
		}

		std::atomic<std::uint64_t> g_suppressRightAutoRestoreMs{ 0 };

		void OnSpell(RE::ActorEquipManager* a_manager, RE::Actor* a_actor, RE::SpellItem* a_spell,
			const RE::BGSEquipSlot* a_slot)
		{
			const bool isPlayer = a_actor == RE::PlayerCharacter::GetSingleton();
			if (isPlayer) {
				Diag::LogEquipSpell(a_spell, a_slot, g_armed.load(), g_tracked);
			}

			if (isPlayer && (g_armed || g_tracked) && a_spell && g_slots.ready()) {
				const bool isRight = a_slot && a_slot->GetFormID() == g_slots.right->GetFormID();
				const bool isBoth = (a_slot && a_slot->GetFormID() == g_slots.both->GetFormID()) ||
				                    (a_spell->GetEquipSlot() == g_slots.both);
				if (g_tracked && isRight && !isBoth && ::GetTickCount64() < g_suppressRightAutoRestoreMs.load()) {
					Diag::Trace("blocked vanilla auto-restore of '{}' into RightHand while in 1H grip",
						a_spell->GetName());
					return;
				}
				if (isRight || isBoth) {
					ResetGripForSwitch(a_actor, "right/both spell equipped");
				}
			}
			g_equipSpell(a_manager, a_actor, a_spell, a_slot);
		}

		using BoundProcessEventFn = RE::BSEventNotifyControl (*)(
			RE::BSTEventSink<RE::ActorInventoryEvent>*,
			const RE::ActorInventoryEvent*,
			RE::BSTEventSource<RE::ActorInventoryEvent>*);
		BoundProcessEventFn g_boundProcessEvent{};

		RE::BSEventNotifyControl OnBoundInventoryEvent(
			RE::BSTEventSink<RE::ActorInventoryEvent>* a_sink,
			const RE::ActorInventoryEvent* a_event,
			RE::BSTEventSource<RE::ActorInventoryEvent>* a_source)
		{
			if (a_sink && a_event && g_tracked) {
				auto* effect = static_cast<RE::BoundItemEffect*>(a_sink);
				auto* actor = effect->GetTargetActor();
				if (actor && actor == RE::PlayerCharacter::GetSingleton()) {
					const bool isLeftHand = static_cast<std::uint8_t>(a_event->equipIndex) != 0;
					const int ev = static_cast<int>(a_event->event);
					Diag::Trace("BoundItemEffect::ProcessEvent event={} left={} castingSource={} tracked={:08X}",
						ev, isLeftHand, static_cast<int>(effect->castingSource), g_tracked);
					if (auto* weap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_tracked); weap && weap->IsBound()) {
						if (ev == 2) {
							effect->Dispel(false);
						} else if (isLeftHand) {
							Diag::Trace("blocked BoundItemEffect dispel for left-hand equip while in 1H grip");
							return RE::BSEventNotifyControl::kContinue;
						}
					}
				}
			}
			return g_boundProcessEvent(a_sink, a_event, a_source);
		}

		bool InstallEquipHooks()
		{
			REL::Relocation<EquipObjectFn> objectEntry{ RELOCATION_ID(37938, 38894) };
			REL::Relocation<EquipSpellFn> spellEntry{ RELOCATION_ID(37939, 38895) };
			g_equipObject = objectEntry.get();
			g_equipSpell = spellEntry.get();

			if (DetourTransactionBegin() != NO_ERROR) return false;
			if (DetourUpdateThread(GetCurrentThread()) != NO_ERROR ||
				DetourAttach(reinterpret_cast<PVOID*>(&g_equipObject), reinterpret_cast<PVOID>(OnObject)) != NO_ERROR ||
				DetourAttach(reinterpret_cast<PVOID*>(&g_equipSpell), reinterpret_cast<PVOID>(OnSpell)) != NO_ERROR) {
				DetourTransactionAbort();
				return false;
			}
			if (DetourTransactionCommit() != NO_ERROR) return false;

			REL::Relocation<std::uintptr_t> boundVtbl{ RE::VTABLE_BoundItemEffect[1] };
			g_boundProcessEvent = reinterpret_cast<BoundProcessEventFn>(
				boundVtbl.write_vfunc(0x1, reinterpret_cast<std::uintptr_t>(OnBoundInventoryEvent)));
			return g_boundProcessEvent != nullptr;
		}
	}

	class InputSink final : public RE::BSTEventSink<RE::InputEvent*>
	{
	public:
		static InputSink* GetSingleton()
		{
			static InputSink singleton;
			return &singleton;
		}

		RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_events, RE::BSTEventSource<RE::InputEvent*>*) override
		{
			if (!a_events) {
				return RE::BSEventNotifyControl::kContinue;
			}

			auto& settings = Settings::Get();
			for (auto* event = *a_events; event; event = event->next) {
				auto* button = event->AsButtonEvent();
				if (!button || !button->IsDown()) {
					continue;
				}

				const auto device = static_cast<std::uint32_t>(button->GetDevice());
				const auto code = button->GetIDCode();

				if (Diag::IsEnabled() && device == kDeviceKeyboard && code == kDumpKey) {
					SKSE::GetTaskInterface()->AddTask([] { Diag::DumpAll("f4", g_tracked); });
					continue;
				}

				if (device == settings.toggleDevice && code == settings.toggleKey) {
					SKSE::GetTaskInterface()->AddTask([] { Toggle(); });
					continue;
				}

				if (settings.autoRevertOnSheathe && g_armed) {
					SKSE::GetTaskInterface()->AddTask([] {
						auto* player = RE::PlayerCharacter::GetSingleton();
						if (player && !player->AsActorState()->IsWeaponDrawn()) {
							Disable("sheathed");
						}
					});
				}
			}

			return RE::BSEventNotifyControl::kContinue;
		}
	};

	class EquipSink final : public RE::BSTEventSink<RE::TESEquipEvent>
	{
	public:
		static EquipSink* GetSingleton()
		{
			static EquipSink singleton;
			return &singleton;
		}

		RE::BSEventNotifyControl ProcessEvent(const RE::TESEquipEvent* a_event, RE::BSTEventSource<RE::TESEquipEvent>*) override
		{
			if (!a_event) {
				return RE::BSEventNotifyControl::kContinue;
			}
			if (a_event->actor.get() != RE::PlayerCharacter::GetSingleton()) {
				return RE::BSEventNotifyControl::kContinue;
			}
			if (!g_armed) {
				return RE::BSEventNotifyControl::kContinue;
			}

			Diag::LogEquipEvent(a_event->equipped, a_event->baseObject, g_armed.load());

			if (a_event->equipped && g_tracked && g_slots.ready()) {
				if (auto* spell = RE::TESForm::LookupByID<RE::SpellItem>(a_event->baseObject);
					spell && spell->GetEquipSlot() != g_slots.both) {
					auto* player = RE::PlayerCharacter::GetSingleton();
					auto* trackedWeap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_tracked);
					if (player && trackedWeap && player->GetEquippedObject(false) == trackedWeap) {
						g_suppressRightAutoRestoreMs.store(::GetTickCount64() + 100);
					}
				}
			}

			if (a_event->baseObject == g_armed) {
				SKSE::GetTaskInterface()->AddTask([] {
					auto* actor = RE::PlayerCharacter::GetSingleton();
					if (!g_armed || !actor) return;
					auto* weapon = RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_armed.load());
					if (!weapon) return;
					if (actor->GetEquippedObject(false) == weapon || actor->GetEquippedObject(true) == weapon) return;
					Disable("weapon unequipped");
				});
			}

			return RE::BSEventNotifyControl::kContinue;
		}
	};

	constexpr std::uint32_t kSerId = 'GRPS';
	constexpr std::uint32_t kSerRecord = 'GRIP';
	constexpr std::uint32_t kSerVersion = 1;
	std::atomic<RE::FormID> g_loadedArmed{ 0 };

	void OnSave(SKSE::SerializationInterface* a_intfc)
	{
		if (!a_intfc || !a_intfc->OpenRecord(kSerRecord, kSerVersion)) {
			return;
		}
		const std::uint32_t id = g_armed.load();
		a_intfc->WriteRecordData(&id, sizeof(id));
		Diag::Trace("cosave saved: armed={:08X}", id);
	}

	void OnLoad(SKSE::SerializationInterface* a_intfc)
	{
		g_loadedArmed.store(0);
		if (!a_intfc) {
			return;
		}
		std::uint32_t type = 0, version = 0, length = 0;
		while (a_intfc->GetNextRecordInfo(type, version, length)) {
			if (type == kSerRecord && version == kSerVersion && length == sizeof(std::uint32_t)) {
				std::uint32_t oldId = 0;
				if (a_intfc->ReadRecordData(&oldId, sizeof(oldId)) && oldId != 0) {
					RE::FormID resolved = 0;
					if (a_intfc->ResolveFormID(oldId, resolved)) {
						g_loadedArmed.store(resolved);
						Diag::Trace("cosave loaded: armed={:08X} (raw={:08X})", resolved, oldId);
					}
				}
			}
		}
	}

	void OnRevert(SKSE::SerializationInterface*)
	{
		g_loadedArmed.store(0);
	}

	namespace UI
	{
		SKSEMenuFramework::Model::InputEvent* g_menuInputEvent{ nullptr };

		bool __stdcall OnMenuInput(RE::InputEvent* a_event)
		{
			if (!g_capturing.load()) {
				return false;
			}

			auto* mainWin = SKSEMenuFramework::GetMainWindow();
			if (mainWin && !mainWin->IsOpen.load()) {
				g_capturing.store(false);
				return false;
			}

			if (!a_event) {
				return false;
			}

			auto* button = a_event->AsButtonEvent();
			if (!button || !button->IsDown()) {
				return false;
			}

			if (::GetTickCount64() < g_captureIgnoreUntilMs.load()) {
				return false;
			}

			const auto device = static_cast<std::uint32_t>(button->GetDevice());
			const auto code = button->GetIDCode();

			if (device == kDeviceKeyboard && code == 0x01) {
				g_capturing.store(false);
				return true;
			}

			if (g_capturing.exchange(false)) {
				auto& settings = Settings::Get();
				settings.toggleDevice = device;
				settings.toggleKey = code;
				settings.Save();
				SKSE::log::info("bound {} 0x{:02X}", KeyName(device, code), code);
				Notify("Toggle key bound to " + KeyName(device, code));
				return true;
			}

			return false;
		}

		void __stdcall Render()
		{
			auto& settings = Settings::Get();

			ImGuiMCP::Text("GripSwitch");
			ImGuiMCP::Separator();
			ImGuiMCP::Text("Toggle key: %s", KeyName(settings.toggleDevice, settings.toggleKey).c_str());

			if (g_capturing.load()) {
				ImGuiMCP::TextDisabled("Press any key or mouse button (Esc to cancel)...");
			} else if (ImGuiMCP::Button("Bind key")) {
				g_captureIgnoreUntilMs.store(::GetTickCount64() + 150);
				g_capturing.store(true);
			}
			ImGuiMCP::SameLine();
			if (ImGuiMCP::Button("Reset to G")) {
				g_capturing.store(false);
				settings.toggleDevice = kDeviceKeyboard;
				settings.toggleKey = static_cast<std::uint32_t>(kDefaultKey);
				settings.Save();
			}

			ImGuiMCP::Separator();
			if (ImGuiMCP::Checkbox("Show notification", &settings.showNotification)) {
				settings.Save();
			}
			if (ImGuiMCP::Checkbox("Auto revert on sheathe", &settings.autoRevertOnSheathe)) {
				settings.Save();
			}
			if (ImGuiMCP::Checkbox("Debug logging (F4 dumps state)", &settings.debugLogging)) {
				Diag::SetEnabled(settings.debugLogging);
				settings.Save();
			}

			ImGuiMCP::Separator();
			ImGuiMCP::TextWrapped("Press the toggle key to switch an equipped two-handed weapon between two-handed and one-handed grip.");
		}

		void Register()
		{
			if (!SKSEMenuFramework::IsInstalled() || !GetMenuFrameworkModule()) {
				SKSE::log::warn("SKSE Menu Framework not loaded: configure through {}", kIniPath);
				return;
			}

			SKSEMenuFramework::SetSection("GripSwitch");
			SKSEMenuFramework::AddSectionItem("Settings", Render);
			g_menuInputEvent = SKSEMenuFramework::AddInputEvent(OnMenuInput);
			SKSE::log::info("menu page registered");
		}
	}

	static void MessageHandler(SKSE::MessagingInterface::Message* a_message)
	{
		if (!a_message) {
			return;
		}

		switch (a_message->type) {
		case SKSE::MessagingInterface::kDataLoaded:
			{
				Settings::Get().Load();

				if (auto* dataHandler = RE::TESDataHandler::GetSingleton()) {
					g_slots.right = dataHandler->LookupForm<RE::BGSEquipSlot>(kRightHandSlot, "Skyrim.esm");
					g_slots.left = dataHandler->LookupForm<RE::BGSEquipSlot>(kLeftHandSlot, "Skyrim.esm");
					g_slots.both = dataHandler->LookupForm<RE::BGSEquipSlot>(kBothHandsSlot, "Skyrim.esm");
				}
				if (!g_slots.ready()) {
					SKSE::log::error("could not resolve the right/left/both hands equip slots");
					return;
				}
				if (!InstallEquipHooks()) {
					SKSE::log::error("equip hooks failed; grip switching disabled");
					return;
				}
				if (auto* input = RE::BSInputDeviceManager::GetSingleton()) {
					input->AddEventSink(InputSink::GetSingleton());
				}
				if (auto* scripts = RE::ScriptEventSourceHolder::GetSingleton()) {
					scripts->AddEventSink(EquipSink::GetSingleton());
				}

				UI::Register();
				SKSE::log::info("ready: toggle {} 0x{:02X} (debug={})",
					KeyName(Settings::Get().toggleDevice, Settings::Get().toggleKey),
					Settings::Get().toggleKey,
					Settings::Get().debugLogging);
			}
			break;
		case SKSE::MessagingInterface::kPreLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			Disable("load");
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
			if (auto* player = RE::PlayerCharacter::GetSingleton()) {
				player->AddAnimationGraphEventSink(Diag::AnimEventSink::GetSingleton());
			}
			if (const auto id = g_loadedArmed.exchange(0); id != 0) {
				AddDelayedTask(250, [id] {
					auto* player = RE::PlayerCharacter::GetSingleton();
					auto* weap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(id);
					if (!player || !weap || g_armed || !g_slots.ready()) {
						return;
					}
					if (player->GetEquippedObject(false) == weap && weap->GetEquipSlot() == g_slots.both) {
						g_armed = id;
						EnterOneHandedGrip(player, true);
						Diag::Trace("restored 1H grip after load for {:08X} '{}'", id, weap->GetName());
					}
				});
			}
			break;
		default:
			break;
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	SKSE::log::info("GripSwitch loading");

	if (auto* messaging = SKSE::GetMessagingInterface()) {
		messaging->RegisterListener(GripSwitch::MessageHandler);
	}
	if (auto* ser = SKSE::GetSerializationInterface()) {
		ser->SetUniqueID(GripSwitch::kSerId);
		ser->SetSaveCallback(GripSwitch::OnSave);
		ser->SetLoadCallback(GripSwitch::OnLoad);
		ser->SetRevertCallback(GripSwitch::OnRevert);
	}

	return true;
}
