#include "PCH.h"
#include "diagnostics.h"
#include "ied_compat.h"
#include "standalone_placement.h"
#include "test_ipc.h"

#include <algorithm>
#include <functional>
#include <limits>
#include <optional>
#include <thread>
#include <unordered_set>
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
			showNotification = ini.GetBoolValue("General", "bShowNotification", true);
			rememberGrip = ini.GetBoolValue("General", "bRememberWeaponGrip", true);
			autoGripSwitch = ini.GetBoolValue("General", "bAutoGripSwitch", true);
			sheathOnHip = ini.GetBoolValue("General", "bSheathOnHip", false);
			allowLeftHand2H = ini.GetBoolValue("General", "bAllowLeftHand2H", true);
			iedIntegration = ini.GetBoolValue("General", "bIedIntegration", true);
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
			ini.SetBoolValue("General", "bShowNotification", showNotification);
			ini.SetBoolValue("General", "bRememberWeaponGrip", rememberGrip);
			ini.SetBoolValue("General", "bAutoGripSwitch", autoGripSwitch);
			ini.SetBoolValue("General", "bSheathOnHip", sheathOnHip);
			ini.SetBoolValue("General", "bAllowLeftHand2H", allowLeftHand2H);
			ini.SetBoolValue("General", "bIedIntegration", iedIntegration);
			ini.SetBoolValue("General", "bDebugLogging", debugLogging);
			ini.SaveFile(kIniPath);
		}

		std::uint32_t toggleKey{ static_cast<std::uint32_t>(kDefaultKey) };
		std::uint32_t toggleDevice{ kDeviceKeyboard };
		bool          showNotification{ true };
		bool          rememberGrip{ true };
		bool          autoGripSwitch{ true };
		bool          sheathOnHip{ false };
		bool          allowLeftHand2H{ true };
		bool          iedIntegration{ true };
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
		std::atomic<std::int32_t> g_trackedTwoHandType{ 0 };
		std::atomic<std::int8_t> g_oarOneHandType{ 0 };
		std::atomic<float>      g_swingSpeedScale{ 1.0f };
		RE::FormID              g_leftTracked{ 0 };
		std::atomic<std::int8_t> g_leftOarOneHandType{ 0 };
		std::atomic<float>      g_leftSwingSpeedScale{ 1.0f };
		std::atomic<std::uint64_t> g_lastMenuLeftClickMs{ 0 };
		std::atomic<std::uint64_t> g_lastMenuRightClickMs{ 0 };
		thread_local bool g_inEquipObject{ false };
		thread_local bool g_inEquipSpell{ false };
		// Equipping a bow/crossbow: its WeapSoloEquip must reach the graph unmodified, or the old
		// melee locomotion stays active until the next MoveStart.
		thread_local bool g_inRangedEquip{ false };
		thread_local bool g_unequipTargetRight{ false };

		void ClearLeftTracked()
		{
			g_leftTracked = 0;
			g_leftOarOneHandType.store(0, std::memory_order_release);
			g_leftSwingSpeedScale.store(1.0f, std::memory_order_release);
		}
		std::atomic<std::uint64_t> g_sheathSeq{ 0 };
		std::atomic<std::uint64_t> g_leftSheathSeq{ 0 };
		std::atomic<std::uint64_t> g_boundSheatheDispelUntilMs{ 0 };
		void RestorePreservedLeftHand(RE::Actor* a_player, RE::FormID a_leftId);
		bool IsWeaponAttachedToHand(RE::Actor* a_actor, RE::TESObjectWEAP* a_weap);
		thread_local bool g_inLeftEquip{ false };
		std::atomic<std::uint64_t> g_allowTwoHandDrawUntilMs{ 0 };
		std::atomic<std::uint64_t> g_backDrawSeq{ 0 };
		std::atomic<std::uint64_t> g_backDrawWindowSeq{ 0 };
		std::atomic<std::uint64_t> g_pendingRevertSeq{ 0 };
		std::atomic<std::uint64_t> g_autoRevertSeq{ 0 };
		std::atomic<std::uint64_t> g_preserveLeftSeq{ 0 };
		std::atomic<bool>       g_revertingTo2H{ false };
		bool                    g_autoSwitched{ false };
		std::atomic<bool>       g_deferredAutoGrip{ false };
		std::atomic<std::uint64_t> g_deferredAutoGripSeq{ 0 };
		std::vector<RE::FormID> g_shiftedForms;
		std::unordered_set<RE::FormID> g_remembered1H;
		std::atomic<std::uint64_t> g_rememberSeq{ 0 };
		std::atomic<bool>       g_capturing{ false };
		std::atomic<std::uint64_t> g_captureIgnoreUntilMs{ 0 };
		bool                    g_inLeftUnequip{ false };

		using EquipObjectFn = void (*)(RE::ActorEquipManager*, RE::Actor*, RE::TESBoundObject*, RE::ExtraDataList*,
			std::uint32_t, const RE::BGSEquipSlot*, bool, bool, bool, bool);
		struct EquipSpellSlot
		{
			const RE::BGSEquipSlot* slot;
			bool                    unk;
		};
		using DoEquipSpellFn = void (*)(RE::ActorEquipManager*, RE::Actor*, RE::SpellItem*, const EquipSpellSlot*);

		EquipObjectFn  g_equipObject{};
		DoEquipSpellFn g_doEquipSpell{};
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

		std::atomic<std::uint32_t> g_pendingDelayedTasks{ 0 };

		void AddDelayedTask(int a_ms, std::function<void()> a_fn)
		{
			g_pendingDelayedTasks.fetch_add(1, std::memory_order_acq_rel);
			std::thread([a_ms, fn = std::move(a_fn)] {
				std::this_thread::sleep_for(std::chrono::milliseconds(a_ms));
				SKSE::GetTaskInterface()->AddTask([fn] {
					fn();
					g_pendingDelayedTasks.fetch_sub(1, std::memory_order_acq_rel);
				});
			}).detach();
		}

		RE::ExtraDataList* WornExtraForHand(RE::Actor* a_actor, RE::TESBoundObject* a_item, bool a_left)
		{
			if (!a_actor || !a_item) return nullptr;
			if (auto* entry = a_actor->GetEquippedEntryData(a_left);
				entry && entry->object == a_item && entry->extraLists) {
				for (auto* list : *entry->extraLists) {
					if (!list) continue;
					if (a_left ? list->HasType<RE::ExtraWornLeft>() : list->HasType<RE::ExtraWorn>()) {
						return list;
					}
				}
			}
			if (auto* changes = a_actor->GetInventoryChanges(); changes && changes->entryList) {
				for (auto* entry : *changes->entryList) {
					if (!entry || entry->object != a_item || !entry->extraLists) continue;
					for (auto* list : *entry->extraLists) {
						if (!list) continue;
						if (a_left ? list->HasType<RE::ExtraWornLeft>() : list->HasType<RE::ExtraWorn>()) {
							return list;
						}
					}
				}
			}
			return nullptr;
		}

		RE::ExtraDataList* WornExtra(RE::Actor* a_actor, RE::TESBoundObject* a_item)
		{
			if (auto* rightList = WornExtraForHand(a_actor, a_item, false)) {
				return rightList;
			}
			return WornExtraForHand(a_actor, a_item, true);
		}

		RE::ExtraDataList* FindUnwornExtra(RE::Actor* a_actor, RE::TESBoundObject* a_item)
		{
			if (!a_actor || !a_item) return nullptr;
			auto* changes = a_actor->GetInventoryChanges();
			if (!changes || !changes->entryList) return nullptr;
			for (auto* entry : *changes->entryList) {
				if (!entry || entry->object != a_item || !entry->extraLists) continue;
				for (auto* list : *entry->extraLists) {
					if (!list) continue;
					if (!list->HasType<RE::ExtraWorn>() && !list->HasType<RE::ExtraWornLeft>()) {
						return list;
					}
				}
			}
			return nullptr;
		}

		int InventoryItemCount(RE::Actor* a_actor, RE::TESBoundObject* a_item)
		{
			if (!a_actor || !a_item) return 0;
			auto counts = a_actor->GetInventoryCounts([a_item](RE::TESBoundObject& a_obj) {
				return &a_obj == a_item;
			});
			auto it = counts.find(a_item);
			return it != counts.end() ? it->second : 0;
		}

		enum class PlacementMode { StandaloneBack, StandaloneHip, IedManaged };

		PlacementMode GetPlacementMode() noexcept
		{
			if (IedCompat::IsDrawAnimIntegrationActive()) {
				return PlacementMode::IedManaged;
			}
			return Settings::Get().sheathOnHip ? PlacementMode::StandaloneHip : PlacementMode::StandaloneBack;
		}

		RE::WEAPON_TYPE OneHandAnimType(RE::TESObjectWEAP* a_weap, bool a_isLeft = false)
		{
			if (a_weap->IsTwoHandedSword()) {
				return RE::WEAPON_TYPE::kOneHandSword;
			}
			// When IED places this 2H axe/warhammer at the opposite hip (FSM), use 1H sword anim
			// type while 1H-gripped so draw/sheathe cross-draws from that hip (1hm_equip) instead
			// of same-side 1H axe/mace hip animations.
			if (GetPlacementMode() == PlacementMode::IedManaged &&
				IedCompat::IsWeaponAtHip(RE::PlayerCharacter::GetSingleton(), a_weap, a_isLeft)) {
				return RE::WEAPON_TYPE::kOneHandSword;
			}
			return a_weap->HasKeywordString("WeapTypeWarhammer")
				? RE::WEAPON_TYPE::kOneHandMace
				: RE::WEAPON_TYPE::kOneHandAxe;
		}

		bool IsSwitchableTwoHand(RE::TESObjectWEAP* a_weap)
		{
			return a_weap && g_slots.both &&
			       (a_weap->IsTwoHandedSword() || a_weap->IsTwoHandedAxe()) &&
			       a_weap->GetEquipSlot() == g_slots.both;
		}

		bool IsSpellBoundWeapon(const RE::SpellItem* a_spell)
		{
			if (!a_spell) return false;
			for (const auto* eff : a_spell->effects) {
				if (eff && eff->baseEffect &&
					eff->baseEffect->GetArchetype() == RE::EffectArchetypes::ArchetypeID::kBoundWeapon) {
					return true;
				}
			}
			return false;
		}

		bool IsAutoLeftEquipObject(RE::TESBoundObject* a_object, const RE::BGSEquipSlot* a_slot)
		{
			if (!a_object || !g_slots.ready()) return false;
			if (a_object->As<RE::TESObjectLIGH>()) return true;
			if (auto* armor = a_object->As<RE::TESObjectARMO>()) {
				return armor->HasPartOf(RE::BIPED_MODEL::BipedObjectSlot::kShield);
			}
			if (auto* weap = a_object->As<RE::TESObjectWEAP>()) {
				const bool isLeftSlot = a_slot && a_slot->GetFormID() == g_slots.left->GetFormID();
				if (!isLeftSlot) return false;
				if (weap->IsBow() || weap->IsCrossbow()) {
					return false;
				}
				if (weap->IsTwoHandedSword() || weap->IsTwoHandedAxe() ||
					weap->GetEquipSlot() == g_slots.both) {
					return !weap->IsBound() && IsSwitchableTwoHand(weap);
				}
				return true;
			}
			return false;
		}

		bool HasValidLeftHandItem(RE::Actor* a_actor, const RE::TESForm* a_exclude, bool a_forBoundSummon = false)
		{
			if (!a_actor || !g_slots.ready()) return false;
			RE::TESForm* leftObj = a_actor->GetEquippedObject(true);
			const bool isTrackedLeft = leftObj && g_leftTracked && leftObj->GetFormID() == g_leftTracked;
			if (!leftObj || (leftObj == a_exclude && !isTrackedLeft)) {
				leftObj = a_actor->GetActorRuntimeData().selectedSpells[RE::Actor::SlotTypes::kLeftHand];
			}
			if (!leftObj || (leftObj == a_exclude && !isTrackedLeft)) return false;
			if (leftObj->As<RE::TESObjectLIGH>()) return true;
			if (auto* armor = leftObj->As<RE::TESObjectARMO>()) {
				return armor->HasPartOf(RE::BIPED_MODEL::BipedObjectSlot::kShield);
			}
			if (auto* spell = leftObj->As<RE::SpellItem>()) {
				if (spell->GetEquipSlot() == g_slots.both) return false;
				if (a_forBoundSummon && IsSpellBoundWeapon(spell)) return false;
				return true;
			}
			if (auto* weap = leftObj->As<RE::TESObjectWEAP>()) {
				if (g_leftTracked && weap->GetFormID() == g_leftTracked) {
					return true;
				}
				return !weap->IsTwoHandedSword() && !weap->IsTwoHandedAxe() &&
				       !weap->IsBow() && !weap->IsCrossbow() &&
				       weap->GetEquipSlot() != g_slots.both;
			}
			return false;
		}

		bool IsLeftHandEmpty(RE::Actor* a_actor, const RE::TESForm* a_rightWeap)
		{
			if (!a_actor) return true;
			const auto* leftObj = a_actor->GetEquippedObject(true);
			const auto* leftSpell = a_actor->GetActorRuntimeData().selectedSpells[RE::Actor::SlotTypes::kLeftHand];
			const bool hasLeftObj = leftObj && (leftObj != a_rightWeap || (g_leftTracked && leftObj->GetFormID() == g_leftTracked));
			return !hasLeftObj && (!leftSpell || leftSpell == a_rightWeap);
		}

		bool IsNonShieldArmor(RE::TESForm* a_form)
		{
			if (!a_form) return false;
			if (auto* armor = a_form->As<RE::TESObjectARMO>()) {
				return !armor->HasPartOf(RE::BIPED_MODEL::BipedObjectSlot::kShield);
			}
			return false;
		}

		// Skyrim caches each equipped item's BGSEquipSlot* in AIProcess::equippedForms (per-actor).
		// We never mutate TESObjectWEAP::weaponData.animationType or leave TESObjectWEAP::equipSlot
		// changed, so NPCs sharing the same base weapon form are completely unaffected.
		struct ScopedRightHandSlot
		{
			RE::TESObjectWEAP* weap{ nullptr };
			RE::BGSEquipSlot*  savedSlot{ nullptr };
			RE::WEAPON_TYPE    savedAnim{};
			bool               changedAnim{ false };

			ScopedRightHandSlot(RE::TESObjectWEAP* a_weap, RE::BGSEquipSlot* a_right, bool a_changeAnim = true) : weap(a_weap)
			{
				if (weap && a_right) {
					if (weap->GetEquipSlot() != a_right) {
						savedSlot = weap->GetEquipSlot();
						weap->SetEquipSlot(a_right);
					}
					if (a_changeAnim) {
						savedAnim = weap->weaponData.animationType.get();
						const auto oneHand = OneHandAnimType(weap, a_right == g_slots.left);
						if (savedAnim != oneHand) {
							weap->weaponData.animationType = oneHand;
							changedAnim = true;
						}
					}
				}
			}

			~ScopedRightHandSlot()
			{
				if (weap) {
					if (changedAnim) {
						weap->weaponData.animationType = savedAnim;
					}
					if (savedSlot) {
						weap->SetEquipSlot(savedSlot);
					}
				}
			}

			ScopedRightHandSlot(const ScopedRightHandSlot&) = delete;
			ScopedRightHandSlot& operator=(const ScopedRightHandSlot&) = delete;
		};

		void ShiftProcessEquipSlots(RE::Actor* a_player, RE::TESForm* a_weap, RE::BGSEquipSlot* a_targetSlot)
		{
			if (!a_player || !a_targetSlot) return;
			if (auto* process = a_player->GetActorRuntimeData().currentProcess) {
				for (auto& eq : process->equippedForms) {
					if (!eq.object) continue;
					if (g_slots.left && eq.slot == g_slots.left) continue;
					if (eq.object == a_weap || (g_slots.both && eq.slot == g_slots.both)) {
						eq.slot = a_targetSlot;
						if (std::find(g_shiftedForms.begin(), g_shiftedForms.end(), eq.object->GetFormID()) == g_shiftedForms.end()) {
							g_shiftedForms.push_back(eq.object->GetFormID());
						}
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
					if (g_slots.left && eq.slot == g_slots.left) continue;
					const auto fid = eq.object->GetFormID();
					if (eq.object == a_weap ||
						std::find(g_shiftedForms.begin(), g_shiftedForms.end(), fid) != g_shiftedForms.end()) {
						eq.slot = g_slots.both;
					}
				}
			}
			g_shiftedForms.clear();
		}

		float OneHandSpeedScale(RE::TESObjectWEAP* a_weap)
		{
			if (!a_weap) return 1.0f;
			return a_weap->IsTwoHandedSword() ? 0.70f : 0.65f;
		}

		using StandalonePlacement::AttachHipWeaponToHand;
		using StandalonePlacement::MoveSheathedWeaponNode;

		bool IsHipSheatheActive() noexcept
		{
			return GetPlacementMode() == PlacementMode::StandaloneHip;
		}

		bool HasTrackedRightPlacement(RE::FormID a_id)
		{
			return g_tracked == a_id || (Settings::Get().rememberGrip && g_remembered1H.contains(a_id));
		}

		bool NeedsSheathPlacement(PlacementMode a_mode, bool a_isLeft)
		{
			if (a_mode == PlacementMode::IedManaged) {
				// Without SDS's player 2H nodes, supply the left carrier that IED positions.
				return a_isLeft && !IedCompat::HasSds2HLeftEnabled();
			}
			return a_isLeft || a_mode == PlacementMode::StandaloneHip;
		}

		std::atomic<std::uint64_t>& SheathSequence(bool a_isLeft)
		{
			return a_isLeft ? g_leftSheathSeq : g_sheathSeq;
		}

		void TryPlaceSheathedWeapon(RE::FormID a_id, bool a_isLeft, PlacementMode a_mode,
			std::uint64_t a_seq, int a_retriesLeft)
		{
			if (SheathSequence(a_isLeft).load() != a_seq || GetPlacementMode() != a_mode) return;
			if (a_isLeft ? g_leftTracked != a_id : !HasTrackedRightPlacement(a_id)) return;
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* weap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(a_id);
			if (!player || !weap || weap->IsBound() || player->GetEquippedObject(a_isLeft) != weap) return;
			const auto ws = player->AsActorState()->GetWeaponState();
			if (ws == RE::WEAPON_STATE::kDrawn || ws == RE::WEAPON_STATE::kDrawing || ws == RE::WEAPON_STATE::kWantToDraw) return;
			if (MoveSheathedWeaponNode(player, weap, a_mode == PlacementMode::StandaloneHip, a_isLeft)) return;
			if (a_retriesLeft > 0) {
				AddDelayedTask(10, [a_id, a_isLeft, a_mode, a_seq, next = a_retriesLeft - 1] {
					TryPlaceSheathedWeapon(a_id, a_isLeft, a_mode, a_seq, next);
				});
			}
		}

		void ScheduleSheathPlacement(RE::FormID a_id, bool a_isLeft, int a_delayMs = 0)
		{
			const auto mode = GetPlacementMode();
			const auto seq = ++SheathSequence(a_isLeft);
			if (!NeedsSheathPlacement(mode, a_isLeft)) return;
			auto place = [a_id, a_isLeft, mode, seq] { TryPlaceSheathedWeapon(a_id, a_isLeft, mode, seq, 30); };
			if (a_delayMs > 0) {
				AddDelayedTask(a_delayMs, std::move(place));
			} else {
				SKSE::GetTaskInterface()->AddTask(std::move(place));
			}
		}

		void RepairDrawAttachment(RE::Actor* a_actor, RE::TESObjectWEAP* a_weap, bool a_isLeft)
		{
			// A left 2H can still be stranded on its carrier after the engine draw event.
			// The repair only touches a model that hasn't reached the hand already.
			if (a_isLeft || GetPlacementMode() != PlacementMode::IedManaged) {
				AttachHipWeaponToHand(a_actor, a_weap, a_isLeft);
			}
		}

		void ScheduleDrawAttachment(RE::FormID a_id, bool a_isLeft)
		{
			if (!a_isLeft && GetPlacementMode() == PlacementMode::IedManaged) return;
			const auto seq = ++SheathSequence(a_isLeft);
			SKSE::GetTaskInterface()->AddTask([a_id, a_isLeft, seq] {
				if (SheathSequence(a_isLeft).load() != seq) return;
				auto* player = RE::PlayerCharacter::GetSingleton();
				auto* weap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(a_id);
				if (player && weap && player->GetEquippedObject(a_isLeft) == weap) {
					const auto state = player->AsActorState()->GetWeaponState();
					if (state == RE::WEAPON_STATE::kDrawn || state == RE::WEAPON_STATE::kDrawing) {
						RepairDrawAttachment(player, weap, a_isLeft);
					}
				}
			});
		}

		bool HasMismatchedGripStateMachine(RE::Actor* a_player, std::int32_t a_desiredMode)
		{
			RE::BSTSmartPointer<RE::BSAnimationGraphManager> mgr;
			if (!a_player || !a_player->GetAnimationGraphManager(mgr) || !mgr) {
				return false;
			}
			for (std::uint32_t g = 0; g < mgr->graphs.size(); ++g) {
				auto* graph = mgr->graphs[g].get();
				if (!graph || !graph->behaviorGraph || !graph->behaviorGraph->activeNodes) {
					continue;
				}
				for (int i = 0; i < graph->behaviorGraph->activeNodes->size(); ++i) {
					auto& ni = (*graph->behaviorGraph->activeNodes)[i];
					auto* node = ni.nodeClone ? ni.nodeClone : ni.nodeTemplate;
					if (auto* sm = skyrim_cast<RE::hkbStateMachine*>(node)) {
						if (sm->isActive && sm->name.c_str() && std::strstr(sm->name.c_str(), "GS_") &&
							sm->currentStateID != a_desiredMode) {
							return true;
						}
					}
				}
			}
			return false;
		}

		void ReassertOneHandGraph(RE::Actor* a_player, RE::TESObjectWEAP* a_weap, bool a_notify = false);
		bool HasMismatchedLocomotionClips(RE::Actor* a_player, bool a_expectOneHand)
		{
			RE::BSTSmartPointer<RE::BSAnimationGraphManager> mgr;
			if (!a_player || !a_player->GetAnimationGraphManager(mgr) || !mgr || mgr->graphs.empty()) {
				return false;
			}
			auto* graph = mgr->graphs[0].get();
			if (!graph || !graph->behaviorGraph || !graph->behaviorGraph->activeNodes) {
				return false;
			}
			for (int i = 0; i < graph->behaviorGraph->activeNodes->size(); ++i) {
				auto& ni = (*graph->behaviorGraph->activeNodes)[i];
				auto* node = ni.nodeClone ? ni.nodeClone : ni.nodeTemplate;
				auto* clip = skyrim_cast<RE::hkbClipGenerator*>(node);
				if (!clip || !clip->animationName.c_str()) {
					continue;
				}
				std::string name(clip->animationName.c_str());
				for (auto& c : name) {
					c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
				}
				if (name.find("_equip") != std::string::npos || name.find("_unequip") != std::string::npos) {
					continue;
				}
				if (a_expectOneHand) {
					if (name.find("2hm_") != std::string::npos ||
						name.find("2hw_") != std::string::npos ||
						name.find("2hc_") != std::string::npos) {
						return true;
					}
				} else {
					if (name.find("1hm_walk") != std::string::npos ||
						name.find("1hm_run") != std::string::npos) {
						return true;
					}
				}
			}
			return false;
		}
		bool HasExpectedLocomotionClips(RE::Actor* a_player, bool a_expectOneHand)
		{
			RE::BSTSmartPointer<RE::BSAnimationGraphManager> mgr;
			if (!a_player || !a_player->GetAnimationGraphManager(mgr) || !mgr || mgr->graphs.empty()) {
				return false;
			}
			auto* graph = mgr->graphs[0].get();
			if (!graph || !graph->behaviorGraph || !graph->behaviorGraph->activeNodes) {
				return false;
			}
			for (int i = 0; i < graph->behaviorGraph->activeNodes->size(); ++i) {
				auto& ni = (*graph->behaviorGraph->activeNodes)[i];
				auto* node = ni.nodeClone ? ni.nodeClone : ni.nodeTemplate;
				auto* clip = skyrim_cast<RE::hkbClipGenerator*>(node);
				if (!clip || !clip->animationName.c_str()) {
					continue;
				}
				std::string name(clip->animationName.c_str());
				for (auto& c : name) {
					c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
				}
				if (a_expectOneHand) {
					if (name.find("1hm_walk") != std::string::npos ||
						name.find("1hm_run") != std::string::npos) {
						return true;
					}
				} else {
					if (name.find("2hm_walk") != std::string::npos ||
						name.find("2hm_run") != std::string::npos ||
						name.find("2hw_walk") != std::string::npos ||
						name.find("2hw_run") != std::string::npos) {
						return true;
					}
				}
			}
			return false;
		}
		template <class Match>
		bool HasActiveClip(RE::Actor* a_player, Match a_match, bool a_thirdPersonOnly = false)
		{
			RE::BSTSmartPointer<RE::BSAnimationGraphManager> mgr;
			if (!a_player || !a_player->GetAnimationGraphManager(mgr) || !mgr || mgr->graphs.empty()) {
				return false;
			}
			const auto count = a_thirdPersonOnly ? 1u : mgr->graphs.size();
			for (std::uint32_t g = 0; g < count; ++g) {
				auto* graph = mgr->graphs[g].get();
				if (!graph || !graph->behaviorGraph || !graph->behaviorGraph->activeNodes) {
					continue;
				}
				for (int i = 0; i < graph->behaviorGraph->activeNodes->size(); ++i) {
					auto& ni = (*graph->behaviorGraph->activeNodes)[i];
					auto* node = ni.nodeClone ? ni.nodeClone : ni.nodeTemplate;
					auto* clip = skyrim_cast<RE::hkbClipGenerator*>(node);
					if (clip && clip->animationName.c_str() && a_match(clip->animationName.c_str())) {
						return true;
					}
				}
			}
			return false;
		}

		bool HasActiveEquipClip(RE::Actor* a_player, bool a_twoHandOnly = false, bool a_weaponOnly = false,
			bool a_thirdPersonOnly = false)
		{
			return HasActiveClip(a_player, [=](const char* a_name) {
				std::string name(a_name);
				for (auto& c : name) {
					c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
				}
				if (a_twoHandOnly) {
					return name.find("2hc_equip") != std::string::npos ||
						name.find("2hw_equip") != std::string::npos ||
						name.find("2hm_equip") != std::string::npos;
				}
				if (a_weaponOnly) {
					return name.find("hm_equip") != std::string::npos ||
						name.find("hw_equip") != std::string::npos ||
						name.find("hc_equip") != std::string::npos ||
						name.find("axe_equip") != std::string::npos ||
						name.find("mac_equip") != std::string::npos ||
						name.find("dag_equip") != std::string::npos;
				}
				return name.find("equip") != std::string::npos;
			}, a_thirdPersonOnly);
		}

		bool ContainsCaseInsensitive(const char* a_haystack, const char* a_needle)
		{
			if (!a_haystack || !a_needle || !*a_needle) return false;
			for (const char* h = a_haystack; *h; ++h) {
				const char* p = h;
				const char* q = a_needle;
				while (*p && *q && std::tolower(static_cast<unsigned char>(*p)) == std::tolower(static_cast<unsigned char>(*q))) {
					++p;
					++q;
				}
				if (!*q) return true;
			}
			return false;
		}

		bool HasActiveWeaponTransitionClip(RE::Actor* a_player, bool a_thirdPersonOnly)
		{
			return HasActiveClip(a_player, [](const char* a_name) {
				return ContainsCaseInsensitive(a_name, "_equip") || ContainsCaseInsensitive(a_name, "_unequip");
			}, a_thirdPersonOnly);
		}


		std::atomic<std::uint64_t> g_suppressMoveStartUntilMs{ 0 };
		std::atomic<std::uint64_t> g_pendingSheatheUntilMs{ 0 };
		std::atomic<std::uint64_t> g_nativeSheatheSeq{ 0 };

		void ScheduleLocomotionRefresh(RE::FormID a_weapId, bool a_expectOneHand, int a_delayMs = 50,
			bool a_allowDrawing = false, bool a_preserveAttack = false, bool a_allowForceEquip = true)
		{
			static std::atomic<std::uint64_t> locoRefreshSeq{ 0 };
			const auto seq = ++locoRefreshSeq;
			auto finish = []() {};
			auto step = std::make_shared<std::function<void(int)>>();
			*step = [a_weapId, a_expectOneHand, a_allowDrawing, a_preserveAttack, a_allowForceEquip, seq, step, finish,
				     triedSoftRestart = false, attackWaitsLeft = 20](int retriesLeft) mutable {
				if (locoRefreshSeq.load(std::memory_order_acquire) != seq) {
					return;
				}
				auto* p = RE::PlayerCharacter::GetSingleton();
				auto* w = RE::TESForm::LookupByID<RE::TESObjectWEAP>(a_weapId);
				if (!p || !w || p->GetEquippedObject(false) != w) {
					finish();
					return;
				}
				if (a_expectOneHand ? (g_tracked != a_weapId) : (g_tracked != 0)) {
					finish();
					return;
				}
				const auto ws = p->AsActorState()->GetWeaponState();
				if (ws != RE::WEAPON_STATE::kDrawn && !(a_allowDrawing && ws == RE::WEAPON_STATE::kDrawing)) {
					finish();
					return;
				}
				if (a_expectOneHand && g_allowTwoHandDrawUntilMs.load(std::memory_order_acquire) != 0) {
					finish();
					return;
				}
				float speed = 0.0f;
				p->GetGraphVariableFloat("Speed", speed);
				if (speed <= 20.0f) {
					finish();
					return;
				}
				const std::int32_t desiredMode = a_expectOneHand ? 1 : 0;
				const bool smBad = HasMismatchedGripStateMachine(p, desiredMode);
				const bool clipBad = HasMismatchedLocomotionClips(p, a_expectOneHand);
				if (!smBad && !clipBad) {
					finish();
					return;
				}
				if (a_preserveAttack && p->AsActorState()->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone) {
					// A single power attack can outlast the normal locomotion repair budget.
					if (attackWaitsLeft-- > 0) {
						AddDelayedTask(250, [step, retriesLeft] { (*step)(retriesLeft); });
					} else {
						finish();
					}
					return;
				}
				if (a_expectOneHand) {
					ReassertOneHandGraph(p, w, false);
				}
				if (smBad && !(a_allowDrawing && clipBad && retriesLeft <= 6)) {
					const char* dirEvt = a_expectOneHand ? "GripSwitchTo1H" : "GripSwitchTo2H";
					p->NotifyAnimationGraph(dirEvt);
					Diag::Trace("loco-refresh: sent {} (mode={}, rem={})", dirEvt, desiredMode, retriesLeft);
					if (retriesLeft > 0) {
						// Wait past the 0.15s GS_BlendTransition before re-checking clips
						// so we do not fire MoveStop while the blend is still fading out.
						AddDelayedTask(180, [step, retriesLeft] { (*step)(retriesLeft - 1); });
					} else {
						finish();
					}
				} else if (clipBad) {
					if (!smBad && HasExpectedLocomotionClips(p, a_expectOneHand) && retriesLeft > 3) {
						// Target locomotion clip is already active; old clip is just finishing
						// its 0.15s fade-out. Let it finish instead of interrupting stride with MoveStop.
						AddDelayedTask(120, [step, retriesLeft] { (*step)(retriesLeft - 1); });
						return;
					}
					p->NotifyAnimationGraph(a_expectOneHand ? "GripSwitchTo1H" : "GripSwitchTo2H");
					// A locomotion-only restart can select the right stance without replaying draw.
					const bool softRestart = !a_allowForceEquip || (a_preserveAttack && !std::exchange(triedSoftRestart, true));
					if (!a_expectOneHand && !softRestart) {
						p->NotifyAnimationGraph("WeapOutLeftReplaceForceEquip");
					}
					const auto holdMs = softRestart ? 40 : 220;
					g_suppressMoveStartUntilMs.store(::GetTickCount64() + holdMs, std::memory_order_release);
					p->NotifyAnimationGraph("MoveStop");
					Diag::Trace("loco-refresh: MoveStop + {}ms MoveStart hold for {:08X} (expect1H={}, rem={})",
						holdMs, a_weapId, a_expectOneHand, retriesLeft);
					AddDelayedTask(holdMs, [a_weapId, a_expectOneHand, a_preserveAttack, seq, step, finish, retriesLeft] {
						g_suppressMoveStartUntilMs.store(0, std::memory_order_release);
						auto* pl = RE::PlayerCharacter::GetSingleton();
						auto* wp = RE::TESForm::LookupByID<RE::TESObjectWEAP>(a_weapId);
						if (!pl || !wp || pl->GetEquippedObject(false) != wp) {
							finish();
							return;
						}
						if (a_expectOneHand ? (g_tracked != a_weapId) : (g_tracked != 0)) {
							finish();
							return;
						}
						float sp = 0.0f;
						pl->GetGraphVariableFloat("Speed", sp);
						const auto wsResume = pl->AsActorState()->GetWeaponState();
						if (sp > 20.0f && (wsResume == RE::WEAPON_STATE::kDrawn || wsResume == RE::WEAPON_STATE::kDrawing)) {
							pl->NotifyAnimationGraph("MoveStart");
							if (!a_preserveAttack || pl->AsActorState()->GetAttackState() == RE::ATTACK_STATE_ENUM::kNone) {
								pl->NotifyAnimationGraph(a_expectOneHand ? "GripSwitchTo1H" : "GripSwitchTo2H");
							}
						}
						if (retriesLeft > 1 && locoRefreshSeq.load(std::memory_order_acquire) == seq) {
							AddDelayedTask(120, [step, retriesLeft] { (*step)(retriesLeft - 2); });
						} else {
							finish();
						}
					});
				} else {
					finish();
				}
			};
			AddDelayedTask(a_delayMs, [step] { (*step)(8); });
		}

		// A bow/crossbow drawn while running keeps the previous 2H run clip until the next MoveStart;
		// restart locomotion once after its weaponDraw so the ranged locomotion is selected.
		void ScheduleRangedLocomotionRefresh(RE::FormID a_weapId)
		{
			static std::atomic<std::uint64_t> rangedRefreshSeq{ 0 };
			const auto seq = ++rangedRefreshSeq;
			auto step = std::make_shared<std::function<void(int)>>();
			*step = [a_weapId, seq, step](int retriesLeft) {
				auto* p = RE::PlayerCharacter::GetSingleton();
				auto* w = RE::TESForm::LookupByID<RE::TESObjectWEAP>(a_weapId);
				if (rangedRefreshSeq.load(std::memory_order_acquire) != seq || !p || !w ||
					p->GetEquippedObject(false) != w) {
					return;
				}
				const auto ws = p->AsActorState()->GetWeaponState();
				if (ws == RE::WEAPON_STATE::kWantToDraw || ws == RE::WEAPON_STATE::kDrawing) {
					if (retriesLeft > 0) {
						AddDelayedTask(60, [step, retriesLeft] { (*step)(retriesLeft - 1); });
					}
					return;
				}
				float speed = 0.0f;
				p->GetGraphVariableFloat("Speed", speed);
				if (ws != RE::WEAPON_STATE::kDrawn || speed <= 20.0f || !HasMismatchedLocomotionClips(p, true)) {
					return;
				}
				g_suppressMoveStartUntilMs.store(::GetTickCount64() + 220, std::memory_order_release);
				p->NotifyAnimationGraph("MoveStop");
				Diag::Trace("loco-refresh: ranged {:08X} '{}' kept 2H run clip, MoveStop + 220ms MoveStart",
					a_weapId, w->GetName());
				AddDelayedTask(220, [a_weapId, seq] {
					g_suppressMoveStartUntilMs.store(0, std::memory_order_release);
					auto* pl = RE::PlayerCharacter::GetSingleton();
					auto* wp = RE::TESForm::LookupByID<RE::TESObjectWEAP>(a_weapId);
					if (rangedRefreshSeq.load(std::memory_order_acquire) != seq || !pl || !wp ||
						pl->GetEquippedObject(false) != wp) {
						return;
					}
					float sp = 0.0f;
					pl->GetGraphVariableFloat("Speed", sp);
					if (sp > 20.0f && pl->AsActorState()->GetWeaponState() == RE::WEAPON_STATE::kDrawn) {
						pl->NotifyAnimationGraph("MoveStart");
					}
				});
			};
			AddDelayedTask(60, [step] { (*step)(20); });
		}

		void ReassertOneHandGraph(RE::Actor* a_player, RE::TESObjectWEAP* a_weap, bool a_notify)
		{
			if (!a_player || !a_weap || !g_tracked || a_weap->GetFormID() != g_tracked ||
				g_revertingTo2H.load(std::memory_order_acquire)) return;
			if (a_player->GetEquippedObject(false) != a_weap) return;
			const auto ws = a_player->AsActorState()->GetWeaponState();
			if (ws == RE::WEAPON_STATE::kSheathed ||
				ws == RE::WEAPON_STATE::kWantToSheathe ||
				ws == RE::WEAPON_STATE::kSheathing) {
				return;
			}
			// A 2H back-draw is pending (direct 1H equip while drawn, sheathOnHip off): forcing mode=1 now
			// would turn it into a 1H hip-draw. scheduleBackDrawRestore reasserts after weaponDraw.
			if (const auto until = g_allowTwoHandDrawUntilMs.load(std::memory_order_acquire);
				until != 0 && ::GetTickCount64() < until) {
				return;
			}

			ShiftProcessEquipSlots(a_player, a_weap, g_slots.right);
			if (auto* process = a_player->GetActorRuntimeData().currentProcess) {
				process->equippedObjects[RE::AIProcess::Hands::kRight] = a_weap;
				if (process->equippedObjects[RE::AIProcess::Hands::kLeft] == a_weap &&
					g_leftTracked != a_weap->GetFormID()) {
					process->equippedObjects[RE::AIProcess::Hands::kLeft] = nullptr;
				}
			}
			const auto oneHandInt = static_cast<std::int32_t>(OneHandAnimType(a_weap));
			a_player->SetGraphVariableInt("iGripSwitchMode", 1);
			a_player->SetGraphVariableInt("iRightHandType", oneHandInt);
			a_player->SetGraphVariableInt("iRightHandEquipped", oneHandInt);
			if (g_leftTracked == a_weap->GetFormID() && a_player->GetEquippedObject(true) == a_weap) {
				const auto leftType = static_cast<std::int32_t>(OneHandAnimType(a_weap, true));
				a_player->SetGraphVariableInt("iLeftHandType", leftType);
				a_player->SetGraphVariableInt("iLeftHandEquipped", leftType);
			}
			if (a_notify && ws == RE::WEAPON_STATE::kDrawn) {
				a_player->NotifyAnimationGraph("GripSwitchTo1H");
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

		void ClearGripQuiet(RE::Actor* a_player, RE::TESObjectWEAP* a_weap, const char* a_reason)
		{
			const auto id = g_tracked ? std::exchange(g_tracked, 0u) : g_armed.load();
			g_armed.store(0);
			g_autoSwitched = false;
			g_deferredAutoGrip.store(false, std::memory_order_release);
			++g_deferredAutoGripSeq;
			g_revertingTo2H.store(false, std::memory_order_release);
			g_allowTwoHandDrawUntilMs.store(0, std::memory_order_release);
			++g_autoRevertSeq;
			g_oarOneHandType.store(0, std::memory_order_release);
			g_trackedTwoHandType.store(0, std::memory_order_release);
			g_swingSpeedScale.store(1.0f, std::memory_order_release);
			++g_sheathSeq;
			auto* prevWeap = a_weap ? a_weap : (id ? RE::TESForm::LookupByID<RE::TESObjectWEAP>(id) : nullptr);
			RestoreProcessEquipSlots(a_player, prevWeap);
			if (a_player) {
				a_player->SetGraphVariableInt("iGripSwitchMode", 0);
				if (prevWeap && a_player->GetEquippedObject(false) == prevWeap) {
					if (auto* process = a_player->GetActorRuntimeData().currentProcess) {
						auto& leftObj = process->equippedObjects[RE::AIProcess::Hands::kLeft];
						if (!leftObj || leftObj == prevWeap) {
							leftObj = prevWeap;
						}
					}
				}
				Diag::Trace("clear grip quiet ({})", a_reason);
			}
		}

		void ResetGripForSwitch(RE::Actor* a_player, const char* a_reason)
		{
			const auto id = g_tracked ? std::exchange(g_tracked, 0u) : g_armed.load();
			g_armed.store(0);
			g_autoSwitched = false;
			g_deferredAutoGrip.store(false, std::memory_order_release);
			++g_deferredAutoGripSeq;
			g_revertingTo2H.store(false, std::memory_order_release);
			g_allowTwoHandDrawUntilMs.store(0, std::memory_order_release);
			++g_autoRevertSeq;
			g_oarOneHandType.store(0, std::memory_order_release);
			g_trackedTwoHandType.store(0, std::memory_order_release);
			g_swingSpeedScale.store(1.0f, std::memory_order_release);
			++g_sheathSeq;
			auto* prevWeap = id ? RE::TESForm::LookupByID<RE::TESObjectWEAP>(id) : nullptr;
			RestoreProcessEquipSlots(a_player, prevWeap);
			if (a_player) {
				a_player->SetGraphVariableInt("iGripSwitchMode", 0);
				auto* rightNow = a_player->GetEquippedObject(false);
				const auto ws = a_player->AsActorState()->GetWeaponState();
				const bool sheathed = ws == RE::WEAPON_STATE::kSheathed ||
				                      ws == RE::WEAPON_STATE::kWantToSheathe ||
				                      ws == RE::WEAPON_STATE::kSheathing;
				if (prevWeap && rightNow == prevWeap) {
					const auto twoHand = static_cast<std::int32_t>(prevWeap->weaponData.animationType.get());
					bool hasOtherLeft = false;
					if (auto* process = a_player->GetActorRuntimeData().currentProcess) {
						auto& leftObj = process->equippedObjects[RE::AIProcess::Hands::kLeft];
						if (!leftObj || (leftObj == prevWeap && g_leftTracked != prevWeap->GetFormID())) {
							leftObj = prevWeap;
						} else {
							hasOtherLeft = true;
						}
					}
					a_player->SetGraphVariableInt("iRightHandType", twoHand);
					a_player->SetGraphVariableInt("iRightHandEquipped", twoHand);
					if (!hasOtherLeft) {
						a_player->SetGraphVariableInt("iLeftHandType", twoHand);
						a_player->SetGraphVariableInt("iLeftHandEquipped", twoHand);
					}
					if (GetPlacementMode() != PlacementMode::IedManaged) {
						MoveSheathedWeaponNode(a_player, prevWeap, false);
					}
				} else if (!rightNow) {
					a_player->SetGraphVariableInt("iRightHandType", 0);
					a_player->SetGraphVariableInt("iRightHandEquipped", 0);
				}
				if (!sheathed) {
					a_player->NotifyAnimationGraph("GripSwitchTo2H");
				}
			}
		}

		bool Revert(const char* a_reason, bool a_preserveAttack, bool a_manual)
		{
			if (!g_tracked) {
				RestoreProcessEquipSlots(RE::PlayerCharacter::GetSingleton(), nullptr);
				return false;
			}

			auto* player = RE::PlayerCharacter::GetSingleton();
			const auto id = std::exchange(g_tracked, 0u);
			g_autoSwitched = false;
			g_deferredAutoGrip.store(false, std::memory_order_release);
			++g_deferredAutoGripSeq;
			g_revertingTo2H.store(false, std::memory_order_release);
			g_allowTwoHandDrawUntilMs.store(0, std::memory_order_release);
			++g_autoRevertSeq;
			g_oarOneHandType.store(0, std::memory_order_release);
			g_swingSpeedScale.store(1.0f, std::memory_order_release);
			++g_sheathSeq;
			auto* weap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(id);

			RestoreProcessEquipSlots(player, weap);
			if (!player || !weap) {
				return false;
			}
			player->SetGraphVariableInt("iGripSwitchMode", 0);
			if (player->GetEquippedObject(false) == weap) {
				if (auto* leftObj = player->GetEquippedObject(true);
					leftObj && (leftObj != weap || g_leftTracked == weap->GetFormID()) && g_slots.ready()) {
					if (auto* spell = leftObj->As<RE::SpellItem>()) {
						RE::ActorEquipManager::GetSingleton()->UnequipObject(
							player, spell, nullptr, 1, g_slots.left, true, true, false, false);
						player->DeselectSpell(spell);
						player->SetGraphVariableBool("bMLh_Ready", false);
					} else if (auto* bound = leftObj->As<RE::TESBoundObject>()) {
						auto* leftExtra = (bound == weap) ? WornExtraForHand(player, bound, true) : WornExtra(player, bound);
						const bool isTorchOrShield = bound->As<RE::TESObjectLIGH>() != nullptr ||
						                             bound->As<RE::TESObjectARMO>() != nullptr;
						Diag::Trace("grip off: unequipping left-hand '{}' ({:08X}, extra={})",
							bound->GetName(), bound->GetFormID(), static_cast<const void*>(leftExtra));
						RE::ActorEquipManager::GetSingleton()->UnequipObject(
							player, bound, leftExtra, 1, isTorchOrShield ? nullptr : g_slots.left, true, true, false, false);
					}
				}
				if (auto* leftMagic = player->GetActorRuntimeData().selectedSpells[RE::Actor::SlotTypes::kLeftHand]) {
					if (auto* spell = leftMagic->As<RE::SpellItem>()) {
						player->DeselectSpell(spell);
					}
				}
				player->SetGraphVariableBool("bMLh_Ready", false);
				player->SetGraphVariableInt("iMagicEquipped", 0);
				if (auto* process = player->GetActorRuntimeData().currentProcess) {
					process->equippedObjects[RE::AIProcess::Hands::kRight] = weap;
					process->equippedObjects[RE::AIProcess::Hands::kLeft] = weap;
				}
				const auto twoHand = static_cast<std::int32_t>(weap->weaponData.animationType.get());
				player->SetGraphVariableInt("iRightHandType", twoHand);
				player->SetGraphVariableInt("iLeftHandType", twoHand);
				const auto ws = player->AsActorState()->GetWeaponState();
				const bool sheathed = ws == RE::WEAPON_STATE::kSheathed ||
				                      ws == RE::WEAPON_STATE::kWantToSheathe ||
				                      ws == RE::WEAPON_STATE::kSheathing;
				// Restore the next draw's type without marking a stowed weapon as drawn.
				if (!sheathed) {
					player->SetGraphVariableInt("iRightHandEquipped", twoHand);
					player->SetGraphVariableInt("iLeftHandEquipped", twoHand);
				}
				if (GetPlacementMode() != PlacementMode::IedManaged) {
					MoveSheathedWeaponNode(player, weap, false);
				}
				if (!sheathed) {
					player->NotifyAnimationGraph("GripSwitchTo2H");
					AddDelayedTask(200, [id, a_preserveAttack, a_manual] {
						if (g_tracked != 0) return;
						auto* p = RE::PlayerCharacter::GetSingleton();
						auto* w = RE::TESForm::LookupByID<RE::TESObjectWEAP>(id);
						if (!p || !w || p->GetEquippedObject(false) != w) return;
						const auto ws2 = p->AsActorState()->GetWeaponState();
						if (ws2 == RE::WEAPON_STATE::kDrawn &&
						    (!(a_preserveAttack || a_manual) || p->AsActorState()->GetAttackState() == RE::ATTACK_STATE_ENUM::kNone) &&
						    (!a_manual || (!p->IsBlocking() && HasMismatchedGripStateMachine(p, 0)))) {
							p->NotifyAnimationGraph("GripSwitchTo2H");
						}
					});
					ScheduleLocomotionRefresh(id, false, a_preserveAttack ? 200 : 40, true, a_preserveAttack || a_manual, !a_manual);
				}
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

		void Disable(const char* a_reason, bool a_preserveAttack = false, bool a_manual = false)
		{
			if (g_armed.exchange(0) && !Revert(a_reason, a_preserveAttack, a_manual)) {
				Notify("Two-handed grip");
			}
		}

		void ScheduleAutoRevert(RE::FormID a_weapId, const char* a_reason)
		{
			if (!a_weapId || !g_autoSwitched || !Settings::Get().autoGripSwitch) {
				return;
			}
			const auto seq = ++g_autoRevertSeq;
			auto poll = std::make_shared<std::function<void(int, int)>>();
			*poll = [a_weapId, seq, a_reason, poll](int retriesLeft, int unpausedTicks) {
				if (g_autoRevertSeq.load(std::memory_order_acquire) != seq ||
					!g_autoSwitched || !Settings::Get().autoGripSwitch || g_tracked != a_weapId) {
					return;
				}
				auto* player = RE::PlayerCharacter::GetSingleton();
				auto* weap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(a_weapId);
				if (!player || !weap || player->GetEquippedObject(false) != weap) {
					return;
				}
				if (!IsLeftHandEmpty(player, weap)) {
					return;
				}
				if (auto* ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused()) {
					AddDelayedTask(40, [poll, retriesLeft] { (*poll)(retriesLeft, 0); });
					return;
				}
				const int liveTicks = unpausedTicks + 1;
				const auto ws = player->AsActorState()->GetWeaponState();
				const bool sheathed = ws == RE::WEAPON_STATE::kSheathed ||
				                      ws == RE::WEAPON_STATE::kWantToSheathe ||
				                      ws == RE::WEAPON_STATE::kSheathing;
				const bool drawn = ws == RE::WEAPON_STATE::kDrawn;
				std::int32_t st = 0;
				player->GetGraphVariableInt("iState", st);
				if (st == 9 || st == 10) {
					player->SetGraphVariableBool("bMLh_Ready", false);
				}
				const bool leftStateBusy = (st == 9 || st == 10) || HasActiveEquipClip(player);
				if ((liveTicks >= 3 && (sheathed || (drawn && !leftStateBusy))) || retriesLeft <= 0) {
					Diag::Trace("auto-revert: left hand empty (sheathed={} drawn={} iState={} live={} rem={}), reverting to 2H ({})",
						sheathed, drawn, st, liveTicks, retriesLeft, a_reason);
					Disable(a_reason);
					return;
				}
				AddDelayedTask(40, [poll, retriesLeft, liveTicks] { (*poll)(retriesLeft - 1, liveTicks); });
			};
			AddDelayedTask(40, [poll] { (*poll)(40, 0); });
		}

		void EnterOneHandedGrip(RE::Actor* a_player, bool a_preserveLeft = false, bool a_notify = true)
		{
			if (!g_armed || g_tracked || !a_player) return;
			auto* weap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_armed.load());
			if (!weap || a_player->GetEquippedObject(false) != weap || weap->GetEquipSlot() != g_slots.both) {
				return;
			}

			g_tracked = weap->GetFormID();
			g_revertingTo2H.store(false, std::memory_order_release);

			const auto twoHand = static_cast<std::int32_t>(weap->weaponData.animationType.get());
			const auto oneHandInt = static_cast<std::int32_t>(OneHandAnimType(weap));
			g_trackedTwoHandType.store(twoHand, std::memory_order_release);
			g_oarOneHandType.store(static_cast<std::int8_t>(oneHandInt), std::memory_order_release);
			g_swingSpeedScale.store(OneHandSpeedScale(weap), std::memory_order_release);

			if (!a_preserveLeft && weap->IsBound()) {
				ClearSpells(a_player);
			}
			Diag::LogEquippedForms(a_player, "pre-shift");
			ShiftProcessEquipSlots(a_player, weap, g_slots.right);
			Diag::LogEquippedForms(a_player, "post-shift");

			if (auto* process = a_player->GetActorRuntimeData().currentProcess) {
				process->equippedObjects[RE::AIProcess::Hands::kRight] = weap;
				if (process->equippedObjects[RE::AIProcess::Hands::kLeft] == weap &&
					g_leftTracked != weap->GetFormID()) {
					process->equippedObjects[RE::AIProcess::Hands::kLeft] = nullptr;
				}
			}
			if (weap->IsBound()) {
				if (auto* mt = a_player->AsMagicTarget()) {
					if (auto* list = mt->GetActiveEffectList()) {
						for (auto* eff : *list) {
							if (eff && eff->effect && eff->effect->baseEffect &&
								eff->effect->baseEffect->HasArchetype(RE::EffectArchetypes::ArchetypeID::kBoundWeapon) &&
								!eff->flags.any(RE::ActiveEffect::Flag::kInactive) &&
								!eff->flags.any(RE::ActiveEffect::Flag::kDispelled) &&
								eff->castingSource == RE::MagicSystem::CastingSource::kLeftHand) {
								eff->castingSource = RE::MagicSystem::CastingSource::kRightHand;
								Diag::Trace("normalized BoundItemEffect castingSource kLeftHand -> kRightHand for 1H grip");
							}
						}
					}
				}
			}

			const auto ws = a_player->AsActorState()->GetWeaponState();
			const bool sheathed = ws == RE::WEAPON_STATE::kSheathed ||
			                      ws == RE::WEAPON_STATE::kWantToSheathe ||
			                      ws == RE::WEAPON_STATE::kSheathing;
			const auto* leftNow = a_player->GetEquippedObject(true);
			const bool hasSameFormLeft = leftNow == weap && g_leftTracked == weap->GetFormID();
			const bool clearLeftGraph = !leftNow || (leftNow == weap && !hasSameFormLeft);
			a_player->SetGraphVariableInt("iGripSwitchMode", 1);
			if (!sheathed) {
				a_player->SetGraphVariableInt("iRightHandType", oneHandInt);
				a_player->SetGraphVariableInt("iRightHandEquipped", oneHandInt);
			}
			if (clearLeftGraph) {
				a_player->SetGraphVariableInt("iLeftHandType", 0);
				a_player->SetGraphVariableInt("iLeftHandEquipped", 0);
			} else if (hasSameFormLeft) {
				const auto leftType = static_cast<std::int32_t>(OneHandAnimType(weap, true));
				a_player->SetGraphVariableInt("iLeftHandType", leftType);
				a_player->SetGraphVariableInt("iLeftHandEquipped", leftType);
			}
			if (a_notify && !sheathed) {
				a_player->NotifyAnimationGraph("GripSwitchTo1H");
			}
			Diag::Trace("seamless grip (no form mutation): {:08X} left hand released, mode=1, graphType {} -> {}",
				g_tracked, twoHand, oneHandInt);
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
				const auto id = g_armed.load();
				g_remembered1H.erase(id);
				auto* weap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(id);
				if (auto* leftObj = player->GetEquippedObject(true);
					leftObj && (leftObj != weap || g_leftTracked == weap->GetFormID())) {
					if (auto* bound = leftObj->As<RE::TESBoundObject>()) {
						const auto seq = ++g_pendingRevertSeq;
						g_revertingTo2H.store(true, std::memory_order_release);
						const bool isSpell = leftObj->As<RE::SpellItem>() != nullptr;
						const bool isTorchOrShield = leftObj->As<RE::TESObjectLIGH>() != nullptr ||
						                             leftObj->As<RE::TESObjectARMO>() != nullptr;
						auto* leftExtra = isSpell ? nullptr :
							((bound == weap) ? WornExtraForHand(player, bound, true) : WornExtra(player, bound));
						const RE::BGSEquipSlot* unequipSlot = isTorchOrShield ? nullptr : g_slots.left;
						Diag::Trace("toggle 1H->2H: queuing left-hand unequip of '{}' ({:08X}, spell={}) before revert",
							bound->GetName(), bound->GetFormID(), isSpell);
						RE::ActorEquipManager::GetSingleton()->UnequipObject(
							player, bound, leftExtra, 1, unequipSlot, false, true, false, false);
						if (auto* spell = leftObj->As<RE::SpellItem>()) {
							if (player->GetActorRuntimeData().selectedSpells[RE::Actor::SlotTypes::kLeftHand] == spell) {
								player->DeselectSpell(spell);
							}
							player->SetGraphVariableBool("bMLh_Ready", false);
							if (!player->GetEquippedObject(true) &&
							    !player->GetActorRuntimeData().selectedSpells[RE::Actor::SlotTypes::kLeftHand]) {
								Disable("toggle", false, true);
								return true;
							}
						}
						auto waitAndRevert = std::make_shared<std::function<void(int)>>();
						*waitAndRevert = [id, seq, waitAndRevert](int retriesLeft) {
							if (g_pendingRevertSeq.load(std::memory_order_acquire) != seq || g_armed.load() != id) {
								return;
							}
							auto* p = RE::PlayerCharacter::GetSingleton();
							if (!p) return;
							const bool leftGone = p->GetEquippedObject(true) == nullptr &&
							                      p->GetActorRuntimeData().selectedSpells[RE::Actor::SlotTypes::kLeftHand] == nullptr;
							const bool drawn = p->AsActorState()->GetWeaponState() == RE::WEAPON_STATE::kDrawn;
							// Suppressing the solo draw can leave the old graph state until the grip transition.
							if ((leftGone && drawn) || retriesLeft <= 0) {
								Diag::Trace("toggle 1H->2H: left unequip settled (leftGone={} drawn={} rem={}), reverting",
									leftGone, drawn, retriesLeft);
								Disable("toggle", false, true);
								return;
							}
							AddDelayedTask(40, [waitAndRevert, retriesLeft] { (*waitAndRevert)(retriesLeft - 1); });
						};
						AddDelayedTask(40, [waitAndRevert] { (*waitAndRevert)(25); });
						return true;
					}
				}
				Disable("toggle", false, true);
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
			g_autoSwitched = false;
			++g_autoRevertSeq;
			if (Settings::Get().rememberGrip && !weap->IsBound()) {
				g_remembered1H.insert(weap->GetFormID());
			}
			EnterOneHandedGrip(player);
			Notify("One-handed grip");
			return true;
		}

		using UnequipObjectFn = bool (*)(RE::ActorEquipManager*, RE::Actor*, RE::TESBoundObject*,
			RE::ExtraDataList*, std::uint32_t, const RE::BGSEquipSlot*, bool, bool, bool, bool,
			const RE::BGSEquipSlot*);
		UnequipObjectFn g_unequipObject{};

		bool OnUnequipObject(RE::ActorEquipManager* a_manager, RE::Actor* a_actor, RE::TESBoundObject* a_object,
			RE::ExtraDataList* a_extra, std::uint32_t a_count, const RE::BGSEquipSlot* a_slot,
			bool a_queue, bool a_force, bool a_sound, bool a_apply, const RE::BGSEquipSlot* a_slotToReplace)
		{
			const bool isPlayer = a_actor == RE::PlayerCharacter::GetSingleton();
			auto* ui = isPlayer ? RE::UI::GetSingleton() : nullptr;
			const bool inEquipMenu = ui && (ui->IsMenuOpen(RE::InventoryMenu::MENU_NAME) ||
			                                ui->IsMenuOpen(RE::FavoritesMenu::MENU_NAME));
			const auto nowMs = ::GetTickCount64();
			const auto lastL = g_lastMenuLeftClickMs.load(std::memory_order_acquire);
			const auto lastR = g_lastMenuRightClickMs.load(std::memory_order_acquire);
			const bool menuLeftClick = lastL != 0 && (nowMs - lastL <= 400);
			const bool menuRightClick = lastR != 0 && (nowMs - lastR <= 400);

			// Skyrim's Inventory/Favorites menus treat 2H weapons (BothHands equip slot) as single-slot:
			// clicking the OTHER hand on a stack of 2+ identical 2H weapons emits UnequipObject instead
			// of EquipObject. Redirect opposite-hand clicks to EquipObject so stacked 2H weapons can be
			// dual-wielded in either click order (R-then-L or L-then-R).
			if (isPlayer && Settings::Get().allowLeftHand2H && a_object && g_slots.ready() &&
			    !g_inEquipObject && !g_inEquipSpell && a_slotToReplace == nullptr && inEquipMenu) {
				if (auto* weap = a_object->As<RE::TESObjectWEAP>();
				    weap && !weap->IsBound() && IsSwitchableTwoHand(weap)) {
					const bool inRight = a_actor->GetEquippedObject(false) == weap;
					const bool inLeft = a_actor->GetEquippedObject(true) == weap &&
					                    g_leftTracked == weap->GetFormID();
					if (menuRightClick && !menuLeftClick && inLeft && !inRight &&
					    InventoryItemCount(a_actor, weap) >= 2) {
						g_lastMenuRightClickMs.store(0, std::memory_order_release);
						Diag::Trace("OnUnequipObject: redirecting stacked 2H {:08X} '{}' right-hand menu click to EquipObject(right)",
							weap->GetFormID(), weap->GetName());
						RE::ActorEquipManager::GetSingleton()->EquipObject(
							a_actor, weap, FindUnwornExtra(a_actor, weap), 1, g_slots.right,
							a_queue, a_force, a_sound, a_apply);
						return true;
					}
					if (menuLeftClick && !menuRightClick && inRight && !inLeft &&
					    (g_tracked == weap->GetFormID() || Settings::Get().autoGripSwitch) &&
					    InventoryItemCount(a_actor, weap) >= 2) {
						g_lastMenuLeftClickMs.store(0, std::memory_order_release);
						Diag::Trace("OnUnequipObject: redirecting stacked 2H {:08X} '{}' left-hand menu click to EquipObject(left)",
							weap->GetFormID(), weap->GetName());
						RE::ActorEquipManager::GetSingleton()->EquipObject(
							a_actor, weap, FindUnwornExtra(a_actor, weap), 1, g_slots.left,
							a_queue, a_force, a_sound, a_apply);
						return true;
					}
				}
			}

			bool reassertAfter = false;
			bool checkAutoRevertAfter = false;
			RE::FormID autoRevertWeapId = 0;
			RE::TESObjectWEAP* scopedUnequipWeap = nullptr;
			RE::TESObjectWEAP* scopedLeftUnequipWeap = nullptr;
			if (isPlayer && g_leftTracked && a_object && g_slots.ready()) {
				if (auto* weap = a_object->As<RE::TESObjectWEAP>();
					weap && weap->GetFormID() == g_leftTracked && a_actor->GetEquippedObject(true) == weap) {
					const bool alsoInRight = a_actor->GetEquippedObject(false) == weap;
					const bool explicitRight =
						(a_slot && g_slots.right && a_slot->GetFormID() == g_slots.right->GetFormID()) ||
						(a_extra && a_extra->HasType<RE::ExtraWorn>() && !a_extra->HasType<RE::ExtraWornLeft>());
					const bool explicitLeft =
						(a_slot && g_slots.left && a_slot->GetFormID() == g_slots.left->GetFormID()) ||
						(a_extra && a_extra->HasType<RE::ExtraWornLeft>() && !a_extra->HasType<RE::ExtraWorn>());
					const bool targetingRight = explicitRight ||
						(alsoInRight && !explicitLeft && !g_inEquipObject && !g_inEquipSpell &&
						 inEquipMenu && menuRightClick && !menuLeftClick) ||
						(alsoInRight && !explicitLeft && g_unequipTargetRight);
					if (!targetingRight) {
						scopedLeftUnequipWeap = weap;
						a_slot = g_slots.left;
						if (auto* lx = WornExtraForHand(a_actor, weap, true)) {
							a_extra = lx;
						} else if (a_extra && a_extra->HasType<RE::ExtraWorn>() && !a_extra->HasType<RE::ExtraWornLeft>()) {
							a_extra = nullptr;
						}
					} else if (alsoInRight) {
						scopedUnequipWeap = weap;
						a_slot = g_slots.right;
						if (auto* rx = WornExtraForHand(a_actor, weap, false)) {
							a_extra = rx;
						} else if (a_extra && a_extra->HasType<RE::ExtraWornLeft>() && !a_extra->HasType<RE::ExtraWorn>()) {
							a_extra = nullptr;
						}
					}
				}
			}
			if (isPlayer && (g_armed || g_tracked) && a_object && g_slots.ready()) {
				if (auto* weap = a_object->As<RE::TESObjectWEAP>()) {
					const bool explicitLeftSlot = a_slot && g_slots.left &&
					                              a_slot->GetFormID() == g_slots.left->GetFormID();
					const bool isTracked = (weap->GetFormID() == g_tracked || weap->GetFormID() == g_armed.load()) &&
					                       scopedLeftUnequipWeap != weap && !explicitLeftSlot;
					if (isTracked) {
						Diag::Trace("OnUnequipObject: clearing 1H grip for {:08X} '{}' before vanilla unequip",
							weap->GetFormID(), weap->GetName());
						const auto* leftObj = a_actor->GetEquippedObject(true);
						const bool hasOtherLeft = leftObj && (leftObj != weap || g_leftTracked == weap->GetFormID());
						if (hasOtherLeft) {
							scopedUnequipWeap = weap;
							a_slot = g_slots.right;
							if (auto* rx = WornExtraForHand(a_actor, weap, false)) {
								a_extra = rx;
							} else if (a_extra && a_extra->HasType<RE::ExtraWornLeft>() && !a_extra->HasType<RE::ExtraWorn>()) {
								a_extra = nullptr;
							}
							a_actor->SetGraphVariableInt("iGripSwitchMode", 0);
							const auto ws = a_actor->AsActorState()->GetWeaponState();
							const bool sheathing = ws == RE::WEAPON_STATE::kSheathed ||
							                       ws == RE::WEAPON_STATE::kWantToSheathe ||
							                       ws == RE::WEAPON_STATE::kSheathing;
							if (!sheathing) {
								a_actor->NotifyAnimationGraph("GripSwitchTo2H");
							}
						} else {
							const auto ws = a_actor->AsActorState()->GetWeaponState();
							const bool sheathing = ws == RE::WEAPON_STATE::kSheathed ||
							                       ws == RE::WEAPON_STATE::kWantToSheathe ||
							                       ws == RE::WEAPON_STATE::kSheathing;
							if (weap->IsBound() || sheathing) {
								ClearGripQuiet(a_actor, weap, "weapon unequipped");
							} else {
								ResetGripForSwitch(a_actor, "weapon unequipped");
							}
							if (a_slot && a_slot->GetFormID() == g_slots.right->GetFormID()) {
								a_slot = g_slots.both;
							}
						}
					} else if (g_tracked && !weap->IsBound()) {
						reassertAfter = true;
						if (g_autoSwitched && Settings::Get().autoGripSwitch) {
							checkAutoRevertAfter = true;
							autoRevertWeapId = g_tracked;
						}
					}
				} else if (g_tracked) {
					reassertAfter = true;
					if (g_autoSwitched && Settings::Get().autoGripSwitch && !IsNonShieldArmor(a_object)) {
						checkAutoRevertAfter = true;
						autoRevertWeapId = g_tracked;
					}
				}
			}
			bool result = false;
			{
				struct LeftUnequipGuard {
					bool prev;
					explicit LeftUnequipGuard(bool a_set) : prev(g_inLeftUnequip) { if (a_set) g_inLeftUnequip = true; }
					~LeftUnequipGuard() { g_inLeftUnequip = prev; }
				} leftUnequipGuard(scopedLeftUnequipWeap != nullptr);
				ScopedRightHandSlot guard(scopedUnequipWeap, g_slots.right, false);
				ScopedRightHandSlot leftGuard(
					scopedLeftUnequipWeap != scopedUnequipWeap ? scopedLeftUnequipWeap : nullptr,
					g_slots.left, false);
				result = g_unequipObject(a_manager, a_actor, a_object, a_extra, a_count, a_slot,
					a_queue, a_force, a_sound, a_apply, a_slotToReplace);
			}
			if (scopedUnequipWeap) {
				ClearGripQuiet(a_actor, scopedUnequipWeap, "weapon unequipped (left preserved)");
			}
			if (scopedLeftUnequipWeap) {
				ClearLeftTracked();
				Diag::Trace("OnUnequipObject: cleared left-hand 2H {:08X} '{}'",
					scopedLeftUnequipWeap->GetFormID(), scopedLeftUnequipWeap->GetName());
			}
			if (checkAutoRevertAfter && autoRevertWeapId) {
				ScheduleAutoRevert(autoRevertWeapId, "auto-revert (unequip)");
			} else if (reassertAfter) {
				SKSE::GetTaskInterface()->AddTask([] {
					auto* player = RE::PlayerCharacter::GetSingleton();
					auto* tracked = g_tracked ? RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_tracked) : nullptr;
					ReassertOneHandGraph(player, tracked, true);
				});
			}
			return result;
		}

		void UnequipRightTrackedForSwitch(RE::Actor* a_actor, RE::TESObjectWEAP* a_weap)
		{
			if (!a_actor || !a_weap || !g_slots.ready()) {
				return;
			}
			if (a_actor->GetEquippedObject(false) == a_weap) {
				auto* rightExtra = WornExtraForHand(a_actor, a_weap, false);
				RE::ActorEquipManager::GetSingleton()->UnequipObject(
					a_actor, a_weap, rightExtra, 1, g_slots.right, false, true, false, false);
			}
		}

		void UnequipLeftTrackedForSwitch(RE::Actor* a_actor)
		{
			if (!a_actor || !g_leftTracked || !g_slots.ready()) {
				return;
			}
			if (auto* leftWeap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_leftTracked)) {
				if (a_actor->GetEquippedObject(true) == leftWeap) {
					auto* leftExtra = WornExtraForHand(a_actor, leftWeap, true);
					RE::ActorEquipManager::GetSingleton()->UnequipObject(
						a_actor, leftWeap, leftExtra, 1, g_slots.left, false, true, false, false);
					return;
				}
			}
			ClearLeftTracked();
		}

		struct PreservedLeftHand
		{
			RE::FormID   spellId{ 0 };
			RE::FormID   objId{ 0 };
			std::int32_t expectedLt{ 0 };
			bool         useLeftSlot{ false };
			[[nodiscard]] bool empty() const { return spellId == 0 && objId == 0; }
		};

		PreservedLeftHand CapturePreservedLeftHand(RE::Actor* a_actor, RE::TESObjectWEAP* a_trackedWeap)
		{
			PreservedLeftHand out;
			if (!a_actor) {
				return out;
			}
			if (auto* leftSpell = a_actor->GetActorRuntimeData().selectedSpells[RE::Actor::SlotTypes::kLeftHand]) {
				out.spellId = leftSpell->GetFormID();
				out.expectedLt = 9;
				return out;
			}
			if (auto* leftObj = a_actor->GetEquippedObject(true);
				leftObj && (leftObj != a_trackedWeap || g_leftTracked == a_trackedWeap->GetFormID())) {
				if (leftObj->As<RE::TESObjectLIGH>()) {
					out.objId = leftObj->GetFormID();
					out.expectedLt = 11;
					out.useLeftSlot = false;
				} else if (leftObj->As<RE::TESObjectARMO>()) {
					out.objId = leftObj->GetFormID();
					out.expectedLt = 10;
					out.useLeftSlot = false;
				} else if (auto* lw = leftObj->As<RE::TESObjectWEAP>()) {
					out.objId = lw->GetFormID();
					out.expectedLt = IsSwitchableTwoHand(lw)
						? static_cast<std::int32_t>(OneHandAnimType(lw, true))
						: static_cast<std::int32_t>(lw->weaponData.animationType.get());
					out.useLeftSlot = true;
				}
			}
			return out;
		}

		void ScheduleRestoreLeftHand(const PreservedLeftHand& a_left)
		{
			if (a_left.empty()) {
				return;
			}
			const auto seq = ++g_preserveLeftSeq;
			auto restoreLeft = std::make_shared<std::function<void(int)>>();
			*restoreLeft = [a_left, seq, restoreLeft](int retriesLeft) {
				auto* p = RE::PlayerCharacter::GetSingleton();
				if (g_preserveLeftSeq.load(std::memory_order_acquire) != seq || !p || g_tracked != 0) {
					return;
				}
				if (auto* ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused()) {
					AddDelayedTask(40, [restoreLeft, retriesLeft] { (*restoreLeft)(retriesLeft); });
					return;
				}
				// Abort if player now holds a 2H weapon / bow in right hand
				if (auto* rightObj = p->GetEquippedObject(false)) {
					if (auto* rw = rightObj->As<RE::TESObjectWEAP>();
						rw && g_slots.both && rw->GetEquipSlot() == g_slots.both) {
						return;
					}
				}
				auto* mgr = RE::ActorEquipManager::GetSingleton();
				if (!mgr || !g_slots.ready()) {
					return;
				}
				std::int32_t lt = 0;
				p->GetGraphVariableInt("iLeftHandType", lt);
				auto* curLeftSpell = p->GetActorRuntimeData().selectedSpells[RE::Actor::SlotTypes::kLeftHand];
				auto* curLeftObj = p->GetEquippedObject(true);
				if (a_left.spellId) {
					auto* sp = RE::TESForm::LookupByID<RE::SpellItem>(a_left.spellId);
					if (!sp) return;
					if ((curLeftSpell && curLeftSpell != sp) || curLeftObj != nullptr) {
						return;
					}
					const bool equipped = curLeftSpell == sp;
					if (!equipped || lt != 9) {
						Diag::Trace("restoring left-hand spell {:08X} '{}' after right-hand replace (equipped={}, lt={})",
							a_left.spellId, sp->GetName(), equipped, lt);
						mgr->EquipSpell(p, sp, g_slots.left);
						return;
					}
				} else if (a_left.objId) {
					auto* obj = RE::TESForm::LookupByID<RE::TESBoundObject>(a_left.objId);
					if (!obj) return;
					if (curLeftSpell != nullptr || (curLeftObj && curLeftObj != obj)) {
						return;
					}
					auto* slot = a_left.useLeftSlot ? g_slots.left : nullptr;
					const bool equipped = curLeftObj == obj;
					if (!equipped) {
						Diag::Trace("re-equipping left-hand item {:08X} '{}' after right-hand replace (lt={})",
							a_left.objId, obj->GetName(), lt);
						mgr->EquipObject(p, obj, nullptr, 1, slot, false, false, false, false);
						return;
					}
					if (lt != a_left.expectedLt) {
						Diag::Trace("re-asserting left-hand item {:08X} '{}' after right-hand replace (lt={} -> {})",
							a_left.objId, obj->GetName(), lt, a_left.expectedLt);
						auto* leftExtra = a_left.useLeftSlot ? WornExtraForHand(p, obj, true) : nullptr;
						mgr->UnequipObject(p, obj, leftExtra, 1, slot, false, false, false, false);
						mgr->EquipObject(p, obj, nullptr, 1, slot, false, false, false, false);
						return;
					}
				}
				if (retriesLeft > 0) {
					AddDelayedTask(40, [restoreLeft, retriesLeft] { (*restoreLeft)(retriesLeft - 1); });
				}
			};
			AddDelayedTask(50, [restoreLeft] { (*restoreLeft)(8); });
		}

		void ArmDeferredAutoGrip(RE::Actor* a_actor, RE::TESObjectWEAP* a_rightWeap, const char* a_leftName)
		{
			g_armed = a_rightWeap->GetFormID();
			g_autoSwitched = true;
			g_deferredAutoGrip.store(true, std::memory_order_release);
			++g_deferredAutoGripSeq;
			ShiftProcessEquipSlots(a_actor, a_rightWeap, g_slots.right);
			Diag::Trace("auto-grip: deferred {:08X} '{}' while sheathed for left-hand '{}'",
				a_rightWeap->GetFormID(), a_rightWeap->GetName(), a_leftName ? a_leftName : "?");
		}

		using PlayerNotifyAnimGraphFn = bool (*)(RE::IAnimationGraphManagerHolder*, const RE::BSFixedString&);
		PlayerNotifyAnimGraphFn g_playerNotifyAnimGraph{};

		namespace StandaloneBackDraw
		{
			std::atomic<bool> g_skipBackDrawEventRestoreForTest{ false };

			bool HasWindow(std::uint64_t a_seq)
			{
				return g_backDrawWindowSeq.load(std::memory_order_acquire) == a_seq &&
				       g_allowTwoHandDrawUntilMs.load(std::memory_order_acquire) != 0;
			}

			void ScheduleDirectEquipRestore(RE::FormID bdId)
			{
				const auto bdSeq = ++g_backDrawSeq;
				auto safetyFallback = std::make_shared<std::function<void(int)>>();
				*safetyFallback = [bdId, bdSeq, safetyFallback](int unpausedTicksLeft) {
					if (g_backDrawSeq.load(std::memory_order_acquire) != bdSeq || g_tracked != bdId ||
					    g_allowTwoHandDrawUntilMs.load(std::memory_order_acquire) == 0) {
						return;
					}
					if (auto* ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused()) {
						AddDelayedTask(50, [safetyFallback, unpausedTicksLeft] { (*safetyFallback)(unpausedTicksLeft); });
						return;
					}
					if (unpausedTicksLeft > 0) {
						AddDelayedTask(50, [safetyFallback, next = unpausedTicksLeft - 1] { (*safetyFallback)(next); });
						return;
					}
					auto* p = RE::PlayerCharacter::GetSingleton();
					auto* w = RE::TESForm::LookupByID<RE::TESObjectWEAP>(bdId);
					if (!p || !w || p->GetEquippedObject(false) != w) return;
					if (HasActiveEquipClip(p, true)) {
						AddDelayedTask(40, [safetyFallback] { (*safetyFallback)(0); });
						return;
					}
					g_allowTwoHandDrawUntilMs.store(0, std::memory_order_release);
					ReassertOneHandGraph(p, w, true);
					Diag::Trace("back-draw: direct-equip safety fallback restored 1H for {:08X} '{}'",
						bdId, w->GetName());
				};
				AddDelayedTask(50, [safetyFallback] { (*safetyFallback)(30); });
			}

			void ScheduleRestore(RE::FormID a_id, std::string a_tag, int a_initialDelayMs, bool a_setModeNow)
			{
				const auto bdSeq = ++g_backDrawSeq;
				const auto syncSeq = g_autoRevertSeq.load(std::memory_order_acquire);
				if (a_setModeNow) {
					if (auto* p = RE::PlayerCharacter::GetSingleton()) {
						// Set mode=1 so newly entering GS_* locomotion/idle wrappers pick state 1,
						// while keeping iRightHandType=2H until the 2H equip clip finishes blending
						// out (prevents Weap_Equip_MSG from cutting into 1HM_Equip/Mac_Equip at t=0).
						p->SetGraphVariableInt("iGripSwitchMode", 1);
					}
				}
				auto restoreAfterEquip = std::make_shared<std::function<void(int)>>();
				*restoreAfterEquip = [a_id, bdSeq, syncSeq, a_tag = std::move(a_tag), restoreAfterEquip](int waitLeft) {
					if (g_backDrawSeq.load(std::memory_order_acquire) != bdSeq ||
						g_autoRevertSeq.load(std::memory_order_acquire) != syncSeq) {
						return;
					}
					if (auto* ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused()) {
						AddDelayedTask(30, [restoreAfterEquip, waitLeft] { (*restoreAfterEquip)(waitLeft); });
						return;
					}
					auto* p = RE::PlayerCharacter::GetSingleton();
					auto* w = RE::TESForm::LookupByID<RE::TESObjectWEAP>(a_id);
					if (!p || !w || g_tracked != a_id || p->GetEquippedObject(false) != w) {
						return;
					}
					if (p->AsActorState()->GetWeaponState() != RE::WEAPON_STATE::kDrawn) {
						return;
					}
					if ((HasActiveEquipClip(p, true) || !IsWeaponAttachedToHand(p, w)) && waitLeft > 0) {
						AddDelayedTask(25, [restoreAfterEquip, waitLeft] { (*restoreAfterEquip)(waitLeft - 1); });
						return;
					}
					g_allowTwoHandDrawUntilMs.store(0, std::memory_order_release);
					const auto oneHandInt = static_cast<std::int32_t>(OneHandAnimType(w));
					p->SetGraphVariableInt("iGripSwitchMode", 1);
					p->SetGraphVariableInt("iRightHandType", oneHandInt);
					p->SetGraphVariableInt("iRightHandEquipped", oneHandInt);
					Diag::Trace("back-draw: restored 1H graph vars ({}) after {} (waitRem={})",
						oneHandInt, a_tag, waitLeft);
					auto syncGrip = std::make_shared<std::function<void(int)>>();
					*syncGrip = [a_id, syncSeq, syncGrip](int retriesLeft) {
						if (GetPlacementMode() != PlacementMode::StandaloneBack ||
							g_autoRevertSeq.load(std::memory_order_acquire) != syncSeq) {
							return;
						}
						auto* pl = RE::PlayerCharacter::GetSingleton();
						auto* wp = RE::TESForm::LookupByID<RE::TESObjectWEAP>(a_id);
						if (!pl || !wp || g_tracked != a_id || pl->GetEquippedObject(false) != wp) {
							return;
						}
						if (pl->AsActorState()->GetWeaponState() != RE::WEAPON_STATE::kDrawn) {
							return;
						}
						ReassertOneHandGraph(pl, wp, false);
						if (!HasMismatchedGripStateMachine(pl, 1)) {
							ScheduleLocomotionRefresh(a_id, true, 180);
							return;
						}
						pl->NotifyAnimationGraph("GripSwitchTo1H");
						Diag::Trace("back-draw: synced GS_* state machine to 1H (rem={})", retriesLeft);
						if (retriesLeft > 0) {
							// Re-check past the 0.15s blend to catch wrappers activated mid-blend.
							AddDelayedTask(200, [syncGrip, retriesLeft] { (*syncGrip)(retriesLeft - 1); });
						}
					};
					(*syncGrip)(10);
				};
				if (a_initialDelayMs <= 0) {
					SKSE::GetTaskInterface()->AddTask([restoreAfterEquip] { (*restoreAfterEquip)(100); });
				} else {
					AddDelayedTask(a_initialDelayMs, [restoreAfterEquip] { (*restoreAfterEquip)(100); });
				}
			}

			void RollBackDrawWindow(RE::Actor* a_player, RE::TESObjectWEAP* a_weapon)
			{
				g_allowTwoHandDrawUntilMs.store(0, std::memory_order_release);
				const auto oneHand = static_cast<std::int32_t>(OneHandAnimType(a_weapon));
				a_player->SetGraphVariableInt("iGripSwitchMode", 1);
				a_player->SetGraphVariableInt("iRightHandType", oneHand);
				a_player->SetGraphVariableInt("iRightHandEquipped", oneHand);
			}

			void CheckDrawRecovery(RE::FormID a_id, std::uint64_t a_seq, int a_ticksLeft)
			{
				if (!HasWindow(a_seq) || GetPlacementMode() != PlacementMode::StandaloneBack || g_tracked != a_id) return;
				auto* player = RE::PlayerCharacter::GetSingleton();
				auto* equipped = player ? player->GetEquippedObject(false) : nullptr;
				auto* weapon = equipped ? equipped->As<RE::TESObjectWEAP>() : nullptr;
				if (!weapon || weapon->GetFormID() != a_id || g_revertingTo2H.load(std::memory_order_acquire)) return;

				const auto ws = player->AsActorState()->GetWeaponState();
				using State = RE::WEAPON_STATE;
				if (ws == State::kWantToSheathe || ws == State::kSheathing) return;
				if (ws == State::kSheathed) {
					RollBackDrawWindow(player, weapon);
					return;
				}
				auto* ui = RE::UI::GetSingleton();
				const bool paused = ui && ui->GameIsPaused();
				if (!paused && a_ticksLeft <= 0 && ws == State::kDrawn) {
					ScheduleRestore(a_id, "draw recovery", 0, false);
					return;
				}
				if (!paused && a_ticksLeft <= -15) {
					g_allowTwoHandDrawUntilMs.store(0, std::memory_order_release);
					return;
				}
				// Check in short unpaused ticks so a normal restore retires the watchdog promptly.
				AddDelayedTask(100, [a_id, a_seq, next = a_ticksLeft - !paused] { CheckDrawRecovery(a_id, a_seq, next); });
			}

			std::optional<bool> TryNotify(RE::IAnimationGraphManagerHolder* a_this, const RE::BSFixedString& a_eventName,
				bool a_replay = false, bool a_thirdPersonOnly = false)
			{
				if (GetPlacementMode() != PlacementMode::StandaloneBack || !g_tracked) {
					return std::nullopt;
				}
				const bool isSheatheEvt = (a_eventName == "Unequip" || a_eventName == "Unequip_NoSound");
				const bool isDrawEvt = (a_eventName == "WeapEquip");
				if (isSheatheEvt || isDrawEvt) {
					auto* player = RE::PlayerCharacter::GetSingleton();
					auto* weap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_tracked);
					const auto ws = player ? player->AsActorState()->GetWeaponState() : RE::WEAPON_STATE::kSheathed;
					const bool validState = isSheatheEvt
						? ((ws == RE::WEAPON_STATE::kDrawn || ws == RE::WEAPON_STATE::kWantToSheathe ||
							 (a_replay && ws == RE::WEAPON_STATE::kSheathing)) &&
							!HasActiveEquipClip(player, false, true, a_thirdPersonOnly))
						: (ws == RE::WEAPON_STATE::kSheathed || ws == RE::WEAPON_STATE::kWantToDraw);
					if (player && weap && player->GetEquippedObject(false) == weap && validState) {
						const auto cached2H = g_trackedTwoHandType.load(std::memory_order_acquire);
						const auto twoHand = (cached2H == 5 || cached2H == 6)
							? cached2H
							: static_cast<std::int32_t>(weap->weaponData.animationType.get());
						const auto weapId = weap->GetFormID();
						++g_backDrawSeq;
						const auto windowSeq = ++g_backDrawWindowSeq;
						g_allowTwoHandDrawUntilMs.store(::GetTickCount64() + 2500, std::memory_order_release);
						player->SetGraphVariableInt("iGripSwitchMode", 0);
						player->SetGraphVariableInt("iRightHandType", twoHand);
						player->SetGraphVariableInt("iRightHandEquipped", twoHand);
						Diag::Trace("{}: set 2H graph vars ({}) before '{}'",
							isSheatheEvt ? "back-sheathe" : "back-draw", twoHand, a_eventName.c_str());
						const bool ok = g_playerNotifyAnimGraph(a_this, a_eventName);
						AddDelayedTask(100, [weapId, windowSeq, expectedUnchanged = ws, watchDraw = isDrawEvt && ok, a_replay, a_thirdPersonOnly] {
							if (!HasWindow(windowSeq) || GetPlacementMode() != PlacementMode::StandaloneBack || g_tracked != weapId) return;
							auto* p = RE::PlayerCharacter::GetSingleton();
							auto* w = RE::TESForm::LookupByID<RE::TESObjectWEAP>(weapId);
							if (p && w && p->GetEquippedObject(false) == w &&
								p->AsActorState()->GetWeaponState() == expectedUnchanged &&
								!(a_replay && HasActiveClip(p, [](const char* name) {
									return ContainsCaseInsensitive(name, "_unequip");
								}, a_thirdPersonOnly))) {
								RollBackDrawWindow(p, w);
								return;
							}
							if (watchDraw) CheckDrawRecovery(weapId, windowSeq, 24);
						});
						return ok;
					}
				}
				return std::nullopt;
			}
		}


		void OnObject(RE::ActorEquipManager* a_manager, RE::Actor* a_actor, RE::TESBoundObject* a_object,
			RE::ExtraDataList* a_extra, std::uint32_t a_count, const RE::BGSEquipSlot* a_slot,
			bool a_queue, bool a_force, bool a_sound, bool a_apply)
		{
			struct EquipGuard {
				bool prev;
				bool prevRanged;
				explicit EquipGuard(bool a_ranged) : prev(g_inEquipObject), prevRanged(g_inRangedEquip)
				{
					g_inEquipObject = true;
					g_inRangedEquip = a_ranged;
				}
				~EquipGuard()
				{
					g_inEquipObject = prev;
					g_inRangedEquip = prevRanged;
				}
			} equipGuard(a_object && a_object->As<RE::TESObjectWEAP>() &&
			             (a_object->As<RE::TESObjectWEAP>()->IsBow() || a_object->As<RE::TESObjectWEAP>()->IsCrossbow()));
			const bool isPlayer = a_actor == RE::PlayerCharacter::GetSingleton();
			if (isPlayer) {
				Diag::LogEquipObject(a_object, a_slot, g_armed.load(), g_tracked);
				if (a_object) {
					if (auto* weap = a_object->As<RE::TESObjectWEAP>(); weap && weap->IsBound()) {
						g_boundSheatheDispelUntilMs.store(0, std::memory_order_release);
					}
				}
			}

			RE::TESObjectWEAP* leftTwoHandWeap = nullptr;
			if (isPlayer && Settings::Get().allowLeftHand2H && a_object && g_slots.ready()) {
				if (auto* weap = a_object->As<RE::TESObjectWEAP>();
					weap && !weap->IsBound() && IsSwitchableTwoHand(weap)) {
					const bool explicitLeft = a_slot && g_slots.left && a_slot->GetFormID() == g_slots.left->GetFormID();
					const auto lastL = g_lastMenuLeftClickMs.load(std::memory_order_acquire);
					const bool menuLeftClick = lastL != 0 && (::GetTickCount64() - lastL <= 400);
					if (explicitLeft || menuLeftClick) {
						g_lastMenuLeftClickMs.store(0, std::memory_order_release);
						// Allow same-FormID dual-wield only if the player carries at least 2 copies.
						const bool sameAsRight = a_actor->GetEquippedObject(false) == weap;
						bool allowEquip = !sameAsRight || InventoryItemCount(a_actor, weap) >= 2;
						if (allowEquip) {
							leftTwoHandWeap = weap;
							a_slot = g_slots.left;
							if (sameAsRight && a_extra &&
							    (a_extra->HasType<RE::ExtraWorn>() || a_extra->HasType<RE::ExtraWornLeft>())) {
								a_extra = FindUnwornExtra(a_actor, weap);
							}
						}
					}
				}
			}
			if (isPlayer && a_object && g_slots.ready() &&
				(IsAutoLeftEquipObject(a_object, a_slot) ||
				 (a_slot && g_slots.both && a_slot->GetFormID() == g_slots.both->GetFormID()))) {
				++g_preserveLeftSeq;
			}
			PreservedLeftHand  preservedLeft;
			if (isPlayer && (g_armed || g_tracked) && a_object && g_slots.ready()) {
				const bool isLeftSlot = a_slot && g_slots.left && a_slot->GetFormID() == g_slots.left->GetFormID();
				const bool isRightSlot = a_slot && g_slots.right && a_slot->GetFormID() == g_slots.right->GetFormID();
				const bool isTorch = a_object->As<RE::TESObjectLIGH>() != nullptr;
				const auto* armor = a_object->As<RE::TESObjectARMO>();
				const bool isShield = armor && armor->HasPartOf(RE::BIPED_MODEL::BipedObjectSlot::kShield);
				if (g_tracked && isRightSlot && !isTorch && !isShield && g_inLeftEquip) {
					Diag::Trace("blocked vanilla auto-restore of '{}' into RightHand while in 1H grip",
						a_object->GetName());
					return;
				}
				if (g_tracked && (isLeftSlot || isTorch || isShield)) {
					++g_autoRevertSeq;
				}
				if (auto* weap = a_object->As<RE::TESObjectWEAP>()) {
					const bool isTracked = weap->GetFormID() == g_tracked || weap->GetFormID() == g_armed.load();
					const bool isTwoHand = weap->IsTwoHandedSword() || weap->IsTwoHandedAxe() ||
					                       (g_slots.both && weap->GetEquipSlot() == g_slots.both) ||
					                       isTracked;
					if (weap->IsBound()) {
						if (isTwoHand) {
							const bool sameBoundRecast = isTracked;
							RE::FormID recastSpellId = 0;
							if (sameBoundRecast) {
								for (auto hand : { RE::Actor::SlotTypes::kLeftHand, RE::Actor::SlotTypes::kRightHand }) {
									if (auto* magic = a_actor->GetActorRuntimeData().selectedSpells[hand]) {
										if (auto* sp = magic->As<RE::SpellItem>(); sp && IsSpellBoundWeapon(sp)) {
											recastSpellId = sp->GetFormID();
											break;
										}
									}
								}
								if (!recastSpellId) {
									if (auto* mt = a_actor->AsMagicTarget()) {
										if (auto* list = mt->GetActiveEffectList()) {
											for (auto* eff : *list) {
												if (eff && eff->spell && eff->effect && eff->effect->baseEffect &&
													eff->effect->baseEffect->HasArchetype(RE::EffectArchetypes::ArchetypeID::kBoundWeapon) &&
													!eff->flags.any(RE::ActiveEffect::Flag::kInactive) &&
													!eff->flags.any(RE::ActiveEffect::Flag::kDispelled)) {
													recastSpellId = eff->spell->GetFormID();
													break;
												}
											}
										}
									}
								}
							}
							const auto prevId = g_tracked ? g_tracked : g_armed.load();
							if (g_leftTracked) {
								UnequipLeftTrackedForSwitch(a_actor);
							}
							if (prevId && prevId != weap->GetFormID()) {
								if (auto* prevWeap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(prevId);
									prevWeap && !prevWeap->IsBound()) {
									UnequipRightTrackedForSwitch(a_actor, prevWeap);
								}
							}
							ResetGripForSwitch(a_actor, "2H bound weapon summoned");
							ClearSpells(a_actor);
							if (prevId && prevId != weap->GetFormID()) {
								if (auto* prevWeap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(prevId);
									prevWeap && a_actor->GetEquippedObject(false) == prevWeap) {
									auto* prevExtra = WornExtraForHand(a_actor, prevWeap, false);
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
					} else if (!isTracked && !isLeftSlot) {
						const auto prevId = g_tracked ? g_tracked : g_armed.load();
						auto* prevWeap = prevId ? RE::TESForm::LookupByID<RE::TESObjectWEAP>(prevId) : nullptr;
						if (Settings::Get().autoGripSwitch && prevWeap && IsSwitchableTwoHand(weap) &&
							HasValidLeftHandItem(a_actor, prevWeap)) {
							++g_autoRevertSeq;
							UnequipRightTrackedForSwitch(a_actor, prevWeap);
						} else {
							const bool isOneHandRight = !weap->IsTwoHandedSword() && !weap->IsTwoHandedAxe() &&
							                            !weap->IsBow() && !weap->IsCrossbow() &&
							                            (!g_slots.both || weap->GetEquipSlot() != g_slots.both) &&
							                            (!a_slot || !g_slots.both || a_slot->GetFormID() != g_slots.both->GetFormID());
							if (isOneHandRight && prevWeap) {
								preservedLeft = CapturePreservedLeftHand(a_actor, prevWeap);
								if (!prevWeap->IsBound()) {
									UnequipRightTrackedForSwitch(a_actor, prevWeap);
								}
							} else {
								if (g_leftTracked) {
									UnequipLeftTrackedForSwitch(a_actor);
								}
								if (prevWeap && !prevWeap->IsBound()) {
									UnequipRightTrackedForSwitch(a_actor, prevWeap);
								}
							}
							if (g_armed || g_tracked) {
								ResetGripForSwitch(a_actor, "weapon switched");
							}
						}
					}
				}
			}
			if (isPlayer && !g_armed && !g_tracked && Settings::Get().autoGripSwitch && a_object && g_slots.ready()) {
				if (IsAutoLeftEquipObject(a_object, a_slot)) {
					auto* rightObj = a_actor->GetEquippedObject(false);
					auto* rightWeap = rightObj ? rightObj->As<RE::TESObjectWEAP>() : nullptr;
					if (IsSwitchableTwoHand(rightWeap)) {
						++g_autoRevertSeq;
						const auto ws = a_actor->AsActorState()->GetWeaponState();
						const bool sheathed = ws == RE::WEAPON_STATE::kSheathed ||
						                      ws == RE::WEAPON_STATE::kWantToSheathe ||
						                      ws == RE::WEAPON_STATE::kSheathing;
						const auto placement = GetPlacementMode();
						const bool deferForDraw = sheathed ||
							(placement == PlacementMode::StandaloneBack && !IsWeaponAttachedToHand(a_actor, rightWeap));
						if (placement != PlacementMode::IedManaged && deferForDraw && !rightWeap->IsBound()) {
							ArmDeferredAutoGrip(a_actor, rightWeap, a_object->GetName());
						} else {
							g_armed = rightWeap->GetFormID();
							g_autoSwitched = true;
							EnterOneHandedGrip(a_actor, true, a_object->As<RE::TESObjectWEAP>() == nullptr);
							if (sheathed) {
								if (IsHipSheatheActive()) {
									ScheduleSheathPlacement(rightWeap->GetFormID(), false);
								}
							} else {
								ScheduleLocomotionRefresh(rightWeap->GetFormID(), true, 40, true);
							}
							Diag::Trace("auto-grip: switched {:08X} '{}' to 1H for left-hand '{}' (sheathed={})",
								rightWeap->GetFormID(), rightWeap->GetName(), a_object->GetName(), sheathed);
							Notify("One-handed grip");
						}
					}
				}
			}
			RE::TESObjectWEAP* directOneHandWeap = nullptr;
			std::int32_t directOneHandType = 0;
			bool directAutoSwitched = false;
			bool directBackDraw = false;
			if (isPlayer && !g_armed && !g_tracked && a_object && g_slots.ready()) {
				if (auto* weap = a_object->As<RE::TESObjectWEAP>()) {
					const bool leftOnly = a_slot && g_slots.left && a_slot->GetFormID() == g_slots.left->GetFormID();
					if (!leftOnly && IsSwitchableTwoHand(weap)) {
						const bool isRemembered = Settings::Get().rememberGrip && !weap->IsBound() &&
						                          g_remembered1H.contains(weap->GetFormID());
						const bool isAutoLeft = !isRemembered && !weap->IsBound() && Settings::Get().autoGripSwitch &&
						                        HasValidLeftHandItem(a_actor, weap, false);
						if (isRemembered || isAutoLeft) {
							directOneHandWeap = weap;
							directOneHandType = static_cast<std::int32_t>(OneHandAnimType(weap));
							directAutoSwitched = isAutoLeft;
							a_slot = g_slots.right;
							++g_autoRevertSeq;
							g_armed = weap->GetFormID();
							g_tracked = weap->GetFormID();
							g_autoSwitched = isAutoLeft;
							g_oarOneHandType.store(static_cast<std::int8_t>(directOneHandType), std::memory_order_release);
							g_trackedTwoHandType.store(static_cast<std::int32_t>(weap->weaponData.animationType.get()), std::memory_order_release);
							g_swingSpeedScale.store(OneHandSpeedScale(weap), std::memory_order_release);
							const auto ws = a_actor->AsActorState()->GetWeaponState();
							directBackDraw = GetPlacementMode() == PlacementMode::StandaloneBack &&
								(ws == RE::WEAPON_STATE::kDrawn || ws == RE::WEAPON_STATE::kDrawing || ws == RE::WEAPON_STATE::kWantToDraw);
							if (directBackDraw) {
								auto* ui = RE::UI::GetSingleton();
								const bool menuPaused = ui && ui->GameIsPaused();
								++g_backDrawWindowSeq;
								g_allowTwoHandDrawUntilMs.store(
									menuPaused ? (std::numeric_limits<std::uint64_t>::max)() : (::GetTickCount64() + 1500),
									std::memory_order_release);
								a_actor->SetGraphVariableInt("iGripSwitchMode", 0);
							} else {
								a_actor->SetGraphVariableInt("iGripSwitchMode", 1);
							}
						} else if (g_leftTracked) {
							UnequipLeftTrackedForSwitch(a_actor);
						}
						if (g_leftTracked == weap->GetFormID() && a_extra &&
						    (a_extra->HasType<RE::ExtraWorn>() || a_extra->HasType<RE::ExtraWornLeft>())) {
							a_extra = FindUnwornExtra(a_actor, weap);
						}
					} else if (!leftOnly && g_leftTracked &&
					           (weap->IsBow() || weap->IsCrossbow() ||
					            (g_slots.both && weap->GetEquipSlot() == g_slots.both))) {
						UnequipLeftTrackedForSwitch(a_actor);
					}
				}
			}

			RE::TESObjectWEAP* protectTracked = directOneHandWeap;
			if (!protectTracked && isPlayer && g_tracked && a_object && g_slots.ready()) {
				if (auto* tracked = RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_tracked);
					tracked && a_object != tracked) {
					protectTracked = tracked;
				}
			}
			if (!protectTracked && isPlayer && g_deferredAutoGrip.load(std::memory_order_acquire) && g_armed && a_object && g_slots.ready()) {
				if (auto* armedWeap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_armed.load());
					armedWeap && a_object != armedWeap) {
					protectTracked = armedWeap;
				}
			}
			const bool isLeftEquipCall = isPlayer && g_tracked && a_object && g_slots.ready() &&
			    ((a_slot && g_slots.left && a_slot->GetFormID() == g_slots.left->GetFormID()) ||
			     a_object->As<RE::TESObjectLIGH>() != nullptr ||
			     (a_object->As<RE::TESObjectARMO>() != nullptr &&
			      a_object->As<RE::TESObjectARMO>()->HasPartOf(RE::BIPED_MODEL::BipedObjectSlot::kShield)));
			{
				struct LeftEquipGuard {
					bool prev;
					explicit LeftEquipGuard(bool a_set) : prev(g_inLeftEquip) { if (a_set) g_inLeftEquip = true; }
					~LeftEquipGuard() { g_inLeftEquip = prev; }
				} leftEquipGuard(isLeftEquipCall);
				struct TargetRightGuard {
					bool prev;
					explicit TargetRightGuard(bool a_set) : prev(g_unequipTargetRight) { if (a_set) g_unequipTargetRight = true; }
					~TargetRightGuard() { g_unequipTargetRight = prev; }
				} targetRightGuard(isPlayer && !isLeftEquipCall && !leftTwoHandWeap &&
				                   a_object && a_object->As<RE::TESObjectWEAP>() != nullptr);
				const bool overrideRightAnim = !directBackDraw &&
					(!directOneHandWeap || IsHipSheatheActive() ||
					 a_actor->AsActorState()->GetWeaponState() != RE::WEAPON_STATE::kSheathed);
				ScopedRightHandSlot guard(
					protectTracked != leftTwoHandWeap ? protectTracked : nullptr,
					g_slots.right, overrideRightAnim);
				const bool overrideLeftAnim = IsHipSheatheActive() ||
					a_actor->AsActorState()->GetWeaponState() != RE::WEAPON_STATE::kSheathed;
				ScopedRightHandSlot leftGuard(leftTwoHandWeap, g_slots.left, overrideLeftAnim);
				g_equipObject(a_manager, a_actor, a_object, a_extra, a_count, a_slot, a_queue, a_force, a_sound, a_apply);
			}
			if (leftTwoHandWeap) {
				if (a_actor->GetEquippedObject(true) == leftTwoHandWeap) {
					g_leftTracked = leftTwoHandWeap->GetFormID();
					const auto leftOneHand = static_cast<std::int32_t>(OneHandAnimType(leftTwoHandWeap, true));
					g_leftOarOneHandType.store(static_cast<std::int8_t>(leftOneHand), std::memory_order_release);
					g_leftSwingSpeedScale.store(OneHandSpeedScale(leftTwoHandWeap), std::memory_order_release);
					a_actor->SetGraphVariableInt("iLeftHandType", leftOneHand);
					a_actor->SetGraphVariableInt("iLeftHandEquipped", leftOneHand);
					const auto lws = a_actor->AsActorState()->GetWeaponState();
					if (!leftTwoHandWeap->IsBound() &&
						(lws == RE::WEAPON_STATE::kSheathed || lws == RE::WEAPON_STATE::kWantToSheathe || lws == RE::WEAPON_STATE::kSheathing)) {
						ScheduleSheathPlacement(leftTwoHandWeap->GetFormID(), true);
					}
					Diag::Trace("equipped 2H {:08X} '{}' in LEFT hand (1H type={}, speedScale={:.3f}, ws={})",
						leftTwoHandWeap->GetFormID(), leftTwoHandWeap->GetName(), leftOneHand,
						g_leftSwingSpeedScale.load(std::memory_order_acquire),
						static_cast<int>(lws));
					if (g_tracked == leftTwoHandWeap->GetFormID()) {
						SKSE::GetTaskInterface()->AddTask([] {
							auto* player = RE::PlayerCharacter::GetSingleton();
							auto* tracked = g_tracked ? RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_tracked) : nullptr;
							ReassertOneHandGraph(player, tracked, true);
						});
					}
				}
			} else if (isPlayer && g_leftTracked) {
				auto* leftObj = a_actor->GetEquippedObject(true);
				if (!leftObj || leftObj->GetFormID() != g_leftTracked) {
					ClearLeftTracked();
				}
			}
			if (!preservedLeft.empty()) {
				ScheduleRestoreLeftHand(preservedLeft);
			}
			if (directOneHandWeap) {
				if (a_actor->GetEquippedObject(false) == directOneHandWeap) {
					ShiftProcessEquipSlots(a_actor, directOneHandWeap, g_slots.right);
					if (auto* process = a_actor->GetActorRuntimeData().currentProcess) {
						process->equippedObjects[RE::AIProcess::Hands::kRight] = directOneHandWeap;
						if (process->equippedObjects[RE::AIProcess::Hands::kLeft] == directOneHandWeap &&
							g_leftTracked != directOneHandWeap->GetFormID()) {
							process->equippedObjects[RE::AIProcess::Hands::kLeft] = nullptr;
						}
					}
					if (!directBackDraw) {
						a_actor->SetGraphVariableInt("iGripSwitchMode", 1);
						if (!directOneHandWeap->IsBound()) {
							ScheduleSheathPlacement(directOneHandWeap->GetFormID(), false);
						}
					} else {
						StandaloneBackDraw::ScheduleDirectEquipRestore(directOneHandWeap->GetFormID());
					}
					Diag::Trace("equipped {} 1H weapon {:08X} '{}' directly in 1H grip (type={})",
						directAutoSwitched ? "auto-grip" : "remembered",
						directOneHandWeap->GetFormID(), directOneHandWeap->GetName(), directOneHandType);
					if (directAutoSwitched) {
						Notify("One-handed grip");
					}
				} else {
					g_armed.store(0);
					g_tracked = 0;
					g_autoSwitched = false;
					g_oarOneHandType.store(0, std::memory_order_release);
					g_trackedTwoHandType.store(0, std::memory_order_release);
					g_swingSpeedScale.store(1.0f, std::memory_order_release);
					a_actor->SetGraphVariableInt("iGripSwitchMode", 0);
				}
			} else if (protectTracked) {
				const bool notifyGraph = !a_object || a_object->As<RE::TESObjectWEAP>() == nullptr;
				SKSE::GetTaskInterface()->AddTask([notifyGraph] {
					auto* player = RE::PlayerCharacter::GetSingleton();
					auto* tracked = g_tracked ? RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_tracked) : nullptr;
					ReassertOneHandGraph(player, tracked, notifyGraph);
				});
			}
		}

		bool IsWeaponAttachedToHand(RE::Actor* a_actor, RE::TESObjectWEAP* a_weap)
		{
			if (!a_actor || !a_weap) return false;
			const auto& biped = a_actor->GetCurrentBiped();
			if (!biped) return false;
			const auto& obj = biped->objects[RE::BIPED_OBJECTS::kTwoHandMelee];
			if (obj.item != a_weap || !obj.partClone) return false;
			auto* parent = obj.partClone->parent;
			return parent && parent->name == "WEAPON";
		}

		void TryApplyRememberedGrip(RE::FormID a_weapId, std::uint64_t a_seq, int a_retriesLeft, const char* a_source)
		{
			if (g_rememberSeq.load() != a_seq || !Settings::Get().rememberGrip || !g_slots.ready() || g_armed || g_tracked) {
				return;
			}
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* weap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(a_weapId);
			if (!player || !weap || weap->IsBound() || !g_remembered1H.contains(a_weapId)) {
				return;
			}
			if (player->GetEquippedObject(false) != weap || weap->GetEquipSlot() != g_slots.both) {
				return;
			}

			const auto ws = player->AsActorState()->GetWeaponState();
			if (ws == RE::WEAPON_STATE::kWantToSheathe || ws == RE::WEAPON_STATE::kSheathing) {
				return;
			}

			if (ws == RE::WEAPON_STATE::kSheathed) {
				g_armed = a_weapId;
				EnterOneHandedGrip(player, true, false);
				if (IsHipSheatheActive()) {
					MoveSheathedWeaponNode(player, weap, true);
				}
				Diag::Trace("applied remembered 1H grip while sheathed for {:08X} '{}' ({})",
					a_weapId, weap->GetName(), a_source);
			} else {
				if (ws == RE::WEAPON_STATE::kDrawn) {
					RepairDrawAttachment(player, weap, false);
				}
				if (ws != RE::WEAPON_STATE::kDrawn || !IsWeaponAttachedToHand(player, weap)) {
					if (a_retriesLeft > 0) {
						AddDelayedTask(30, [a_weapId, a_seq, next = a_retriesLeft - 1, a_source] {
							TryApplyRememberedGrip(a_weapId, a_seq, next, a_source);
						});
					}
					return;
				}
				g_armed = a_weapId;
				EnterOneHandedGrip(player, true, true);
				Diag::Trace("applied remembered 1H grip for {:08X} '{}' ({})", a_weapId, weap->GetName(), a_source);
			}
		}

		void ScheduleRememberedGrip(RE::FormID a_weapId, int a_initialDelayMs, const char* a_source)
		{
			const auto seq = ++g_rememberSeq;
			AddDelayedTask(a_initialDelayMs, [a_weapId, seq, a_source] {
				TryApplyRememberedGrip(a_weapId, seq, 60, a_source);
			});
		}

		void TryReassertOnDraw(RE::FormID a_weapId, std::uint64_t a_seq, int a_retriesLeft)
		{
			if (g_rememberSeq.load() != a_seq || g_tracked != a_weapId || !g_slots.ready()) {
				return;
			}
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* weap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(a_weapId);
			if (!player || !weap || player->GetEquippedObject(false) != weap) {
				return;
			}
			const auto ws = player->AsActorState()->GetWeaponState();
			if (ws == RE::WEAPON_STATE::kSheathed ||
				ws == RE::WEAPON_STATE::kWantToSheathe ||
				ws == RE::WEAPON_STATE::kSheathing) {
				return;
			}
			if (ws == RE::WEAPON_STATE::kDrawn) {
				RepairDrawAttachment(player, weap, false);
			}
			if (ws != RE::WEAPON_STATE::kDrawn || !IsWeaponAttachedToHand(player, weap)) {
				if (a_retriesLeft > 0) {
					AddDelayedTask(30, [a_weapId, a_seq, next = a_retriesLeft - 1] {
						TryReassertOnDraw(a_weapId, a_seq, next);
					});
				}
				return;
			}
			g_allowTwoHandDrawUntilMs.store(0, std::memory_order_release);
			std::int32_t curMode = 0;
			player->GetGraphVariableInt("iGripSwitchMode", curMode);
			ReassertOneHandGraph(player, weap, curMode != 1);
		}

		void DispatchQueuedSheathe(RE::FormID a_id, bool a_isLeft, std::uint64_t a_until,
			RE::BSFixedString a_event, bool a_ready = false)
		{
			const auto pending = g_pendingSheatheUntilMs.load(std::memory_order_acquire);
			if (pending != a_until) return;
			if (::GetTickCount64() >= a_until) return;
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* equipped = player ? player->GetEquippedObject(a_isLeft) : nullptr;
			if (!equipped || equipped->GetFormID() != a_id) return;
			using State = RE::WEAPON_STATE;
			const auto ws = player->AsActorState()->GetWeaponState();
			if (ws == State::kSheathed) return;
			const auto* camera = RE::PlayerCamera::GetSingleton();
			const bool thirdPersonOnly = camera && camera->IsInThirdPerson();
			if (HasActiveClip(player, [](const char* name) { return ContainsCaseInsensitive(name, "_unequip"); }, thirdPersonOnly)) return;
			const bool ready = ws != State::kDrawing && ws != State::kWantToDraw &&
				!HasActiveEquipClip(player, false, true, thirdPersonOnly);
			if (!ready || !a_ready) {
				AddDelayedTask(25, [a_id, a_isLeft, a_until, a_event, ready] {
					DispatchQueuedSheathe(a_id, a_isLeft, a_until, a_event, ready);
				});
				return;
			}
			if (g_pendingSheatheUntilMs.compare_exchange_strong(a_until, 0, std::memory_order_acq_rel)) {
				Diag::Trace("rapid-sheathe: dispatching queued sheathe (ws={})", static_cast<int>(ws));
				if (ws == State::kDrawn && a_event == "Unequip") {
					player->DrawWeaponMagicHands(false);
				} else if (!StandaloneBackDraw::TryNotify(player, a_event, true, thirdPersonOnly).has_value()) {
					// The engine can enter kSheathing without starting an unequip clip.
					player->NotifyAnimationGraph(a_event);
				}
			}
		}

		void ResumeNativeSheatheInThirdPerson(RE::FormID a_id, RE::BSFixedString a_event, std::uint64_t a_seq,
			std::uint64_t a_until, bool a_cleanThirdPerson = false)
		{
			if (g_nativeSheatheSeq.load(std::memory_order_acquire) != a_seq || ::GetTickCount64() >= a_until) return;
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* equipped = player ? player->GetEquippedObject(false) : nullptr;
			if (!equipped || equipped->GetFormID() != a_id || player->GetEquippedObject(true) != equipped ||
				g_tracked || g_leftTracked || player->IsInKillMove() ||
				player->AsActorState()->GetWeaponState() != RE::WEAPON_STATE::kSheathing) return;
			if (auto* ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused()) return;

			bool equipping = false;
			const bool nativeThirdPersonSheathe = HasActiveClip(player, [&equipping](const char* a_name) {
				equipping |= ContainsCaseInsensitive(a_name, "_equip");
				return ContainsCaseInsensitive(a_name, "_unequip");
			}, true);
			if (nativeThirdPersonSheathe) return;
			auto* camera = RE::PlayerCamera::GetSingleton();
			const bool cleanThirdPerson = camera && camera->IsInThirdPerson() && !equipping;
			if (!cleanThirdPerson || !a_cleanThirdPerson) {
				AddDelayedTask(100, [a_id, a_event, a_seq, a_until, cleanThirdPerson] {
					ResumeNativeSheatheInThirdPerson(a_id, a_event, a_seq, a_until, cleanThirdPerson);
				});
				return;
			}
			// Leaving 1P can abandon its unequip clip without clearing kSheathing. The 3P graph
			// can start a fresh unequip once its own weapon transitions are clear.
			if (g_nativeSheatheSeq.compare_exchange_strong(a_seq, a_seq + 1, std::memory_order_acq_rel)) {
				const bool accepted = g_playerNotifyAnimGraph(player, a_event);
				Diag::Trace("pov-sheathe: replayed interrupted '{}' in third person (accepted={})", a_event.c_str(), accepted);
			}
		}

		class DrawAnimSink final : public RE::BSTEventSink<RE::BSAnimationGraphEvent>
		{
		public:
			static DrawAnimSink* GetSingleton()
			{
				static DrawAnimSink singleton;
				return &singleton;
			}

			RE::BSEventNotifyControl ProcessEvent(
				const RE::BSAnimationGraphEvent* a_event,
				RE::BSTEventSource<RE::BSAnimationGraphEvent>*) override
			{
				if (!a_event) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const bool isDraw = a_event->tag == "weaponDraw";
				const bool isSheathe = a_event->tag == "weaponSheathe";
				const bool isDrawOut = a_event->tag == "WeapEquip_Out" || a_event->tag == "WeapEquip_OutMoving";
				if (!isDraw && !isSheathe && !isDrawOut) {
					return RE::BSEventNotifyControl::kContinue;
				}
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (!player) {
					return RE::BSEventNotifyControl::kContinue;
				}
				if (isSheathe) {
					g_pendingSheatheUntilMs.store(0, std::memory_order_release);
					++g_nativeSheatheSeq;
				}
				if (g_leftTracked) {
					const auto leftId = g_leftTracked;
					if (isSheathe) {
						ScheduleSheathPlacement(leftId, true);
					} else if (isDraw) {
						ScheduleDrawAttachment(leftId, true);
					}
				}
				auto* rightObj = player->GetEquippedObject(false);
				auto* weap = rightObj ? rightObj->As<RE::TESObjectWEAP>() : nullptr;
				if (!weap) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const auto id = weap->GetFormID();
				if (isDraw && (weap->IsBow() || weap->IsCrossbow())) {
					ScheduleRangedLocomotionRefresh(id);
				}
				if (isSheathe) {
					g_allowTwoHandDrawUntilMs.store(0, std::memory_order_release);
					if (weap->IsBound()) {
						const auto* leftObj = player->GetEquippedObject(true);
						const RE::FormID preservedLeftId = (leftObj && leftObj != weap) ? leftObj->GetFormID() : 0;
						if (g_tracked == id || g_armed.load() == id) {
							g_boundSheatheDispelUntilMs.store(::GetTickCount64() + 2000, std::memory_order_release);
							if (!preservedLeftId) {
								ClearGripQuiet(player, weap, "bound weapon sheathed");
							}
						}
						// Safety net: if BoundItemEffect misses ActorInventoryEvent(kWeaponSheathed),
						// force-dispel once the actor reaches kSheathed and restore any left-hand item.
						AddDelayedTask(150, [id, preservedLeftId] {
							auto* p = RE::PlayerCharacter::GetSingleton();
							if (!p) return;
							if (p->AsActorState()->GetWeaponState() != RE::WEAPON_STATE::kSheathed) return;
							bool dispelledAny = false;
							if (auto* mt = p->AsMagicTarget()) {
								if (auto* list = mt->GetActiveEffectList()) {
									for (auto* eff : *list) {
										if (eff && eff->effect && eff->effect->baseEffect &&
											eff->effect->baseEffect->HasArchetype(RE::EffectArchetypes::ArchetypeID::kBoundWeapon) &&
											!eff->flags.any(RE::ActiveEffect::Flag::kInactive) &&
											!eff->flags.any(RE::ActiveEffect::Flag::kDispelled)) {
											if (eff->castingSource == RE::MagicSystem::CastingSource::kLeftHand) {
												eff->castingSource = RE::MagicSystem::CastingSource::kRightHand;
											}
											eff->Dispel(false);
											dispelledAny = true;
										}
									}
								}
							}
							if (g_tracked == id || g_armed.load() == id) {
								auto* w = RE::TESForm::LookupByID<RE::TESObjectWEAP>(id);
								ClearGripQuiet(p, w, "bound weapon sheathed (safety dispel)");
							}
							if (dispelledAny && preservedLeftId) {
								Diag::Trace("safety-dispelled bound 2H {:08X} on sheathe; restoring left {:08X}", id, preservedLeftId);
								AddDelayedTask(80, [preservedLeftId] {
									if (auto* pl = RE::PlayerCharacter::GetSingleton()) {
										RestorePreservedLeftHand(pl, preservedLeftId);
									}
								});
							}
						});
					} else if (g_tracked == id || (Settings::Get().rememberGrip && g_remembered1H.contains(id))) {
						if (IsHipSheatheActive()) {
							ScheduleSheathPlacement(id, false);
						} else if (g_tracked == id) {
							// 2H back-sheathe finished; restore 1H graph vars while sheathed so the next draw
							// runs in 1H mode (preserving shield, magic, torch, and moving-draw animations).
							SKSE::GetTaskInterface()->AddTask([id] {
								auto* p = RE::PlayerCharacter::GetSingleton();
								auto* w = RE::TESForm::LookupByID<RE::TESObjectWEAP>(id);
								if (!p || !w || g_tracked != id || p->GetEquippedObject(false) != w) {
									return;
								}
								const auto ws = p->AsActorState()->GetWeaponState();
								if (ws == RE::WEAPON_STATE::kSheathed || ws == RE::WEAPON_STATE::kSheathing) {
									const auto oneHandInt = static_cast<std::int32_t>(OneHandAnimType(w));
									p->SetGraphVariableInt("iGripSwitchMode", 1);
									p->SetGraphVariableInt("iRightHandType", oneHandInt);
								}
							});
						}
					}
					return RE::BSEventNotifyControl::kContinue;
				}
				auto scheduleDeferredAutoGripApply = [](RE::FormID a_id, std::uint64_t a_defSeq, int a_initialDelayMs, const char* a_source) {
					auto tryApply = std::make_shared<std::function<void(int)>>();
					*tryApply = [a_id, a_defSeq, a_source, tryApply](int retriesLeft) {
						if (!g_deferredAutoGrip.load(std::memory_order_acquire) ||
						    g_deferredAutoGripSeq.load(std::memory_order_acquire) != a_defSeq ||
						    g_armed.load() != a_id || g_tracked != 0) {
							return;
						}
						if (auto* ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused()) {
							AddDelayedTask(40, [tryApply, retriesLeft] { (*tryApply)(retriesLeft); });
							return;
						}
						auto* p = RE::PlayerCharacter::GetSingleton();
						auto* w = RE::TESForm::LookupByID<RE::TESObjectWEAP>(a_id);
						if (!p || !w || p->GetEquippedObject(false) != w || !HasValidLeftHandItem(p, w)) {
							g_deferredAutoGrip.store(false, std::memory_order_release);
							++g_deferredAutoGripSeq;
							g_armed.store(0, std::memory_order_release);
							g_autoSwitched = false;
							return;
						}
						if (p->AsActorState()->GetWeaponState() != RE::WEAPON_STATE::kDrawn ||
						    !IsWeaponAttachedToHand(p, w) || HasActiveEquipClip(p, true)) {
							if (retriesLeft > 0) {
								AddDelayedTask(35, [tryApply, next = retriesLeft - 1] { (*tryApply)(next); });
							}
							return;
						}
						if (!g_deferredAutoGrip.exchange(false, std::memory_order_acq_rel)) {
							return;
						}
						EnterOneHandedGrip(p, true);
						ScheduleLocomotionRefresh(a_id, true, 180, true);
						Diag::Trace("auto-grip: applied deferred 1H for {:08X} '{}' ({})", a_id, w->GetName(), a_source);
						Notify("One-handed grip");
					};
					if (a_initialDelayMs <= 0) {
						SKSE::GetTaskInterface()->AddTask([tryApply] { (*tryApply)(75); });
					} else {
						AddDelayedTask(a_initialDelayMs, [tryApply] { (*tryApply)(75); });
					}
				};
				if (isDrawOut) {
					const bool firePendingSheathe =
						g_pendingSheatheUntilMs.load(std::memory_order_acquire) > ::GetTickCount64();
					if (g_deferredAutoGrip.load(std::memory_order_acquire) && g_armed.load() == id && g_tracked == 0) {
						const auto defSeq = g_deferredAutoGripSeq.load(std::memory_order_acquire);
						scheduleDeferredAutoGripApply(id, defSeq, 0, a_event->tag.c_str());
						return RE::BSEventNotifyControl::kContinue;
					}
					if (!firePendingSheathe && g_tracked == id && GetPlacementMode() == PlacementMode::StandaloneBack &&
						g_allowTwoHandDrawUntilMs.load(std::memory_order_acquire) != 0) {
						if (!StandaloneBackDraw::g_skipBackDrawEventRestoreForTest.load(std::memory_order_acquire)) {
							StandaloneBackDraw::ScheduleRestore(id, std::string(a_event->tag.c_str()), 0, true);
						}
					} else if (!firePendingSheathe && IsSwitchableTwoHand(weap) &&
						g_allowTwoHandDrawUntilMs.load(std::memory_order_acquire) == 0) {
						ScheduleLocomotionRefresh(id, g_tracked == id, 40);
					}
					return RE::BSEventNotifyControl::kContinue;
				}
				ScheduleDrawAttachment(id, false);
				if (g_tracked == id) {
					const auto allowUntil = g_allowTwoHandDrawUntilMs.load(std::memory_order_acquire);
					if (GetPlacementMode() != PlacementMode::StandaloneBack || allowUntil == 0) {
						const auto seq = ++g_rememberSeq;
						AddDelayedTask(40, [id, seq] { TryReassertOnDraw(id, seq, 60); });
					} else {
						if (allowUntil == (std::numeric_limits<std::uint64_t>::max)()) {
							g_allowTwoHandDrawUntilMs.store(::GetTickCount64() + 2500, std::memory_order_release);
						}
						if (!StandaloneBackDraw::g_skipBackDrawEventRestoreForTest.load(std::memory_order_acquire)) {
							StandaloneBackDraw::ScheduleRestore(id, "weaponDraw", 100, false);
						}
					}
				} else if (g_deferredAutoGrip.load(std::memory_order_acquire) && g_armed.load() == id && g_tracked == 0) {
					const auto defSeq = g_deferredAutoGripSeq.load(std::memory_order_acquire);
					scheduleDeferredAutoGripApply(id, defSeq, 100, "weaponDraw");
				} else if (!g_armed && !g_tracked && Settings::Get().rememberGrip &&
				           !weap->IsBound() && g_remembered1H.contains(id)) {
					ScheduleRememberedGrip(id, 40, "weaponDraw");
				}
				if (IsSwitchableTwoHand(weap)) {
					ScheduleLocomotionRefresh(id, g_tracked == id, 60);
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		void OnSpell(RE::ActorEquipManager* a_manager, RE::Actor* a_actor, RE::SpellItem* a_spell,
			const EquipSpellSlot* a_slotWrap)
		{
			struct EquipSpellGuard {
				bool prev;
				EquipSpellGuard() : prev(g_inEquipSpell) { g_inEquipSpell = true; }
				~EquipSpellGuard() { g_inEquipSpell = prev; }
			} equipSpellGuard;
			const RE::BGSEquipSlot* a_slot = a_slotWrap ? a_slotWrap->slot : nullptr;
			const bool isPlayer = a_actor == RE::PlayerCharacter::GetSingleton();
			if (isPlayer) {
				Diag::LogEquipSpell(a_spell, a_slot, g_armed.load(), g_tracked);
			}
			const bool isRight = isPlayer && a_spell && g_slots.ready() &&
			                     a_slot && a_slot->GetFormID() == g_slots.right->GetFormID();
			const bool isLeft = isPlayer && a_spell && g_slots.ready() &&
			                    a_slot && a_slot->GetFormID() == g_slots.left->GetFormID();
			const bool isBoth = isPlayer && a_spell && g_slots.ready() &&
			                    ((a_slot && a_slot->GetFormID() == g_slots.both->GetFormID()) ||
			                     (a_spell->GetEquipSlot() == g_slots.both));
			if (isLeft || isBoth) {
				++g_preserveLeftSeq;
			}
			if (isBoth && g_leftTracked) {
				UnequipLeftTrackedForSwitch(a_actor);
			}
			RE::TESObjectWEAP* protectTracked = nullptr;
			PreservedLeftHand  preservedLeft;
			if (isPlayer && (g_armed || g_tracked) && a_spell && g_slots.ready()) {
				if (g_tracked && isRight && g_inLeftEquip) {
					Diag::Trace("blocked vanilla auto-restore of spell '{}' into RightHand while in 1H grip",
						a_spell->GetName());
					return;
				}
				if (g_tracked && isLeft && !isBoth) {
					++g_autoRevertSeq;
				}
				if (isRight || isBoth) {
					const auto rightId = g_tracked ? g_tracked : g_armed.load();
					auto* trackedWeap = rightId ? RE::TESForm::LookupByID<RE::TESObjectWEAP>(rightId) : nullptr;
					if (isRight && !isBoth && trackedWeap) {
						preservedLeft = CapturePreservedLeftHand(a_actor, trackedWeap);
					}
					if (trackedWeap && !trackedWeap->IsBound()) {
						UnequipRightTrackedForSwitch(a_actor, trackedWeap);
					}
					if (g_armed || g_tracked) {
						ResetGripForSwitch(a_actor, "right/both spell equipped");
					}
				} else if (g_tracked || g_deferredAutoGrip.load(std::memory_order_acquire)) {
					protectTracked = RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_tracked ? g_tracked : g_armed.load());
				}
			} else if (isPlayer && !g_armed && !g_tracked && Settings::Get().autoGripSwitch && a_spell && g_slots.ready()) {
				if (isLeft && !isBoth) {
					auto* rightObj = a_actor->GetEquippedObject(false);
					auto* rightWeap = rightObj ? rightObj->As<RE::TESObjectWEAP>() : nullptr;
					if (IsSwitchableTwoHand(rightWeap)) {
						++g_autoRevertSeq;
						const auto ws = a_actor->AsActorState()->GetWeaponState();
						const bool sheathed = ws == RE::WEAPON_STATE::kSheathed ||
						                      ws == RE::WEAPON_STATE::kWantToSheathe ||
						                      ws == RE::WEAPON_STATE::kSheathing;
						const auto placement = GetPlacementMode();
						const bool deferForDraw = sheathed ||
							(placement == PlacementMode::StandaloneBack && !IsWeaponAttachedToHand(a_actor, rightWeap));
						if (placement != PlacementMode::IedManaged && deferForDraw && !rightWeap->IsBound()) {
							ArmDeferredAutoGrip(a_actor, rightWeap, a_spell->GetName());
							protectTracked = rightWeap;
						} else {
							g_armed = rightWeap->GetFormID();
							g_autoSwitched = true;
							EnterOneHandedGrip(a_actor, true);
							if (sheathed) {
								if (IsHipSheatheActive()) {
									ScheduleSheathPlacement(rightWeap->GetFormID(), false);
								}
							} else {
								ScheduleLocomotionRefresh(rightWeap->GetFormID(), true, 40, true);
							}
							protectTracked = rightWeap;
							Diag::Trace("auto-grip: switched {:08X} '{}' to 1H for left-hand spell '{}' (sheathed={})",
								rightWeap->GetFormID(), rightWeap->GetName(), a_spell->GetName(), sheathed);
							Notify("One-handed grip");
						}
					}
				}
			}
			const bool isLeftSpellCall = isPlayer && g_tracked && a_spell && g_slots.ready() && isLeft;
			{
				struct LeftEquipGuard {
					bool prev;
					explicit LeftEquipGuard(bool a_set) : prev(g_inLeftEquip) { if (a_set) g_inLeftEquip = true; }
					~LeftEquipGuard() { g_inLeftEquip = prev; }
				} leftEquipGuard(isLeftSpellCall);
				struct TargetRightGuard {
					bool prev;
					explicit TargetRightGuard(bool a_set) : prev(g_unequipTargetRight) { if (a_set) g_unequipTargetRight = true; }
					~TargetRightGuard() { g_unequipTargetRight = prev; }
				} targetRightGuard(isRight && !isBoth);
				ScopedRightHandSlot guard(protectTracked, g_slots.right);
				g_doEquipSpell(a_manager, a_actor, a_spell, a_slotWrap);
			}
			if (!preservedLeft.empty()) {
				ScheduleRestoreLeftHand(preservedLeft);
			}
			if (protectTracked) {
				SKSE::GetTaskInterface()->AddTask([] {
					auto* player = RE::PlayerCharacter::GetSingleton();
					auto* tracked = g_tracked ? RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_tracked) : nullptr;
					ReassertOneHandGraph(player, tracked, true);
				});
			}
		}

		using BoundProcessEventFn = RE::BSEventNotifyControl (*)(
			RE::BSTEventSink<RE::ActorInventoryEvent>*,
			const RE::ActorInventoryEvent*,
			RE::BSTEventSource<RE::ActorInventoryEvent>*);
		BoundProcessEventFn g_boundProcessEvent{};

		void RestorePreservedLeftHand(RE::Actor* a_player, RE::FormID a_leftId)
		{
			if (!a_player || !a_leftId) return;
			auto* form = RE::TESForm::LookupByID(a_leftId);
			if (!form) return;
			std::int32_t leftType = 0;
			if (form->As<RE::TESObjectLIGH>()) {
				leftType = 11;
			} else if (auto* armor = form->As<RE::TESObjectARMO>();
			           armor && armor->HasPartOf(RE::BIPED_MODEL::BipedObjectSlot::kShield)) {
				leftType = 10;
			} else if (auto* weap = form->As<RE::TESObjectWEAP>()) {
				leftType = static_cast<std::int32_t>(weap->weaponData.animationType.get());
			} else if (form->As<RE::SpellItem>()) {
				leftType = 9;
			}
			if (leftType == 0) return;

			bool stillEquipped = a_player->GetEquippedObject(true) == form;
			if (!stillEquipped) {
				if (auto* inv = a_player->GetInventoryChanges(); inv && inv->entryList) {
					for (auto* entry : *inv->entryList) {
						if (entry && entry->object == form && entry->IsWorn()) {
							stillEquipped = true;
							break;
						}
					}
				}
			}
			if (!stillEquipped) return;

			if (auto* process = a_player->GetActorRuntimeData().currentProcess) {
				if (process->equippedObjects[RE::AIProcess::Hands::kLeft] != form) {
					process->equippedObjects[RE::AIProcess::Hands::kLeft] = form;
				}
			}
			std::int32_t curLt = 0;
			a_player->GetGraphVariableInt("iLeftHandType", curLt);
			if (curLt != leftType) {
				a_player->SetGraphVariableInt("iLeftHandType", leftType);
				a_player->SetGraphVariableInt("iLeftHandEquipped", leftType);
				Diag::Trace("preserved left-hand {:08X} '{}' (lt {} -> {}) after bound dispel",
					a_leftId, form->GetName(), curLt, leftType);
			}
		}

		RE::BSEventNotifyControl OnBoundInventoryEvent(
			RE::BSTEventSink<RE::ActorInventoryEvent>* a_sink,
			const RE::ActorInventoryEvent* a_event,
			RE::BSTEventSource<RE::ActorInventoryEvent>* a_source)
		{
			if (a_sink && a_event) {
				auto* effect = static_cast<RE::BoundItemEffect*>(a_sink);
				auto* actor = effect->GetTargetActor();
				if (actor && actor == RE::PlayerCharacter::GetSingleton()) {
					const bool isLeftHand = static_cast<std::uint8_t>(a_event->equipIndex) != 0;
					const int ev = static_cast<int>(a_event->event);
					const bool inSheatheWindow = ::GetTickCount64() < g_boundSheatheDispelUntilMs.load(std::memory_order_acquire);
					auto* trackedWeap = g_tracked ? RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_tracked) : nullptr;
					const bool trackedBound = trackedWeap && trackedWeap->IsBound();
					if (trackedBound || (ev == 2 && inSheatheWindow)) {
						Diag::Trace("BoundItemEffect::ProcessEvent event={} left={} castingSource={} tracked={:08X} sheatheWin={}",
							ev, isLeftHand, static_cast<int>(effect->castingSource), g_tracked, inSheatheWindow);
						if (ev == 2) {
							RE::FormID preservedLeftId = 0;
							RE::FormID trackedId = 0;
							if (trackedBound) {
								trackedId = trackedWeap->GetFormID();
								g_boundSheatheDispelUntilMs.store(::GetTickCount64() + 2000, std::memory_order_release);
								if (auto* leftObj = actor->GetEquippedObject(true); leftObj && leftObj != trackedWeap) {
									preservedLeftId = leftObj->GetFormID();
								} else {
									ClearGripQuiet(actor, trackedWeap, "bound weapon sheathed (inv)");
								}
							}
							if (effect->castingSource == RE::MagicSystem::CastingSource::kLeftHand) {
								auto* rightObj = actor->GetEquippedObject(false);
								auto* rightWeap = rightObj ? rightObj->As<RE::TESObjectWEAP>() : nullptr;
								if (trackedBound || (rightWeap && rightWeap->IsBound())) {
									effect->castingSource = RE::MagicSystem::CastingSource::kRightHand;
								}
							}
							effect->Dispel(false);
							if (preservedLeftId) {
								AddDelayedTask(80, [trackedId, preservedLeftId] {
									auto* player = RE::PlayerCharacter::GetSingleton();
									if (!player) return;
									if (g_tracked == trackedId || g_armed.load() == trackedId) {
										auto* w = RE::TESForm::LookupByID<RE::TESObjectWEAP>(trackedId);
										ClearGripQuiet(player, w, "bound weapon sheathed (post-dispel)");
									}
									RestorePreservedLeftHand(player, preservedLeftId);
								});
							}
						} else if (trackedBound && isLeftHand) {
							Diag::Trace("blocked BoundItemEffect dispel for left-hand equip while in 1H grip");
							return RE::BSEventNotifyControl::kContinue;
						}
					}
				}
			}
			return g_boundProcessEvent(a_sink, a_event, a_source);
		}

		using GetActorValueFn = float (*)(const RE::ActorValueOwner*, RE::ActorValue);
		GetActorValueFn g_playerGetAV{};

		float OnPlayerGetActorValue(const RE::ActorValueOwner* a_this, RE::ActorValue a_av)
		{
			const float val = g_playerGetAV(a_this, a_av);
			if (a_av == RE::ActorValue::kWeaponSpeedMult) {
				const float scale = g_swingSpeedScale.load(std::memory_order_acquire);
				if (scale != 1.0f) {
					return (val > 0.0f ? val : 1.0f) * scale;
				}
			}
			if (a_av == RE::ActorValue::kLeftWeaponSpeedMultiply) {
				const float scale = g_leftSwingSpeedScale.load(std::memory_order_acquire);
				if (scale != 1.0f) {
					return (val > 0.0f ? val : 1.0f) * scale;
				}
			}
			return val;
		}

		void InstallPlayerAVHook()
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player) return;
			auto* avo = player->AsActorValueOwner();
			if (!avo) return;
			auto* vtbl = *reinterpret_cast<std::uintptr_t**>(avo);
			auto* slotPtr = &vtbl[1];
			DWORD oldProt = 0;
			if (::VirtualProtect(slotPtr, sizeof(std::uintptr_t), PAGE_READWRITE, &oldProt)) {
				g_playerGetAV = reinterpret_cast<GetActorValueFn>(*slotPtr);
				*slotPtr = reinterpret_cast<std::uintptr_t>(OnPlayerGetActorValue);
				::VirtualProtect(slotPtr, sizeof(std::uintptr_t), oldProt, &oldProt);
				SKSE::log::info("hooked PlayerCharacter::ActorValueOwner::GetActorValue (player-only swing speed)");
			}
		}
		using ClipActivateFn = void (*)(RE::hkbClipGenerator*, const RE::hkbContext&);
		ClipActivateFn g_clipActivate{};


		void OnClipGeneratorActivate(RE::hkbClipGenerator* a_this, const RE::hkbContext& a_context)
		{
			// Vanilla 1hm_behavior.hkx leaves variableBindingSet == null on several directional/standing
			// left-hand, dual-wield, and 1H power-attack clips (DW_AttackPowerBack/Left/Right,
			// DW1HM1HMBlockBashPower, 1HMLeftHand_AttackPower*, 1HM_AttackPower* intro/outro/sprint).
			// Those clips ignore weaponSpeedMult / leftWeaponSpeedMult and play at hardcoded 1.0x.
			// Scale playbackSpeed on the player's cloned clip instances to match the active 2H grip speed,
			// and restore 1.0f when no 2H grip is active in that hand.
			if (a_this && !a_this->variableBindingSet.get() && a_context.character) {
				const char* anim = a_this->animationName.c_str();
				if (anim && *anim) {
					const bool isLeftPower =
						ContainsCaseInsensitive(anim, "DW_AttackPower") ||
						ContainsCaseInsensitive(anim, "DW1HM1HMBlockBashPower") ||
						ContainsCaseInsensitive(anim, "1HMLeftHand_AttackPower") ||
						ContainsCaseInsensitive(anim, "AttackPowerLeftHand");
					const bool isRightPower = !isLeftPower && (
						ContainsCaseInsensitive(anim, "1HM_AttackPower") ||
						ContainsCaseInsensitive(anim, "1HM_SneakAttackPower"));

					if (isLeftPower || isRightPower) {
						if (auto* player = RE::PlayerCharacter::GetSingleton()) {
							RE::BSTSmartPointer<RE::BSAnimationGraphManager> mgr;
							if (player->GetAnimationGraphManager(mgr) && mgr) {
								RE::BShkbAnimationGraph* matchedGraph = nullptr;
								for (auto& g : mgr->graphs) {
									if (g && &g->characterInstance == a_context.character) {
										matchedGraph = g.get();
										break;
									}
								}
								if (matchedGraph) {
									if (isLeftPower) {
										const float leftScale = g_leftSwingSpeedScale.load(std::memory_order_acquire);
										if (leftScale != 1.0f) {
											float spd = 0.0f;
											static const RE::BSFixedString kLeftSpeedVar("leftWeaponSpeedMult");
											matchedGraph->GetGraphVariableFloat(kLeftSpeedVar, spd);
											if (spd <= 0.05f) {
												spd = leftScale;
											}
											a_this->playbackSpeed = std::clamp(spd, 0.25f, 2.0f);
											Diag::Trace("clip speed '{}': left-2H playbackSpeed={:.3f}", anim, a_this->playbackSpeed);
										} else if (a_this->playbackSpeed != 1.0f) {
											a_this->playbackSpeed = 1.0f;
										}
									} else {
										const float rightScale = g_swingSpeedScale.load(std::memory_order_acquire);
										if (rightScale != 1.0f) {
											float spd = 0.0f;
											static const RE::BSFixedString kRightSpeedVar("weaponSpeedMult");
											matchedGraph->GetGraphVariableFloat(kRightSpeedVar, spd);
											if (spd <= 0.05f) {
												spd = rightScale;
											}
											a_this->playbackSpeed = std::clamp(spd, 0.25f, 2.0f);
											Diag::Trace("clip speed '{}': right-2H playbackSpeed={:.3f}", anim, a_this->playbackSpeed);
										} else if (a_this->playbackSpeed != 1.0f) {
											a_this->playbackSpeed = 1.0f;
										}
									}
								}
							}
						}
					}
				}
			}
			g_clipActivate(a_this, a_context);
			// Cold-cache attack clips inside a FLAG_SYNC hkbBlenderGenerator (e.g. 2HW_WalkFwdAttackRight /
			// 2HW_RunFwdAttackRight after a sheathed draw or grip revert) queue an async load (userData == 8)
			// and return unbound on frame 0. One frame later hkbClipGenerator::Update loads the clip and
			// re-calls Activate(), resetting localTime=0 out of sync with the blender and firing duplicate
			// preHitFrame/weaponSwing/HitFrame events. Finish the sub-ms load before Activate() returns so
			// FLAG_SYNC binds the clip on frame 0.
			if (a_this && a_this->userData == 8 && a_context.character) {
				const char* anim = a_this->animationName.c_str();
				if (anim && ContainsCaseInsensitive(anim, "Attack")) {
					if (auto* player = RE::PlayerCharacter::GetSingleton()) {
						RE::BSTSmartPointer<RE::BSAnimationGraphManager> mgr;
						if (player->GetAnimationGraphManager(mgr) && mgr) {
							bool isPlayerGraph = false;
							for (auto& g : mgr->graphs) {
								if (g && &g->characterInstance == a_context.character) {
									isPlayerGraph = true;
									break;
								}
							}
							if (isPlayerGraph) {
								if (auto* afm = RE::AnimationFileManagerSingleton::GetSingleton()) {
									const auto start = std::chrono::steady_clock::now();
									const auto deadline = start + std::chrono::milliseconds(50);
									while (a_this->userData == 8 && std::chrono::steady_clock::now() < deadline) {
										if (afm->Load(a_context, a_this, nullptr)) {
											g_clipActivate(a_this, a_context);
											const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
												std::chrono::steady_clock::now() - start).count();
											Diag::Trace("sync-loaded cold attack clip '{}' ({}ms)", anim, ms);
											break;
										}
										std::this_thread::yield();
									}
								}
							}
						}
					}
				}
			}
		}

		void InstallClipSpeedHook()
		{
			REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_hkbClipGenerator[0] };
			g_clipActivate = reinterpret_cast<ClipActivateFn>(
				vtbl.write_vfunc(0x04, reinterpret_cast<std::uintptr_t>(OnClipGeneratorActivate)));
			if (g_clipActivate) {
				SKSE::log::info("hooked hkbClipGenerator::Activate (unbound power-attack swing speed)");
			}
		}

		using AttackBlockProcessButtonFn = void (*)(RE::AttackBlockHandler*, RE::ButtonEvent*, RE::PlayerControlsData*);
		AttackBlockProcessButtonFn g_attackBlockProcessButton{};

		void OnAttackBlockProcessButton(
			RE::AttackBlockHandler* a_this,
			RE::ButtonEvent* a_event,
			RE::PlayerControlsData* a_data)
		{
			RE::TESObjectWEAP* scopedWeap = nullptr;
			RE::WEAPON_TYPE savedAnimType{};
			RE::BGSEquipSlot* savedSlot = nullptr;
			RE::TESObjectWEAP* scopedLeftWeap = nullptr;
			RE::WEAPON_TYPE savedLeftAnimType{};
			RE::BGSEquipSlot* savedLeftSlot = nullptr;
			if ((g_tracked || g_leftTracked) && g_slots.ready()) {
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (player && player->AsActorState()->GetWeaponState() == RE::WEAPON_STATE::kDrawn) {
					if (g_tracked) {
						auto* weap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_tracked);
						if (weap && player->GetEquippedObject(false) == weap) {
							scopedWeap = weap;
							savedAnimType = weap->weaponData.animationType.get();
							savedSlot = weap->GetEquipSlot();
							weap->weaponData.animationType = OneHandAnimType(weap);
							weap->SetEquipSlot(g_slots.right);
						}
					}
					if (g_leftTracked) {
						auto* lweap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_leftTracked);
						if (lweap && lweap != scopedWeap && player->GetEquippedObject(true) == lweap) {
							scopedLeftWeap = lweap;
							savedLeftAnimType = lweap->weaponData.animationType.get();
							savedLeftSlot = lweap->GetEquipSlot();
							lweap->weaponData.animationType = OneHandAnimType(lweap, true);
							lweap->SetEquipSlot(g_slots.left);
						}
					}
				}
			}
			g_attackBlockProcessButton(a_this, a_event, a_data);
			if (scopedLeftWeap) {
				scopedLeftWeap->weaponData.animationType = savedLeftAnimType;
				if (savedLeftSlot) {
					scopedLeftWeap->SetEquipSlot(savedLeftSlot);
				}
			}
			if (scopedWeap) {
				scopedWeap->weaponData.animationType = savedAnimType;
				if (savedSlot) {
					scopedWeap->SetEquipSlot(savedSlot);
				}
			}
		}

		void InstallAttackBlockHook()
		{
			const std::size_t idx = REL::VersionShift(
				0x04, RE::PlayerInputHandler::kAE1799AddedVFuncCount, SKSE::RUNTIME_SSE_1_7_99);
			REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_AttackBlockHandler[0] };
			g_attackBlockProcessButton = reinterpret_cast<AttackBlockProcessButtonFn>(
				vtbl.write_vfunc(idx, reinterpret_cast<std::uintptr_t>(OnAttackBlockProcessButton)));
			if (g_attackBlockProcessButton) {
				SKSE::log::info("hooked AttackBlockHandler::ProcessButton (slot 0x{:X}, player-only 1H block)", idx);
			}
		}

		RE::FormID GetIedRightGripId() noexcept
		{
			return g_tracked ? g_tracked :
				(g_deferredAutoGrip.load(std::memory_order_acquire) ? g_armed.load(std::memory_order_acquire) : 0);
		}

		bool IsTrackedIedHipWeapon(RE::PlayerCharacter* a_player)
		{
			const auto rightId = GetIedRightGripId();
			if (!(rightId || g_leftTracked) || GetPlacementMode() != PlacementMode::IedManaged) return false;
			auto atHip = [a_player](RE::FormID a_id, bool a_left) {
				if (!a_id) return false;
				auto* form = a_player->GetEquippedObject(a_left);
				auto* weapon = form && form->GetFormID() == a_id ? form->As<RE::TESObjectWEAP>() : nullptr;
				return weapon && IedCompat::IsWeaponAtHip(a_player, weapon, a_left);
			};
			return atHip(rightId, false) || atHip(g_leftTracked, true);
		}

		using ReadyWeaponProcessButtonFn = void (*)(RE::ReadyWeaponHandler*, RE::ButtonEvent*, RE::PlayerControlsData*);
		ReadyWeaponProcessButtonFn g_readyWeaponProcessButton{};

		void OnReadyWeaponProcessButton(
			RE::ReadyWeaponHandler* a_this, RE::ButtonEvent* a_event, RE::PlayerControlsData* a_data)
		{
			if (a_event->IsPressed()) {
				if (auto* player = RE::PlayerCharacter::GetSingleton(); player && IsTrackedIedHipWeapon(player)) {
					using State = RE::WEAPON_STATE;
					const auto state = player->AsActorState()->GetWeaponState();
					if (!a_event->IsDown() || (state != State::kDrawn && state != State::kSheathed)) return;
					// The native handler leaves the settled weapon state synchronously. The graph can
					// mark the next state settled before the transition clip has finished blending.
					auto* camera = RE::PlayerCamera::GetSingleton();
					if (HasActiveWeaponTransitionClip(player, !(camera && camera->IsInFirstPerson()))) return;
				}
			}
			g_readyWeaponProcessButton(a_this, a_event, a_data);
		}

		void InstallReadyWeaponHook()
		{
			const std::size_t idx = REL::Module::IsVR() ? 0x06 : REL::VersionShift(
				0x04, RE::PlayerInputHandler::kAE1799AddedVFuncCount, SKSE::RUNTIME_SSE_1_7_99);
			REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_ReadyWeaponHandler[0] };
			g_readyWeaponProcessButton = reinterpret_cast<ReadyWeaponProcessButtonFn>(
				vtbl.write_vfunc(idx, reinterpret_cast<std::uintptr_t>(OnReadyWeaponProcessButton)));
		}

		bool OnPlayerNotifyAnimationGraph(RE::IAnimationGraphManagerHolder* a_this, const RE::BSFixedString& a_eventName)
		{
			if (a_eventName == "MoveStart" &&
				::GetTickCount64() < g_suppressMoveStartUntilMs.load(std::memory_order_acquire)) {
				return false;
			}
			if (a_eventName == "WeapEquip" || a_eventName == "WeapSoloEquip") {
				g_pendingSheatheUntilMs.store(0, std::memory_order_release);
				++g_nativeSheatheSeq;
			}
			if ((g_tracked || g_leftTracked) && a_eventName == "WeapSoloEquip" && !g_inRangedEquip) {
				if (g_inLeftUnequip) {
					Diag::Trace("suppressed 'WeapSoloEquip' during left-hand 2H unequip");
					return true;
				}
				if (g_revertingTo2H.load(std::memory_order_acquire)) {
					Diag::Trace("suppressed 'WeapSoloEquip' during manual return to 2H");
					return true;
				}
				if (g_tracked && g_autoSwitched && Settings::Get().autoGripSwitch && !g_leftTracked) {
					auto* player = RE::PlayerCharacter::GetSingleton();
					auto* weap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_tracked);
					if (player && weap && player->GetEquippedObject(false) == weap &&
					    !HasValidLeftHandItem(player, weap)) {
						Diag::Trace("auto-revert (WeapSoloEquip): reverting {:08X} to 2H (suppressing WeapSoloEquip)",
							g_tracked);
						// The native replacement event is suppressed; the player can attack without a redraw.
						Disable("auto-revert (WeapSoloEquip)", true);
						return true;
					}
				}
				static const RE::BSFixedString kLeftForceEquip("WeapOutLeftReplaceForceEquip");
				Diag::Trace("redirected 'WeapSoloEquip' -> 'WeapOutLeftReplaceForceEquip'");
				return g_playerNotifyAnimGraph(a_this, kLeftForceEquip);
			}
			if (a_eventName == "Unequip" || a_eventName == "Unequip_NoSound") {
				if (auto* player = RE::PlayerCharacter::GetSingleton()) {
					const auto ws = player->AsActorState()->GetWeaponState();
					if ((ws == RE::WEAPON_STATE::kDrawn || ws == RE::WEAPON_STATE::kDrawing ||
						 ws == RE::WEAPON_STATE::kWantToSheathe) &&
						HasActiveEquipClip(player, false, true)) {
						auto* right = player->GetEquippedObject(false);
						auto* held = right ? right : player->GetEquippedObject(true);
						if (held) {
							const auto until = ::GetTickCount64() + 2500;
							g_pendingSheatheUntilMs.store(until, std::memory_order_release);
							AddDelayedTask(25, [id = held->GetFormID(), left = !right, until, event = a_eventName] {
								DispatchQueuedSheathe(id, left, until, event);
							});
							Diag::Trace("rapid-sheathe: queued '{}' while equip clip still active (ws={})",
								a_eventName.c_str(), static_cast<int>(ws));
						}
					}
				}
			}
			if (const auto result = StandaloneBackDraw::TryNotify(a_this, a_eventName)) {
				return *result;
			}
			if ((a_eventName == "Unequip" || a_eventName == "Unequip_NoSound") && !g_tracked && !g_leftTracked) {
				auto* camera = RE::PlayerCamera::GetSingleton();
				auto* player = RE::PlayerCharacter::GetSingleton();
				auto* right = player ? player->GetEquippedObject(false) : nullptr;
				if (camera && camera->IsInFirstPerson() && right && player->GetEquippedObject(true) == right &&
					IsSwitchableTwoHand(right->As<RE::TESObjectWEAP>())) {
					const auto id = right->GetFormID();
					const auto seq = ++g_nativeSheatheSeq;
					if (!g_playerNotifyAnimGraph(a_this, a_eventName)) return false;
					const auto until = ::GetTickCount64() + 1500;
					AddDelayedTask(100, [id, event = a_eventName, seq, until] { ResumeNativeSheatheInThirdPerson(id, event, seq, until); });
					return true;
				}
			}
			return g_playerNotifyAnimGraph(a_this, a_eventName);
		}

		void InstallPlayerNotifyAnimGraphHook()
		{
			REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_PlayerCharacter[3] };
			g_playerNotifyAnimGraph = reinterpret_cast<PlayerNotifyAnimGraphFn>(
				vtbl.write_vfunc(0x01, reinterpret_cast<std::uintptr_t>(OnPlayerNotifyAnimationGraph)));
			if (g_playerNotifyAnimGraph) {
				SKSE::log::info("hooked PlayerCharacter::NotifyAnimationGraph (vtable[3] slot 0x01, 2H back-sheathe)");
			}
		}



		using SetGraphIntFn = bool (*)(RE::BShkbAnimationGraph*, const RE::BSFixedString&, std::int32_t);
		SetGraphIntFn g_setGraphInt{};

		bool OnSetGraphVariableInt(RE::BShkbAnimationGraph* a_this, const RE::BSFixedString& a_name, std::int32_t a_val)
		{
			const auto oneHand = g_oarOneHandType.load(std::memory_order_acquire);
			if (oneHand != 0 && a_this && (a_name == "iRightHandType" || a_name == "iRightHandEquipped")) {
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (player && a_this->holder == player && (a_val == 5 || a_val == 6)) {
					const auto allowUntil = g_allowTwoHandDrawUntilMs.load(std::memory_order_acquire);
					const auto ws = player->AsActorState()->GetWeaponState();
					const bool inTransition = (allowUntil != 0) &&
						(ws == RE::WEAPON_STATE::kWantToDraw || ws == RE::WEAPON_STATE::kDrawing ||
						 ws == RE::WEAPON_STATE::kWantToSheathe || ws == RE::WEAPON_STATE::kSheathing);
					if (!inTransition && ::GetTickCount64() >= allowUntil) {
						a_val = oneHand;
					}
				}
			}
			const auto leftOneHand = g_leftOarOneHandType.load(std::memory_order_acquire);
			if (leftOneHand != 0 && a_this && (a_name == "iLeftHandType" || a_name == "iLeftHandEquipped")) {
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (player && a_this->holder == player && (a_val == 5 || a_val == 6)) {
					a_val = leftOneHand;
				}
			}
			return g_setGraphInt(a_this, a_name, a_val);
		}

		bool InstallEquipHooks()
		{
			REL::Relocation<EquipObjectFn> objectEntry{ RELOCATION_ID(37938, 38894) };
			REL::Relocation<std::uintptr_t> spellEntry{ RELOCATION_ID(37939, 38895) };
			REL::Relocation<UnequipObjectFn> unequipEntry{ RELOCATION_ID(37945, 38901) };
			g_equipObject = objectEntry.get();
			{
				const auto* code = reinterpret_cast<const std::uint8_t*>(spellEntry.address());
				int callsFound = 0;
				for (std::size_t i = 0; i < 0x60; ++i) {
					if (code[i] == 0xE8) {
						++callsFound;
						if (callsFound == 2) {
							std::int32_t rel = 0;
							std::memcpy(&rel, code + i + 1, sizeof(rel));
							g_doEquipSpell = reinterpret_cast<DoEquipSpellFn>(
								spellEntry.address() + i + 5 + rel);
							break;
						}
					}
				}
			}
			if (!g_doEquipSpell) {
				SKSE::log::error("failed to resolve DoEquipSpell from EquipSpell");
				return false;
			}
			SKSE::log::info("resolved ActorEquipManager::DoEquipSpell at {:p}", reinterpret_cast<void*>(g_doEquipSpell));
			g_unequipObject = unequipEntry.get();
			REL::Relocation<SetGraphIntFn> setGraphIntEntry{ RELOCATION_ID(62708, 63609) };
			g_setGraphInt = setGraphIntEntry.get();

			if (DetourTransactionBegin() != NO_ERROR) return false;
			if (DetourUpdateThread(GetCurrentThread()) != NO_ERROR ||
				DetourAttach(reinterpret_cast<PVOID*>(&g_equipObject), reinterpret_cast<PVOID>(OnObject)) != NO_ERROR ||
				DetourAttach(reinterpret_cast<PVOID*>(&g_doEquipSpell), reinterpret_cast<PVOID>(OnSpell)) != NO_ERROR ||
				DetourAttach(reinterpret_cast<PVOID*>(&g_unequipObject), reinterpret_cast<PVOID>(OnUnequipObject)) != NO_ERROR ||
				DetourAttach(reinterpret_cast<PVOID*>(&g_setGraphInt), reinterpret_cast<PVOID>(OnSetGraphVariableInt)) != NO_ERROR) {
				DetourTransactionAbort();
				return false;
			}
			if (DetourTransactionCommit() != NO_ERROR) return false;

			REL::Relocation<std::uintptr_t> boundVtbl{ RE::VTABLE_BoundItemEffect[1] };
			g_boundProcessEvent = reinterpret_cast<BoundProcessEventFn>(
				boundVtbl.write_vfunc(0x1, reinterpret_cast<std::uintptr_t>(OnBoundInventoryEvent)));
			InstallPlayerAVHook();
			InstallAttackBlockHook();
			InstallReadyWeaponHook();
			InstallPlayerNotifyAnimGraphHook();
			InstallClipSpeedHook();
			return g_boundProcessEvent != nullptr;
		}

		using OarEvalImplFn = bool (*)(const void*, RE::TESObjectREFR*, RE::hkbClipGenerator*, void*);
		OarEvalImplFn g_oarEvalImpl{};

		bool OnOarIsEquippedTypeEvaluateImpl(
			const void* a_self,
			RE::TESObjectREFR* a_refr,
			RE::hkbClipGenerator* a_clip,
			void* a_subMod)
		{
			auto oneHandType = g_oarOneHandType.load(std::memory_order_acquire);
			if (oneHandType == 0 && g_deferredAutoGrip.load(std::memory_order_acquire) &&
				GetPlacementMode() == PlacementMode::IedManaged) {
				if (const auto armedId = g_armed.load(std::memory_order_acquire)) {
					if (auto* armedWeap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(armedId)) {
						oneHandType = static_cast<std::int8_t>(OneHandAnimType(armedWeap));
					}
				}
			}
			const auto leftOneHandType = g_leftOarOneHandType.load(std::memory_order_acquire);
			auto* player = (oneHandType != 0 || leftOneHandType != 0) ? RE::PlayerCharacter::GetSingleton() : nullptr;
			if (player && a_self && a_refr && a_refr == player) {
				auto* vtbl = *reinterpret_cast<const std::uintptr_t* const*>(a_self);
				using GetNumFn = std::uint32_t (*)(const void*);
				using GetCompFn = void* (*)(const void*, std::uint32_t);
				const auto numComps = reinterpret_cast<GetNumFn>(vtbl[19])(a_self);
				if (numComps >= 2) {
					auto* numComp = reinterpret_cast<GetCompFn>(vtbl[20])(a_self, 0);
					auto* boolComp = reinterpret_cast<GetCompFn>(vtbl[20])(a_self, 1);
					if (numComp && boolComp) {
						auto* boolVtbl = *reinterpret_cast<const std::uintptr_t* const*>(boolComp);
						using GetBoolFn = bool (*)(const void*);
						const bool isLeft = reinterpret_cast<GetBoolFn>(boolVtbl[11])(boolComp);
						if (!isLeft && oneHandType != 0) {
							const auto ws = player->AsActorState()->GetWeaponState();
							const bool allow2HSheathe = GetPlacementMode() == PlacementMode::StandaloneBack &&
								(::GetTickCount64() < g_allowTwoHandDrawUntilMs.load(std::memory_order_acquire) ||
								 ws == RE::WEAPON_STATE::kWantToSheathe || ws == RE::WEAPON_STATE::kSheathing);
							if (!allow2HSheathe) {
								auto* numVtbl = *reinterpret_cast<const std::uintptr_t* const*>(numComp);
								using GetNumValFn = float (*)(const void*, RE::TESObjectREFR*);
								const auto expected = static_cast<std::int8_t>(
									reinterpret_cast<GetNumValFn>(numVtbl[11])(numComp, a_refr));
								return oneHandType == expected;
							}
						} else if (isLeft && leftOneHandType != 0) {
							auto* numVtbl = *reinterpret_cast<const std::uintptr_t* const*>(numComp);
							using GetNumValFn = float (*)(const void*, RE::TESObjectREFR*);
							const auto expected = static_cast<std::int8_t>(
								reinterpret_cast<GetNumValFn>(numVtbl[11])(numComp, a_refr));
							return leftOneHandType == expected;
						}
					}
				}
			}
			return g_oarEvalImpl(a_self, a_refr, a_clip, a_subMod);
		}

		void InstallOarHook()
		{
			const auto mod = ::GetModuleHandleA("OpenAnimationReplacer.dll");
			if (!mod) {
				return;
			}
			const auto base = reinterpret_cast<std::uintptr_t>(mod);
			const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
			if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
			const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
			if (nt->Signature != IMAGE_NT_SIGNATURE) return;

			const auto* secs = IMAGE_FIRST_SECTION(nt);
			const auto secCount = nt->FileHeader.NumberOfSections;

			auto findBytes = [&](const char* a_secName, const void* a_needle, std::size_t a_len) -> std::uintptr_t {
				for (WORD i = 0; i < secCount; ++i) {
					if (std::strncmp(reinterpret_cast<const char*>(secs[i].Name), a_secName, 8) != 0) continue;
					const auto* start = reinterpret_cast<const std::uint8_t*>(base + secs[i].VirtualAddress);
					const auto size = static_cast<std::size_t>(secs[i].Misc.VirtualSize);
					if (size < a_len) continue;
					for (std::size_t off = 0; off + a_len <= size; ++off) {
						if (std::memcmp(start + off, a_needle, a_len) == 0) {
							return reinterpret_cast<std::uintptr_t>(start + off);
						}
					}
				}
				return 0;
			};

			constexpr char kRttiName[] = ".?AVIsEquippedTypeCondition@Conditions@@";
			const auto nameAddr = findBytes(".data", kRttiName, sizeof(kRttiName));
			if (!nameAddr) {
				SKSE::log::warn("OAR loaded, but IsEquippedTypeCondition RTTI not found");
				return;
			}
			const auto tdRva = static_cast<std::uint32_t>((nameAddr - 16) - base);
			const std::uint32_t colPat[4] = { 1u, 0u, 0u, tdRva };
			const auto colAddr = findBytes(".rdata", colPat, sizeof(colPat));
			if (!colAddr) {
				SKSE::log::warn("OAR loaded, but IsEquippedTypeCondition COL not found");
				return;
			}
			const auto vtMeta = findBytes(".rdata", &colAddr, sizeof(colAddr));
			if (!vtMeta) {
				SKSE::log::warn("OAR loaded, but IsEquippedTypeCondition vtable not found");
				return;
			}
			auto* slotPtr = reinterpret_cast<std::uintptr_t*>(vtMeta + sizeof(std::uintptr_t) + 26 * sizeof(std::uintptr_t));
			DWORD oldProt = 0;
			if (::VirtualProtect(slotPtr, sizeof(std::uintptr_t), PAGE_READWRITE, &oldProt)) {
				g_oarEvalImpl = reinterpret_cast<OarEvalImplFn>(*slotPtr);
				*slotPtr = reinterpret_cast<std::uintptr_t>(OnOarIsEquippedTypeEvaluateImpl);
				::VirtualProtect(slotPtr, sizeof(std::uintptr_t), oldProt, &oldProt);
				SKSE::log::info("hooked OpenAnimationReplacer IsEquippedTypeCondition::EvaluateImpl (player-only 1H)");
			}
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
				if (!button) {
					continue;
				}

				const auto device = static_cast<std::uint32_t>(button->GetDevice());
				const auto code = button->GetIDCode();

				if (auto* ui = RE::UI::GetSingleton();
					ui && (ui->IsMenuOpen(RE::InventoryMenu::MENU_NAME) || ui->IsMenuOpen(RE::FavoritesMenu::MENU_NAME))) {
					if (button->IsDown() || button->IsUp()) {
						const auto& userEvt = button->QUserEvent();
						const bool isLeftEquip = (device == kDeviceMouse && code == 1) ||
						                         userEvt == "LeftEquip";
						const bool isRightEquip = (device == kDeviceMouse && code == 0) ||
						                          (device == kDeviceKeyboard && (code == 18 || code == 28)) ||
						                          userEvt == "RightEquip";
						if (isLeftEquip) {
							g_lastMenuLeftClickMs.store(::GetTickCount64(), std::memory_order_release);
							g_lastMenuRightClickMs.store(0, std::memory_order_release);
						} else if (isRightEquip) {
							g_lastMenuRightClickMs.store(::GetTickCount64(), std::memory_order_release);
							g_lastMenuLeftClickMs.store(0, std::memory_order_release);
						}
					}
				}
				if (!button->IsDown()) {
					continue;
				}
				if (Diag::IsEnabled() && device == kDeviceKeyboard && code == kDumpKey) {
					SKSE::GetTaskInterface()->AddTask([] { Diag::DumpAll("f4", g_tracked); });
					continue;
				}

				if (device == settings.toggleDevice && code == settings.toggleKey) {
					SKSE::GetTaskInterface()->AddTask([] { Toggle(); });
					continue;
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
				if (a_event->equipped && Settings::Get().rememberGrip && g_remembered1H.contains(a_event->baseObject)) {
					ScheduleRememberedGrip(a_event->baseObject, 60, "equip");
					ScheduleSheathPlacement(a_event->baseObject, false, 80);
				}
				return RE::BSEventNotifyControl::kContinue;
			}

			Diag::LogEquipEvent(a_event->equipped, a_event->baseObject, g_armed.load());


			if (a_event->baseObject == g_armed) {
				SKSE::GetTaskInterface()->AddTask([] {
					auto* actor = RE::PlayerCharacter::GetSingleton();
					if (!g_armed || !actor) return;
					auto* weapon = RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_armed.load());
					if (!weapon) return;
					if (actor->GetEquippedObject(false) == weapon || actor->GetEquippedObject(true) == weapon) return;
					Disable("weapon unequipped");
				});
			} else if (g_tracked && !a_event->equipped) {
				auto* unequippedForm = RE::TESForm::LookupByID(a_event->baseObject);
				auto* unequippedWeap = unequippedForm ? unequippedForm->As<RE::TESObjectWEAP>() : nullptr;
				if (g_autoSwitched && Settings::Get().autoGripSwitch && !IsNonShieldArmor(unequippedForm)) {
					ScheduleAutoRevert(g_tracked, "auto-revert (equip event)");
				} else if (!unequippedWeap || !unequippedWeap->IsBound()) {
					SKSE::GetTaskInterface()->AddTask([] {
						auto* player = RE::PlayerCharacter::GetSingleton();
						auto* tracked = g_tracked ? RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_tracked) : nullptr;
						ReassertOneHandGraph(player, tracked, true);
					});
				}
			} else if (g_deferredAutoGrip.load(std::memory_order_acquire) && g_armed && !a_event->equipped) {
				auto* unequippedForm = RE::TESForm::LookupByID(a_event->baseObject);
				if (!IsNonShieldArmor(unequippedForm)) {
					const auto defSeq = g_deferredAutoGripSeq.load(std::memory_order_acquire);
					SKSE::GetTaskInterface()->AddTask([defSeq] {
						if (!g_deferredAutoGrip.load(std::memory_order_acquire) ||
						    g_deferredAutoGripSeq.load(std::memory_order_acquire) != defSeq ||
						    !g_armed || g_tracked != 0) {
							return;
						}
						auto* player = RE::PlayerCharacter::GetSingleton();
						auto* armedWeap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(g_armed.load());
						if (!player || !armedWeap || player->GetEquippedObject(false) != armedWeap) {
							return;
						}
						if (!HasValidLeftHandItem(player, armedWeap)) {
							ShiftProcessEquipSlots(player, armedWeap, g_slots.both);
							g_deferredAutoGrip.store(false, std::memory_order_release);
							++g_deferredAutoGripSeq;
							g_autoSwitched = false;
							g_armed = 0;
							Diag::Trace("auto-grip: cancelled deferred 1H for {:08X} '{}' (left hand cleared while sheathed)",
								armedWeap->GetFormID(), armedWeap->GetName());
						}
					});
				}
			}

			return RE::BSEventNotifyControl::kContinue;
		}
	};

	constexpr std::uint32_t kSerId = 'GRPS';
	constexpr std::uint32_t kSerRecord = 'GRIP';
	constexpr std::uint32_t kSerRememberedRecord = 'MEMR';
	constexpr std::uint32_t kSerLeftRecord = 'LGRP';
	constexpr std::uint32_t kSerVersion = 1;
	std::atomic<RE::FormID> g_loadedArmed{ 0 };
	std::atomic<RE::FormID> g_loadedLeftTracked{ 0 };

	void OnSave(SKSE::SerializationInterface* a_intfc)
	{
		if (!a_intfc) {
			return;
		}
		if (a_intfc->OpenRecord(kSerRecord, kSerVersion)) {
			const std::uint32_t id = g_armed.load();
			a_intfc->WriteRecordData(&id, sizeof(id));
			Diag::Trace("cosave saved: armed={:08X}", id);
		}
		if (a_intfc->OpenRecord(kSerRememberedRecord, kSerVersion)) {
			const auto count = static_cast<std::uint32_t>(g_remembered1H.size());
			a_intfc->WriteRecordData(&count, sizeof(count));
			for (const auto id : g_remembered1H) {
				a_intfc->WriteRecordData(&id, sizeof(id));
			}
			Diag::Trace("cosave saved: remembered={} weapons", count);
		}
		if (a_intfc->OpenRecord(kSerLeftRecord, kSerVersion)) {
			const std::uint32_t leftId = g_leftTracked;
			a_intfc->WriteRecordData(&leftId, sizeof(leftId));
			Diag::Trace("cosave saved: leftTracked={:08X}", leftId);
		}
	}

	void OnLoad(SKSE::SerializationInterface* a_intfc)
	{
		g_loadedArmed.store(0);
		g_loadedLeftTracked.store(0);
		g_remembered1H.clear();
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
			} else if (type == kSerRememberedRecord && version == kSerVersion && length >= sizeof(std::uint32_t)) {
				std::uint32_t count = 0;
				if (a_intfc->ReadRecordData(&count, sizeof(count)) &&
					length == sizeof(std::uint32_t) + count * sizeof(std::uint32_t)) {
					for (std::uint32_t i = 0; i < count; ++i) {
						std::uint32_t oldId = 0;
						if (a_intfc->ReadRecordData(&oldId, sizeof(oldId)) && oldId != 0) {
							RE::FormID resolved = 0;
							if (a_intfc->ResolveFormID(oldId, resolved)) {
								g_remembered1H.insert(resolved);
							}
						}
					}
					Diag::Trace("cosave loaded: remembered={} weapons", g_remembered1H.size());
				}
			} else if (type == kSerLeftRecord && version == kSerVersion && length == sizeof(std::uint32_t)) {
				std::uint32_t oldId = 0;
				if (a_intfc->ReadRecordData(&oldId, sizeof(oldId)) && oldId != 0) {
					RE::FormID resolved = 0;
					if (a_intfc->ResolveFormID(oldId, resolved)) {
						g_loadedLeftTracked.store(resolved);
						Diag::Trace("cosave loaded: leftTracked={:08X} (raw={:08X})", resolved, oldId);
					}
				}
			}
		}
	}

	void OnRevert(SKSE::SerializationInterface*)
	{
		++g_nativeSheatheSeq;
		g_loadedArmed.store(0);
		g_loadedLeftTracked.store(0);
		ClearLeftTracked();
		g_remembered1H.clear();
	}

	void RefreshSheathedPlacement(PlacementMode a_previous)
	{
		const auto mode = GetPlacementMode();
		if (mode == a_previous) return;
		const auto rightSeq = ++g_sheathSeq;
		const auto leftSeq = ++g_leftSheathSeq;
		++g_backDrawSeq;
		const bool pendingBackDraw = g_allowTwoHandDrawUntilMs.exchange(0, std::memory_order_acq_rel) != 0;
		const bool syncTypes = pendingBackDraw || mode == PlacementMode::IedManaged || a_previous == PlacementMode::IedManaged;
		// Release legacy hip attachments once on handoff; do not reposition IED-owned gear otherwise.
		const bool moveNodes = mode != PlacementMode::IedManaged || a_previous == PlacementMode::StandaloneHip;
		SKSE::GetTaskInterface()->AddTask([mode, rightSeq, leftSeq, syncTypes, moveNodes] {
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player || GetPlacementMode() != mode) return;
			const auto ws = player->AsActorState()->GetWeaponState();
			const bool sheathed = ws == RE::WEAPON_STATE::kSheathed;
			for (const bool isLeft : { false, true }) {
				auto* obj = player->GetEquippedObject(isLeft);
				auto* weap = obj ? obj->As<RE::TESObjectWEAP>() : nullptr;
				if (!weap) continue;
				const auto id = weap->GetFormID();
				const bool tracked = id == (isLeft ? g_leftTracked : g_tracked);
				if (syncTypes && tracked) {
					const auto type = static_cast<std::int8_t>(OneHandAnimType(weap, isLeft));
					if (isLeft) {
						g_leftOarOneHandType.store(type, std::memory_order_release);
						player->SetGraphVariableInt("iLeftHandType", type);
						player->SetGraphVariableInt("iLeftHandEquipped", type);
					} else {
						g_oarOneHandType.store(type, std::memory_order_release);
						if (sheathed) {
							player->SetGraphVariableInt("iGripSwitchMode", 1);
							player->SetGraphVariableInt("iRightHandType", type);
							player->SetGraphVariableInt("iRightHandEquipped", type);
						} else {
							TryReassertOnDraw(id, ++g_rememberSeq, 60);
						}
					}
				}
				if (moveNodes && sheathed && (isLeft ? tracked : HasTrackedRightPlacement(id)) &&
					SheathSequence(isLeft).load() == (isLeft ? leftSeq : rightSeq)) {
					MoveSheathedWeaponNode(player, weap, mode == PlacementMode::StandaloneHip, isLeft);
				}
			}
		});
	}

	namespace UI
	{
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
			if (ImGuiMCP::Checkbox("Remember 1H grip per weapon", &settings.rememberGrip)) {
				if (!settings.rememberGrip) {
					g_remembered1H.clear();
				}
				settings.Save();
			}
			if (ImGuiMCP::Checkbox("Auto-switch grip on left-hand equip", &settings.autoGripSwitch)) {
				if (!settings.autoGripSwitch) {
					g_autoSwitched = false;
					++g_autoRevertSeq;
				}
				settings.Save();
			}
			if (ImGuiMCP::Checkbox("Allow 2H weapons in left hand / dual-wield", &settings.allowLeftHand2H)) {
				settings.Save();
			}
			const auto previousPlacement = GetPlacementMode();
			if (previousPlacement == PlacementMode::IedManaged) {
				bool hipDisabled = false;
				ImGuiMCP::BeginDisabled(true);
				ImGuiMCP::Checkbox("Sheathe 1H grip on hip (managed by IED)", &hipDisabled);
				ImGuiMCP::EndDisabled();
				ImGuiMCP::TextDisabled("  Disabled while IED + Weapon Styles integration is active to avoid conflicts.");
				ImGuiMCP::TextWrapped(
					"  To switch 2H sheath placement (back vs hip):\n"
					"  1. Press Backspace (IED) -> View -> Display manager -> Global -> Player -> Preset -> 'GripSwitch - 2hw Back' or 'GripSwitch - 2hw Hips' -> Merge.\n"
					"  2. In IED -> View -> Gear positioning -> Global -> Player -> Preset -> merge the matching 'GripSwitch - 2hw Back' or 'GripSwitch - 2hw Hips' preset.\n"
					"  3. For equipped left-hand 2H back placement, set Flags=Player under [2HSword]/[2HAxe] in SimpleDualSheath.ini.\n"
					"  Uncheck 'IED / Weapon Styles integration' below to use GripSwitch's built-in hip toggle.");
			} else if (ImGuiMCP::Checkbox("Sheathe 1H grip on hip", &settings.sheathOnHip)) {
				settings.Save();
				RefreshSheathedPlacement(previousPlacement);
			}
			const auto previousIntegrationPlacement = GetPlacementMode();
			if (ImGuiMCP::Checkbox("IED / Weapon Styles integration", &settings.iedIntegration)) {
				settings.Save();
				RefreshSheathedPlacement(previousIntegrationPlacement);
			}
			ImGuiMCP::TextDisabled("Detected: %s", IedCompat::StatusSummary().c_str());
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
			SKSEMenuFramework::AddInputEvent(OnMenuInput);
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
				InstallOarHook();
				IedCompat::Init({
					[] { return Settings::Get().iedIntegration; },
					[] { return IsHipSheatheActive(); },
					[] { return GetIedRightGripId() != 0; },
					[] { return g_leftTracked != 0; },
					[] { return g_oarOneHandType.load(std::memory_order_acquire) != 0 || (g_deferredAutoGrip.load(std::memory_order_acquire) && g_armed.load(std::memory_order_acquire) != 0); },
					[] { return g_leftOarOneHandType.load(std::memory_order_acquire) != 0; },
					[] { return g_slots.right; },
					[] { return g_slots.left; },
				});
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
			g_remembered1H.clear();
			Disable("load");
			ClearLeftTracked();
			break;
		case SKSE::MessagingInterface::kNewGame:
			g_remembered1H.clear();
			Disable("load");
			ClearLeftTracked();
			if (auto* player = RE::PlayerCharacter::GetSingleton()) {
				player->AddAnimationGraphEventSink(DrawAnimSink::GetSingleton());
			}
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
			if (auto* player = RE::PlayerCharacter::GetSingleton()) {
				player->AddAnimationGraphEventSink(DrawAnimSink::GetSingleton());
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
						g_autoSwitched = Settings::Get().autoGripSwitch &&
						                 !g_remembered1H.contains(id) &&
						                 HasValidLeftHandItem(player, weap);
						EnterOneHandedGrip(player, true);
						Diag::Trace("restored 1H grip after load for {:08X} '{}' (auto={})", id, weap->GetName(), g_autoSwitched);
					}
				});
			}
			if (const auto leftId = g_loadedLeftTracked.exchange(0); leftId != 0) {
				AddDelayedTask(250, [leftId] {
					auto* player = RE::PlayerCharacter::GetSingleton();
					auto* lweap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(leftId);
					if (!player || !lweap || !g_slots.ready()) {
						return;
					}
					if (player->GetEquippedObject(true) == lweap && IsSwitchableTwoHand(lweap)) {
						g_leftTracked = leftId;
						const auto leftOneHand = static_cast<std::int32_t>(OneHandAnimType(lweap, true));
						g_leftOarOneHandType.store(static_cast<std::int8_t>(leftOneHand), std::memory_order_release);
						g_leftSwingSpeedScale.store(OneHandSpeedScale(lweap), std::memory_order_release);
						player->SetGraphVariableInt("iLeftHandType", leftOneHand);
						player->SetGraphVariableInt("iLeftHandEquipped", leftOneHand);
						if (!lweap->IsBound() && player->AsActorState()->GetWeaponState() == RE::WEAPON_STATE::kSheathed) {
							ScheduleSheathPlacement(leftId, true);
						}
						Diag::Trace("restored left-hand 2H after load for {:08X} '{}' (1H type={})",
							leftId, lweap->GetName(), leftOneHand);
					}
				});
			}
			break;
		default:
			break;
		}
	}

	static void TestMessageHandler(SKSE::MessagingInterface::Message* a_message)
	{
		if (!a_message) {
			return;
		}
		switch (a_message->type) {
		case GripSwitchIPC::kToggleGrip:
			Toggle();
			break;
		case GripSwitchIPC::kSetSettings:
			if (a_message->data && a_message->dataLen == sizeof(GripSwitchIPC::TestSettings)) {
				const auto* s = static_cast<const GripSwitchIPC::TestSettings*>(a_message->data);
				const auto previousPlacement = GetPlacementMode();
				auto& cfg = Settings::Get();
				cfg.rememberGrip = s->rememberGrip;
				cfg.autoGripSwitch = s->autoGripSwitch;
				cfg.sheathOnHip = s->sheathOnHip;
				cfg.allowLeftHand2H = s->allowLeftHand2H;
				cfg.iedIntegration = s->iedIntegration;
				RefreshSheathedPlacement(previousPlacement);
			}
			break;
		case GripSwitchIPC::kQueryState:
			if (a_message->data && a_message->dataLen == sizeof(GripSwitchIPC::TestState)) {
				auto* st = static_cast<GripSwitchIPC::TestState*>(a_message->data);
				st->armed = g_armed.load(std::memory_order_acquire);
				st->tracked = g_tracked;
				st->oarOneHandType = g_oarOneHandType.load(std::memory_order_acquire);
				st->autoSwitched = g_autoSwitched;
				st->swingSpeedScale = g_swingSpeedScale.load(std::memory_order_acquire);
				st->rememberedCount = static_cast<std::uint32_t>(g_remembered1H.size());
				st->leftTracked = g_leftTracked;
				st->leftOarOneHandType = g_leftOarOneHandType.load(std::memory_order_acquire);
				st->leftSwingSpeedScale = g_leftSwingSpeedScale.load(std::memory_order_acquire);
				st->pendingTasks = g_pendingDelayedTasks.load(std::memory_order_acquire);
				const auto now = ::GetTickCount64();
				st->timingWindowOpen = now < g_allowTwoHandDrawUntilMs.load(std::memory_order_acquire) ||
				                       now < g_boundSheatheDispelUntilMs.load(std::memory_order_acquire) ||
				                       now < g_suppressMoveStartUntilMs.load(std::memory_order_acquire) ||
				                       now < g_captureIgnoreUntilMs.load(std::memory_order_acquire);
				st->iedDetected = IedCompat::HasIED();
				st->sdsDetected = IedCompat::HasSDS();
				st->sds2HLeftEnabled = IedCompat::HasSds2HLeftEnabled();
				st->oarIedceHooked = IedCompat::HasOarIedce();
				st->iedDrawAnimActive = GetPlacementMode() == PlacementMode::IedManaged;
			}
			break;
		case GripSwitchIPC::kClearRemembered:
			g_remembered1H.clear();
			break;
		case GripSwitchIPC::kSimMenuClick:
			if (a_message->data && a_message->dataLen == sizeof(std::uint8_t)) {
				const auto hand = *static_cast<const std::uint8_t*>(a_message->data);
				if (hand == 1) {
					g_lastMenuLeftClickMs.store(::GetTickCount64(), std::memory_order_release);
					g_lastMenuRightClickMs.store(0, std::memory_order_release);
				} else {
					g_lastMenuRightClickMs.store(::GetTickCount64(), std::memory_order_release);
					g_lastMenuLeftClickMs.store(0, std::memory_order_release);
				}
			}
			break;
		case GripSwitchIPC::kToggleSheathOnHip:
			if (a_message->data && a_message->dataLen == sizeof(bool)) {
				const auto previousPlacement = GetPlacementMode();
				Settings::Get().sheathOnHip = *static_cast<const bool*>(a_message->data);
				RefreshSheathedPlacement(previousPlacement);
			}
			break;
		case GripSwitchIPC::kSuppressBackDrawRestore:
			if (a_message->data && a_message->dataLen == sizeof(bool)) {
				StandaloneBackDraw::g_skipBackDrawEventRestoreForTest.store(*static_cast<const bool*>(a_message->data), std::memory_order_release);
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
		messaging->RegisterListener(GripSwitchIPC::kTestPluginName, GripSwitch::TestMessageHandler);
	}
	if (auto* ser = SKSE::GetSerializationInterface()) {
		ser->SetUniqueID(GripSwitch::kSerId);
		ser->SetSaveCallback(GripSwitch::OnSave);
		ser->SetLoadCallback(GripSwitch::OnLoad);
		ser->SetRevertCallback(GripSwitch::OnRevert);
	}

	return true;
}
