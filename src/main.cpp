#include "PCH.h"

#include <thread>
#include <functional>
#include <SimpleIni.h>

#include "SKSEMenuFramework.h"
#include <windows.h>
#include <detours/detours.h>

namespace THLC
{
	namespace
	{
		constexpr RE::FormID kRightHandSlot = 0x00013F42;
		constexpr RE::FormID kLeftHandSlot = 0x00013F43;
		constexpr RE::FormID kBothHandsSlot = 0x00013F45;

		constexpr const char* kIniPath = "Data/SKSE/Plugins/GripSwitch.ini";
		constexpr long        kDefaultKey = 0x22;  // G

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
				return;
			}

			toggleKey = static_cast<std::uint32_t>(ini.GetLongValue("General", "iToggleKey", kDefaultKey));
			toggleDevice = static_cast<std::uint32_t>(ini.GetLongValue("General", "iToggleDevice", kDeviceKeyboard));
			autoRevertOnSheathe = ini.GetBoolValue("General", "bAutoRevertOnSheathe", false);
			showNotification = ini.GetBoolValue("General", "bShowNotification", true);
			useBehaviourPatch = ini.GetBoolValue("General", "bUseDynamicGripBehaviour", false);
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
			ini.SetBoolValue("General", "bUseDynamicGripBehaviour", useBehaviourPatch);
			ini.SaveFile(kIniPath);
		}

		std::uint32_t toggleKey{ static_cast<std::uint32_t>(kDefaultKey) };
		std::uint32_t toggleDevice{ kDeviceKeyboard };
		bool          autoRevertOnSheathe{ false };
		bool          showNotification{ true };
		bool          useBehaviourPatch{ false };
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

		Slots                g_slots;
		RE::FormID           g_tracked{ 0 };
		std::atomic<bool>    g_capturing{ false };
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
		std::int32_t GraphInt(const char* a_name)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			std::int32_t value = -1;
			if (player) {
				player->GetGraphVariableInt(a_name, value);
			}
			return value;
		}

		void LogState(std::string_view a_tag);

		void LogGraph(const char* tag)
		{
			SKSE::log::info("[{}] types={}/{} equipped={}/{}", tag, GraphInt("iRightHandType"), GraphInt("iLeftHandType"), GraphInt("iRightHandEquipped"), GraphInt("iLeftHandEquipped"));
		}

		// Everything a working grip state is made of, so one key press records it all.
		void DumpAll(const char* a_tag)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player) {
				return;
			}
			LogState(a_tag);
			LogGraph(a_tag);
			auto g = [&](const char* a_name) {
				int value = -1;
				player->GetGraphVariableInt(a_name, value);
				return value;
			};
			SKSE::log::info("[{}] grip={} leftEqDG={} iLeftHand={} iRightHand={} eqDG={}", a_tag,
				g("iDynamicGripMode"), g("iLeftHandEquipped_DG"), g("iLeftHand"), g("iRightHand"), g("Equipped_DG"));

			auto* right = player->GetEquippedObject(false);
			if (auto* weapon = right ? right->As<RE::TESObjectWEAP>() : nullptr) {
				SKSE::log::info("[{}] weapon {:08X} '{}' class={} slot={:08X} weapType={}", a_tag, weapon->GetFormID(),
					weapon->GetName(), static_cast<int>(weapon->weaponData.animationType.get()),
					weapon->GetEquipSlot() ? weapon->GetEquipSlot()->GetFormID() : 0u,
					static_cast<int>(weapon->GetWeaponType()));
			}
			if (auto* process = player->GetActorRuntimeData().currentProcess) {
				auto* r = process->equippedObjects[RE::AIProcess::Hands::kRight];
				auto* l = process->equippedObjects[RE::AIProcess::Hands::kLeft];
				SKSE::log::info("[{}] ai right='{}' left='{}'", a_tag, r ? r->GetName() : "none", l ? l->GetName() : "none");
			}
		}

		void Notify(const std::string& a_text)
		{
			if (Settings::Get().showNotification) {
				RE::SendHUDMessage::ShowHUDMessage(a_text.c_str());
			}
			SKSE::log::info("{}", a_text);
		}

		void LogState(std::string_view a_tag)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player) {
				return;
			}

			auto* right = player->GetEquippedObject(false);
			auto* left = player->GetEquippedObject(true);
			auto* state = player->AsActorState();
			SKSE::log::info("[{}] right='{}' left='{}' tracked={:08X} drawn={}",
				a_tag,
				right ? right->GetName() : "none",
				left ? left->GetName() : "none",
				g_tracked,
				state ? state->IsWeaponDrawn() : false);
		}

		std::atomic<RE::FormID> armed{};
		// Set while the grip switch itself unequips/re-equips the weapon: the equip events that
		// produces must not be mistaken for the player putting the weapon away.
		std::atomic<bool> rebuilding{};
		std::atomic<bool> gripPending{};
		std::atomic<bool> gripModeOn{};
		std::atomic<int> gripType{};
		std::uint8_t originalAnimType{};
		RE::FormID convertedWeapon{};
		std::atomic<std::uint64_t> suppressUntil{};

		std::uint64_t NowMs()
		{
			return static_cast<std::uint64_t>(
				std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
		}

		// SKSE's task queue can be drained in the very frame the task was posted, which is useless
		// when a following engine pass has to observe the result of the previous one.
		void AddDelayedTask(int a_ms, std::function<void()> a_fn)
		{
			std::thread([a_ms, fn = std::move(a_fn)] {
				std::this_thread::sleep_for(std::chrono::milliseconds(a_ms));
				SKSE::GetTaskInterface()->AddTask([fn] { fn(); });
			}).detach();
		}

		// The engine rewrites the hand-type variables itself after an equip, so a one-shot write
		// loses that race. Re-assert the grip state for a few seconds and log what the graph holds.
		void KeepGripGraphState(int a_remaining)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player || !gripModeOn || a_remaining <= 0) {
				return;
			}
			const int type = gripType.load();
			player->SetGraphVariableInt("iRightHandType", type);
			player->SetGraphVariableInt("iLeftHandType", 0);
			player->SetGraphVariableInt("iLeftHandEquipped", 0);
			int right = -1;
			int left = -1;
			player->GetGraphVariableInt("iRightHandType", right);
			player->GetGraphVariableInt("iLeftHandType", left);
			SKSE::log::info("grip keeper {}: want right={} read {}/{}", a_remaining, type, right, left);
			AddDelayedTask(250, [a_remaining] { KeepGripGraphState(a_remaining - 1); });
		}

		void DumpState(const char* a_tag)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player) return;
			LogState(a_tag);
			LogGraph(a_tag);
			if (auto* process = player->GetActorRuntimeData().currentProcess) {
				auto* right = process->equippedObjects[RE::AIProcess::Hands::kRight];
				auto* left = process->equippedObjects[RE::AIProcess::Hands::kLeft];
				SKSE::log::info("[{}] process right='{}' left='{}' armed={:08X}",
					a_tag, right ? right->GetName() : "none", left ? left->GetName() : "none",
					armed.load());
			}
		}

		using EquipObjectFn = void (*)(RE::ActorEquipManager*, RE::Actor*, RE::TESBoundObject*, RE::ExtraDataList*,
			std::uint32_t, const RE::BGSEquipSlot*, bool, bool, bool, bool);
		EquipObjectFn equipObject{};
		using EquipSpellFn = void (*)(RE::ActorEquipManager*, RE::Actor*, RE::SpellItem*, const RE::BGSEquipSlot*);
		EquipSpellFn equipSpell{};

		// The equip that ends with the weapon in one hand also ends the drawn state, and a draw
		// issued in that same frame is dropped because the new equip has not settled yet. Retry
		// across frames until the engine takes it.
		void RetryDraw(int a_attempts)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player || !armed) {
				return;
			}
			auto* state = player->AsActorState();
			if (!state || state->IsWeaponDrawn()) {
				SKSE::log::info("redraw settled after {} retries", a_attempts);
				return;
			}

			player->SetWeaponMagicDrawn(true);
			if (!state->IsWeaponDrawn()) {
				player->DrawWeaponMagicHands(true);
			}
			SKSE::log::info("redraw retry {}: drawn={}", a_attempts, state->IsWeaponDrawn());
			if (a_attempts > 0) {
				SKSE::GetTaskInterface()->AddTask([a_attempts] { RetryDraw(a_attempts - 1); });
			}
		}

		// The equip manager needs the inventory instance that carries the worn marker: with a null
		// extra the item lands in the hand but the body and the animation state still treat the
		// hand as empty.
		RE::InventoryEntryData* FindEntry(RE::Actor* a_actor, RE::TESBoundObject* a_object)
		{
			auto* changes = a_actor ? a_actor->GetInventoryChanges() : nullptr;
			if (!changes || !changes->entryList) {
				return nullptr;
			}
			for (auto* entry : *changes->entryList) {
				if (entry && entry->object == a_object) {
					return entry;
				}
			}
			return nullptr;
		}

		// The equip manager moves the item between hand slots, but the worn marker on the
		// inventory instance is what the body and the animation state are built from. Setting it
		// is the step a manager-level equip from a task does not perform.
		void MarkWorn(RE::Actor* a_actor, RE::TESBoundObject* a_object, bool a_left)
		{
			auto* entry = FindEntry(a_actor, a_object);
			if (!entry) {
				SKSE::log::warn("no inventory entry for {:08X}", a_object ? a_object->GetFormID() : 0);
				return;
			}
			entry->SetWorn(true, a_left);
			SKSE::log::info("marked {:08X} worn (left={})", a_object->GetFormID(), a_left);
		}

		RE::ExtraDataList* WornExtra(RE::Actor* a_actor, RE::TESBoundObject* a_weap)
		{
			for (const bool left : { false, true }) {
				auto* entry = a_actor->GetEquippedEntryData(left);
				if (!entry || entry->object != a_weap || !entry->extraLists) {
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

		// Grip change in two engine passes. The unequip and the equip must not share a frame: the
		// engine coalesces a same-frame unequip+equip into a slot edit, which updates the inventory
		// entry but never builds the worn state, the weapon node or the animation state. Each pass
		// keeps the form's declared slot overridden only for the duration of its own call.
		bool MoveGrip(RE::Actor* a_actor, RE::TESObjectWEAP* a_weap, RE::BGSEquipSlot* a_from, RE::BGSEquipSlot* a_equipAs,
			bool a_forceGrip)
		{
			auto* manager = RE::ActorEquipManager::GetSingleton();
			if (!manager || !a_actor || !a_weap || !a_from || !a_equipAs) {
				return false;
			}

			auto* extra = WornExtra(a_actor, a_weap);
			auto* declared = a_weap->GetEquipSlot();
			const auto weaponId = a_weap->GetFormID();
			const auto equipAsId = a_equipAs->GetFormID();
			const auto declaredId = declared ? declared->GetFormID() : 0;

			rebuilding = true;
			a_weap->SetEquipSlot(a_from);
			manager->UnequipObject(a_actor, a_weap, extra, 1, a_from, false, true, true, true);
			a_weap->SetEquipSlot(declared);
			SKSE::log::info("unequipped {:08X} from {:08X}, equip pass queued for next frame", weaponId,
				a_from->GetFormID());

			AddDelayedTask(120, [weaponId, equipAsId, declaredId, a_forceGrip, extra] {
				auto* actor = RE::PlayerCharacter::GetSingleton();
				auto* mgr = RE::ActorEquipManager::GetSingleton();
				auto* weapon = RE::TESForm::LookupByID<RE::TESObjectWEAP>(weaponId);
				auto* equipAs = RE::TESForm::LookupByID<RE::BGSEquipSlot>(equipAsId);
				auto* back = RE::TESForm::LookupByID<RE::BGSEquipSlot>(declaredId);
				if (!actor || !mgr || !weapon || !equipAs) {
					rebuilding = false;
					return;
				}
				// The worn marker is gone after the unequip, but the inventory instance is still the
				// one the engine should put back on: carrying it over gives the equip a real target
				// instead of a bare stack.
				auto* used = extra ? extra : WornExtra(actor, weapon);
				weapon->SetEquipSlot(equipAs);
				// While the grip mode is on, the form keeps declaring the hand it is in: the engine
				// reads that slot again after the equip, when it builds the weapon node.
				gripPending = a_forceGrip;
				mgr->EquipObject(actor, weapon, used, 1, equipAs, false, true, true, true);
				gripPending = false;
				if (a_forceGrip) {
					MarkWorn(actor, weapon, false);
					if (Settings::Get().useBehaviourPatch) {
						// The behaviour patch owns the stance and the mesh; it only needs the mode.
						actor->SetGraphVariableInt("iDynamicGripMode", 1);
						actor->SetGraphVariableInt("iLeftHandEquipped_DG", 0);
						SKSE::log::info("behaviour patch mode: iDynamicGripMode=1");
					} else {
						// The animation state is a set of graph variables, and a weapon the engine
						// did not equip natively never gets them written.
						const auto rightType = static_cast<std::int32_t>(weapon->weaponData.animationType.get());
						actor->SetGraphVariableInt("iRightHandType", rightType);
						actor->SetGraphVariableInt("iLeftHandType", 0);
						actor->SetGraphVariableInt("iLeftHandEquipped", 0);
						actor->SetGraphVariableInt("iLeftHand", 0);
						SKSE::log::info("graph variables set: iRightHandType={} left=0", rightType);
					}
				}
				if (a_forceGrip) {
					if (auto* process = actor->GetActorRuntimeData().currentProcess) {
						process->Set3DUpdateFlag(RE::RESET_3D_FLAGS::kModel);
						process->Update3DModel(actor);
						SKSE::log::info("3D model rebuilt after the equip");
					}
				}
				if (!a_forceGrip) {
					weapon->SetEquipSlot(back);
				}
				if (!a_forceGrip && Settings::Get().useBehaviourPatch) {
					actor->SetGraphVariableInt("iDynamicGripMode", 0);
				}
				if (!a_forceGrip) {
					const auto twoHand = static_cast<std::int32_t>(weapon->weaponData.animationType.get());
					actor->SetGraphVariableInt("iRightHandType", twoHand);
					actor->SetGraphVariableInt("iLeftHandType", twoHand);
					SKSE::log::info("graph variables restored: type={}", twoHand);
				}
				rebuilding = false;
				suppressUntil = NowMs() + 1500;
				SKSE::log::info("equip pass done {:08X} as {:08X} extra={}", weaponId, equipAsId,
					static_cast<const void*>(used));
				LogState("equip pass");
				LogGraph("equip pass");
			});
			return true;
		}

		std::vector<RE::FormID> g_shiftedForms;

		void LogEquippedForms(RE::Actor* player, const char* tag)
		{
			if (!player) return;
			if (auto* process = player->GetActorRuntimeData().currentProcess) {
				SKSE::log::info("[{}] equippedForms count={}", tag, process->equippedForms.size());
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

		void ShiftProcessEquipSlots(RE::Actor* player, RE::TESForm* weap, RE::BGSEquipSlot* targetSlot)
		{
			if (!player || !targetSlot) return;
			if (auto* process = player->GetActorRuntimeData().currentProcess) {
				for (auto& eq : process->equippedForms) {
					if (!eq.object) continue;
					if (eq.object == weap || (g_slots.both && eq.slot == g_slots.both)) {
						eq.slot = targetSlot;
						g_shiftedForms.push_back(eq.object->GetFormID());
					}
				}
			}
		}

		void RestoreProcessEquipSlots(RE::Actor* player, RE::TESForm* weap)
		{
			if (!player || !g_slots.both) return;
			if (auto* process = player->GetActorRuntimeData().currentProcess) {
				for (auto& eq : process->equippedForms) {
					if (!eq.object) continue;
					const auto fid = eq.object->GetFormID();
					if (eq.object == weap || std::find(g_shiftedForms.begin(), g_shiftedForms.end(), fid) != g_shiftedForms.end()) {
						eq.slot = g_slots.both;
					}
				}
			}
			g_shiftedForms.clear();
		}

		void RestoreAnimType(RE::Actor* player = nullptr)
		{
			auto* actor = player ? player : RE::PlayerCharacter::GetSingleton();
			if (originalAnimType && convertedWeapon) {
				if (auto* prev = RE::TESForm::LookupByID<RE::TESObjectWEAP>(convertedWeapon)) {
					prev->weaponData.animationType = static_cast<RE::WEAPON_TYPE>(originalAnimType);
					if (g_slots.both) {
						prev->SetEquipSlot(g_slots.both);
						RestoreProcessEquipSlots(actor, prev);
					}
					SKSE::log::info("restored {:08X} '{}' animationType to {} and slot to BothHands",
						convertedWeapon, prev->GetName(), static_cast<int>(originalAnimType));
				} else {
					RestoreProcessEquipSlots(actor, nullptr);
				}
				originalAnimType = 0;
				convertedWeapon = 0;
			} else if (!g_shiftedForms.empty()) {
				RestoreProcessEquipSlots(actor, nullptr);
			}
		}

		void ClearSpells(RE::Actor* player)
		{
			if (!player) return;
			auto& rd = player->GetActorRuntimeData();
			for (auto hand : { RE::Actor::SlotTypes::kLeftHand, RE::Actor::SlotTypes::kRightHand }) {
				if (auto* magic = rd.selectedSpells[hand]) {
					if (auto* spell = magic->As<RE::SpellItem>()) {
						SKSE::log::info("clearing spell {:08X} '{}' from hand {}",
							spell->GetFormID(), spell->GetName(), static_cast<int>(hand));
						player->DeselectSpell(spell);
					}
				}
			}
		}

		void ResetGripForSwitch(RE::Actor* player, const char* a_reason)
		{
			const auto id = g_tracked ? std::exchange(g_tracked, 0u) : armed.load();
			const auto savedType = static_cast<std::int32_t>(originalAnimType);
			armed.store(0);
			gripModeOn = false;
			RestoreAnimType(player);
			if (player) {
				player->SetGraphVariableInt("iDynamicGripMode", 0);
				player->SetGraphVariableInt("iLeftHandEquipped_DG", 0);
				auto* prevWeap = id ? RE::TESForm::LookupByID<RE::TESObjectWEAP>(id) : nullptr;
				auto* rightNow = player->GetEquippedObject(false);
				if (prevWeap && rightNow == prevWeap && savedType > 0) {
					if (auto* process = player->GetActorRuntimeData().currentProcess) {
						process->equippedObjects[RE::AIProcess::Hands::kLeft] = prevWeap;
					}
					player->SetGraphVariableInt("iRightHandType", savedType);
					player->SetGraphVariableInt("iRightHandEquipped", savedType);
				} else if (!rightNow) {
					player->SetGraphVariableInt("iRightHandType", 0);
					player->SetGraphVariableInt("iRightHandEquipped", 0);
				}
			}
			SKSE::log::info("grip reset before switch: prev={:08X} ({})", id, a_reason);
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

			gripModeOn = false;
			if (Settings::Get().useBehaviourPatch && player && weap) {
				RestoreAnimType(player);
				player->SetGraphVariableInt("iDynamicGripMode", 0);
				player->SetGraphVariableInt("iLeftHandEquipped_DG", 0);
				if (player->GetEquippedObject(false) == weap) {
					if (auto* leftObj = player->GetEquippedObject(true); leftObj && leftObj != weap && g_slots.ready()) {
						if (auto* spell = leftObj->As<RE::SpellItem>()) {
							player->DeselectSpell(spell);
						} else if (auto* bound = leftObj->As<RE::TESBoundObject>()) {
							auto* leftExtra = WornExtra(player, bound);
							SKSE::log::info("grip off: unequipping left-hand '{}' ({:08X}, extra={})",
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
					player->SetGraphVariableInt("iLeftHandType", 0);
					player->SetGraphVariableInt("iRightHandEquipped", twoHand);
					player->SetGraphVariableInt("iLeftHandEquipped", 0);
					SKSE::log::info("grip off: {:08X} restored to 2H (type={}), mode=0 ({})", id, twoHand, a_reason);
					Notify("Two-handed stance restored");
				} else {
					if (!player->GetEquippedObject(false)) {
						player->SetGraphVariableInt("iRightHandType", 0);
						player->SetGraphVariableInt("iRightHandEquipped", 0);
					}
					SKSE::log::info("grip off: {:08X} already unequipped, cleared mode=0 ({})", id, a_reason);
				}
				LogState("grip off");
				LogGraph("grip off");
				return true;
			}
			if (player && weap && player->GetEquippedObject(false) == weap && player->GetEquippedObject(true) != weap) {
				RestoreAnimType();
				auto* leftObj = player->GetEquippedObject(true);
				if (leftObj && g_slots.ready()) {
					if (auto* bound = leftObj->As<RE::TESBoundObject>()) {
						RE::ActorEquipManager::GetSingleton()->UnequipObject(
							player, bound, nullptr, 1, g_slots.left, false, true, true, true);
					}
				}
				weap->SetEquipSlot(g_slots.both);
				MoveGrip(player, weap, g_slots.right, g_slots.both, false);
			}

			SKSE::log::info("reverted {:08X} to BothHands ({})", id, a_reason);
			LogState("revert");
			LogGraph("post-revert");
			Notify("Two-handed stance restored");
			return true;
		}

		void Disable(const char* reason)
		{
			if (armed.exchange(0) && !Revert(reason)) Notify("Two-handed grip");
		}

		void PrepareLeft(RE::Actor* player, bool a_preserveLeft = false);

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

			if (armed) {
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

			armed = weap->GetFormID();
			PrepareLeft(player);
			Notify("One-handed grip");
			return true;
		}

		void PrepareLeft(RE::Actor* player, bool a_preserveLeft)
		{
			if (!armed || g_tracked || !player) return;
			auto* weap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(armed);
			if (!weap || player->GetEquippedObject(false) != weap || weap->GetEquipSlot() != g_slots.both) {
				return;
			}
			g_tracked = weap->GetFormID();
			const bool patch = Settings::Get().useBehaviourPatch;
			gripModeOn = true;
			convertedWeapon = weap->GetFormID();

			if (patch) {
				// Measured from the working implementation: nothing is equipped or unequipped and
				// the form keeps its two-handed class and slot. Only the left hand's process entry
				// is dropped, and the animation state is published for the behaviour patch:
				// iDynamicGripMode=2, right hand type 1, right hand equipped 6. That is why their
				// switch has no equip animation at all.
				const auto twoHand = static_cast<std::int32_t>(weap->weaponData.animationType.get());
				originalAnimType = static_cast<std::uint8_t>(twoHand);
				const auto oneHandType = weap->IsTwoHandedSword()
					? RE::WEAPON_TYPE::kOneHandSword
					: (weap->HasKeywordString("WeapTypeWarhammer")
						? RE::WEAPON_TYPE::kOneHandMace
						: RE::WEAPON_TYPE::kOneHandAxe);
				weap->weaponData.animationType = oneHandType;
				weap->SetEquipSlot(g_slots.right);
				LogEquippedForms(player, "pre-shift");
				ShiftProcessEquipSlots(player, weap, g_slots.right);
				LogEquippedForms(player, "post-shift");
				if (auto* process = player->GetActorRuntimeData().currentProcess) {
					process->equippedObjects[RE::AIProcess::Hands::kRight] = weap;
					if (!a_preserveLeft || process->equippedObjects[RE::AIProcess::Hands::kLeft] == weap) {
						process->equippedObjects[RE::AIProcess::Hands::kLeft] = nullptr;
					}
				}
				const auto* leftNow = player->GetEquippedObject(true);
				const bool clearLeftGraph = !a_preserveLeft || !leftNow || leftNow == weap;
				player->SetGraphVariableInt("iDynamicGripMode", 2);
				player->SetGraphVariableInt("iRightHandType", 1);
				player->SetGraphVariableInt("iRightHandEquipped", twoHand);
				if (clearLeftGraph) {
					player->SetGraphVariableInt("iLeftHandType", 0);
					player->SetGraphVariableInt("iLeftHandEquipped", 0);
				}
				SKSE::log::info("seamless grip: {:08X} left hand released, mode=2, weaponType {} -> {}, right type=1, equipped={}",
					convertedWeapon, twoHand, static_cast<int>(oneHandType), twoHand);
				LogGraph("grip");
				return;
			}

			const bool isAxe = weap->IsTwoHandedAxe();
			originalAnimType = static_cast<std::uint8_t>(weap->weaponData.animationType.get());
			gripType = isAxe ? 3 : 1;
			weap->weaponData.animationType = isAxe ? RE::WEAPON_TYPE::kOneHandAxe : RE::WEAPON_TYPE::kOneHandSword;
			KeepGripGraphState(12);
			const bool wasDrawn = player->AsActorState()->IsWeaponDrawn();
			MoveGrip(player, weap, g_slots.both, g_slots.right, true);
			SKSE::log::info("grip switch: {:08X} class {} (patch=0), wasDrawn={}", convertedWeapon,
				static_cast<int>(weap->weaponData.animationType.get()), wasDrawn);
			SKSE::GetTaskInterface()->AddTask([wasDrawn] {
				auto* actor = RE::PlayerCharacter::GetSingleton();
				if (!actor || !armed) {
					return;
				}
				LogState("queued+1");
				LogGraph("queued+1");
				if (wasDrawn) {
					RetryDraw(4);
				}
			});
		}

		void OnObject(RE::ActorEquipManager* manager, RE::Actor* actor, RE::TESBoundObject* object, RE::ExtraDataList* extra,
			std::uint32_t count, const RE::BGSEquipSlot* slot, bool queue, bool force, bool sound, bool apply)
		{
			const bool isPlayer = actor == RE::PlayerCharacter::GetSingleton();
			if (isPlayer && object) {
				SKSE::log::info("EquipObject '{}' slot={:08X} armed={:08X} tracked={:08X}",
					object->GetName(), slot ? slot->GetFormID() : 0u, armed.load(), g_tracked);
			}
			bool protectTracked = false;
			if (isPlayer && (armed || g_tracked) && object && g_slots.ready()) {
				if (auto* weap = object->As<RE::TESObjectWEAP>()) {
					const bool isTracked = weap->GetFormID() == g_tracked || weap->GetFormID() == armed.load();
					const bool leftOnly = slot && g_slots.left && slot->GetFormID() == g_slots.left->GetFormID();
					const bool isTwoHand = weap->IsTwoHandedSword() || weap->IsTwoHandedAxe() ||
					                       (g_slots.both && weap->GetEquipSlot() == g_slots.both);
					if (weap->IsBound()) {
						if (isTwoHand) {
							const auto prevId = g_tracked ? g_tracked : armed.load();
							ResetGripForSwitch(actor, "2H bound weapon summoned");
							ClearSpells(actor);
							if (prevId && prevId != weap->GetFormID()) {
								if (auto* prevWeap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(prevId)) {
									auto* prevExtra = WornExtra(actor, prevWeap);
									RE::ActorEquipManager::GetSingleton()->UnequipObject(
										actor, prevWeap, prevExtra, 1, g_slots.both, false, true, false, true);
								}
							}
							slot = g_slots.both;
						} else {
							protectTracked = true;
						}
					} else if (!isTracked && !leftOnly) {
						ResetGripForSwitch(actor, "weapon switched");
					} else if (!isTracked && leftOnly) {
						protectTracked = true;
					}
				} else if (auto* armor = object->As<RE::TESObjectARMO>(); armor && armor->IsShield()) {
					protectTracked = true;
				} else if (object->As<RE::TESObjectLIGH>()) {
					protectTracked = true;
				}
			}
			if (protectTracked) {
				const auto tid = g_tracked ? g_tracked : armed.load();
				if (auto* trackedWeap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(tid);
					trackedWeap && trackedWeap->GetEquipSlot() == g_slots.both) {
					trackedWeap->SetEquipSlot(g_slots.right);
					equipObject(manager, actor, object, extra, count, slot, queue, force, sound, apply);
					trackedWeap->SetEquipSlot(g_slots.both);
					return;
				}
			}
			equipObject(manager, actor, object, extra, count, slot, queue, force, sound, apply);
		}

		void OnSpell(RE::ActorEquipManager* manager, RE::Actor* actor, RE::SpellItem* spell, const RE::BGSEquipSlot* slot)
		{
			const bool isPlayer = actor == RE::PlayerCharacter::GetSingleton();
			if (isPlayer && spell) {
				SKSE::log::info("EquipSpell '{}' slot={:08X} armed={:08X} tracked={:08X}",
					spell->GetName(), slot ? slot->GetFormID() : 0u, armed.load(), g_tracked);
			}
			if (isPlayer && (armed || g_tracked) && spell && g_slots.ready()) {
				const bool isRight = slot && slot->GetFormID() == g_slots.right->GetFormID();
				const bool isBoth = (slot && slot->GetFormID() == g_slots.both->GetFormID()) ||
				                    (spell->GetEquipSlot() == g_slots.both);
				if (isRight || isBoth) {
					ResetGripForSwitch(actor, "right/both spell equipped");
				} else {
					const auto tid = g_tracked ? g_tracked : armed.load();
					if (auto* trackedWeap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(tid);
						trackedWeap && trackedWeap->GetEquipSlot() == g_slots.both) {
						trackedWeap->SetEquipSlot(g_slots.right);
						equipSpell(manager, actor, spell, slot);
						trackedWeap->SetEquipSlot(g_slots.both);
						return;
					}
				}
			}
			equipSpell(manager, actor, spell, slot);
		}

		// The engine's equip routine performs the actual equip in an inner call. Rewriting the slot
		// there, rather than issuing a second equip of our own, keeps everything the engine does
		// after that call (worn state, weapon node, animation state) consistent with the new hand.
		using InnerEquipFn = void (*)(std::int64_t*, RE::Actor*, RE::TESForm*, std::int64_t*, int, std::int64_t*,
			char, char, char, char);
		InnerEquipFn innerEquip{};

		void InnerEquipThunk(std::int64_t* a_self, RE::Actor* a_actor, RE::TESForm* a_form, std::int64_t* a_extra,
			int a_count, std::int64_t* a_slot, char a_queue, char a_force, char a_sounds, char a_apply)
		{
			auto* weapon = a_form ? a_form->As<RE::TESObjectWEAP>() : nullptr;
			if (gripPending && weapon && a_actor && a_actor->IsPlayerRef() && g_slots.ready()) {
				auto* declared = weapon->GetEquipSlot();
				weapon->SetEquipSlot(g_slots.right);
				SKSE::log::info("inner equip: {:08X} rewritten to the right hand", weapon->GetFormID());
				innerEquip(a_self, a_actor, a_form, a_extra, a_count,
					reinterpret_cast<std::int64_t*>(g_slots.right), a_queue, a_force, a_sounds, a_apply);
				weapon->SetEquipSlot(declared);
				gripPending = false;
				return;
			}
			innerEquip(a_self, a_actor, a_form, a_extra, a_count, a_slot, a_queue, a_force, a_sounds, a_apply);
		}

		bool InstallInnerEquipHook()
		{
			auto& trampoline = SKSE::GetTrampoline();
			const REL::Relocation<std::uintptr_t> target{ RELOCATION_ID(37938, 38894) };
			innerEquip = reinterpret_cast<InnerEquipFn>(trampoline.write_call<5>(
				target.address() + REL::Relocate(0xe5, 0x170), reinterpret_cast<std::uintptr_t>(InnerEquipThunk)));
			return innerEquip != nullptr;
		}

		bool InstallEquipHook()
		{
			REL::Relocation<EquipObjectFn> objectEntry{ RELOCATION_ID(37938, 38894) };
			REL::Relocation<EquipSpellFn> spellEntry{ RELOCATION_ID(37939, 38895) };
			equipObject = objectEntry.get();
			equipSpell = spellEntry.get();
			if (DetourTransactionBegin() != NO_ERROR) return false;
			if (DetourUpdateThread(GetCurrentThread()) != NO_ERROR ||
				DetourAttach(reinterpret_cast<PVOID*>(&equipObject), reinterpret_cast<PVOID>(OnObject)) != NO_ERROR ||
				DetourAttach(reinterpret_cast<PVOID*>(&equipSpell), reinterpret_cast<PVOID>(OnSpell)) != NO_ERROR) {
				DetourTransactionAbort();
				return false;
			}
			return DetourTransactionCommit() == NO_ERROR;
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
				if (device == 0 && code == 0x73) { // F4: dump every state layer into the log
					SKSE::GetTaskInterface()->AddTask([] { DumpState("f4"); });
					continue;
				}
				if (g_capturing.exchange(false)) {
					settings.toggleDevice = device;
					settings.toggleKey = code;
					settings.Save();
					SKSE::log::info("bound {} 0x{:02X}", KeyName(device, code), code);
					Notify("Toggle key bound to " + KeyName(device, code));
					return RE::BSEventNotifyControl::kStop;
				}

				if (device == 0 && (code == 0x22 || code == 0x2D)) {
					const char* keyTag = code == 0x22 ? "G" : "X";
					SKSE::GetTaskInterface()->AddTask([keyTag] { DumpAll(keyTag); });
				}
				if (device == settings.toggleDevice && code == settings.toggleKey) {
					SKSE::GetTaskInterface()->AddTask([] { Toggle(); });
					continue;
				}

				if (settings.autoRevertOnSheathe && armed && !rebuilding && NowMs() >= suppressUntil.load()) {
					SKSE::GetTaskInterface()->AddTask([] {
						auto* player = RE::PlayerCharacter::GetSingleton();
						if (player && !player->AsActorState()->IsWeaponDrawn()) Disable("sheathed");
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
			auto* who = a_event->actor.get();
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (who != player) {
				return RE::BSEventNotifyControl::kContinue;
			}
			if (!armed) {
				return RE::BSEventNotifyControl::kContinue;
			}
			if (auto* form = RE::TESForm::LookupByID(a_event->baseObject)) {
				SKSE::log::info("EquipEvent {} {:08X} '{}' armed={:08X}",
					a_event->equipped ? "ON" : "OFF", a_event->baseObject, form->GetName(), armed.load());
			}

			if (a_event->baseObject == armed) {
				SKSE::GetTaskInterface()->AddTask([] {
					auto* actor = RE::PlayerCharacter::GetSingleton();
					if (!armed || !actor) return;
					if (rebuilding || NowMs() < suppressUntil.load()) return;
					auto* weapon = RE::TESForm::LookupByID<RE::TESObjectWEAP>(armed.load());
					if (!weapon) return;
					if (actor->GetEquippedObject(false) == weapon || actor->GetEquippedObject(true) == weapon) return;
					Disable("weapon unequipped");
				});
			}

			return RE::BSEventNotifyControl::kContinue;
		}
	};

	namespace UI
	{
		void __stdcall Render();
		void           Register();
	}
	constexpr std::uint32_t kSerId = 'GRPS';
	constexpr std::uint32_t kSerRecord = 'GRIP';
	constexpr std::uint32_t kSerVersion = 1;
	std::atomic<RE::FormID> g_loadedArmed{ 0 };

	void OnSave(SKSE::SerializationInterface* a_intfc)
	{
		if (!a_intfc || !a_intfc->OpenRecord(kSerRecord, kSerVersion)) {
			return;
		}
		const std::uint32_t id = armed.load();
		a_intfc->WriteRecordData(&id, sizeof(id));
		SKSE::log::info("cosave saved: armed={:08X}", id);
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
						SKSE::log::info("cosave loaded: armed={:08X} (raw={:08X})", resolved, oldId);
					}
				}
			}
		}
	}

	void OnRevert(SKSE::SerializationInterface*)
	{
		g_loadedArmed.store(0);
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

				auto* dataHandler = RE::TESDataHandler::GetSingleton();
				if (dataHandler) {
					g_slots.right = dataHandler->LookupForm<RE::BGSEquipSlot>(kRightHandSlot, "Skyrim.esm");
					g_slots.left = dataHandler->LookupForm<RE::BGSEquipSlot>(kLeftHandSlot, "Skyrim.esm");
					g_slots.both = dataHandler->LookupForm<RE::BGSEquipSlot>(kBothHandsSlot, "Skyrim.esm");
				}
				if (!g_slots.ready()) {
					SKSE::log::error("could not resolve the right/left/both hands equip slots");
					return;
				}
				SKSE::log::info("equip slots: right={:08X} left={:08X} both={:08X}",
					g_slots.right->GetFormID(), g_slots.left->GetFormID(), g_slots.both->GetFormID());

				if (!InstallEquipHook()) {
					SKSE::log::error("equip hook failed; grip switching disabled");
					return;
				}
				SKSE::GetTrampoline().create(64);
				if (!InstallInnerEquipHook()) {
					SKSE::log::warn("inner equip hook failed; the grip will fall back to the outer equip");
				}
				if (auto* input = RE::BSInputDeviceManager::GetSingleton()) {
					input->AddEventSink(InputSink::GetSingleton());
				}
				if (auto* scripts = RE::ScriptEventSourceHolder::GetSingleton()) {
					scripts->AddEventSink(EquipSink::GetSingleton());
				}

				UI::Register();
				SKSE::log::info("ready: toggle {} 0x{:02X}", KeyName(Settings::Get().toggleDevice, Settings::Get().toggleKey), Settings::Get().toggleKey);
			}
			break;
		case SKSE::MessagingInterface::kPreLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			Disable("load");
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
			if (const auto id = g_loadedArmed.exchange(0); id != 0) {
				AddDelayedTask(250, [id] {
					auto* player = RE::PlayerCharacter::GetSingleton();
					auto* weap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(id);
					if (!player || !weap || armed || !g_slots.ready()) {
						return;
					}
					if (player->GetEquippedObject(false) == weap && weap->GetEquipSlot() == g_slots.both) {
						armed = id;
						PrepareLeft(player, true);
						SKSE::log::info("restored 1H grip after load for {:08X} '{}'", id, weap->GetName());
					}
				});
			}
			break;
		default:
			break;
		}
	}

	namespace UI
	{
		void __stdcall Render()
		{
			auto& settings = Settings::Get();

			ImGuiMCP::Text("Two-Handed Left Cast");
			ImGuiMCP::Separator();
			ImGuiMCP::Text("Toggle key: %s", KeyName(settings.toggleDevice, settings.toggleKey).c_str());

			if (g_capturing.load()) {
				ImGuiMCP::TextDisabled("Press any key or mouse button...");
			} else if (ImGuiMCP::Button("Bind key")) {
				g_capturing = true;
			}
			ImGuiMCP::SameLine();
			if (ImGuiMCP::Button("Reset to G")) {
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

			ImGuiMCP::Separator();
			ImGuiMCP::TextWrapped("Press the toggle key to switch the equipped two-handed weapon between its two-handed and one-handed grip.");
		}

		void Register()
		{
			if (!SKSEMenuFramework::IsInstalled() || !GetMenuFrameworkModule()) {
				SKSE::log::warn("SKSE Menu Framework not loaded: configure through {}", kIniPath);
				return;
			}

			SKSEMenuFramework::SetSection("Two-Handed Left Cast");
			SKSEMenuFramework::AddSectionItem("Settings", Render);
			SKSE::log::info("menu page registered");
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	SKSE::log::info("GripSwitch loading");

	if (auto* messaging = SKSE::GetMessagingInterface()) {
		messaging->RegisterListener(THLC::MessageHandler);
	}
	if (auto* ser = SKSE::GetSerializationInterface()) {
		ser->SetUniqueID(THLC::kSerId);
		ser->SetSaveCallback(THLC::OnSave);
		ser->SetLoadCallback(THLC::OnLoad);
		ser->SetRevertCallback(THLC::OnRevert);
	}

	return true;
}
