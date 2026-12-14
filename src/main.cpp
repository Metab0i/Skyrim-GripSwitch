#include "PCH.h"

#include <thread>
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
			ini.SaveFile(kIniPath);
		}

		std::uint32_t toggleKey{ static_cast<std::uint32_t>(kDefaultKey) };
		std::uint32_t toggleDevice{ kDeviceKeyboard };
		bool          autoRevertOnSheathe{ false };
		bool          showNotification{ true };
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

		void LogGraph(const char* tag)
		{
			SKSE::log::info("[{}] types={}/{} equipped={}/{}", tag, GraphInt("iRightHandType"), GraphInt("iLeftHandType"), GraphInt("iRightHandEquipped"), GraphInt("iLeftHandEquipped"));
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
		std::uint8_t originalAnimType{};
		RE::FormID convertedWeapon{};

		bool Revert(const char* a_reason)
		{
			if (!g_tracked) {
				return false;
			}

			auto* player = RE::PlayerCharacter::GetSingleton();
			const auto id = std::exchange(g_tracked, 0u);
			auto* weap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(id);
			if (weap) {
				if (originalAnimType && convertedWeapon == id) {
					weap->SetEquipSlot(g_slots.both);
					weap->weaponData.animationType = static_cast<RE::WEAPON_TYPE>(originalAnimType);
					SKSE::log::info("animation type restored to {}", static_cast<int>(originalAnimType));
					originalAnimType = 0;
					convertedWeapon = 0;
				}
				SKSE::log::info("reverted {:08X} to BothHands ({})", id, a_reason);
			}

			if (player && weap) {
				if (player->GetEquippedObject(false) != weap) {
					LogState("revert");
					LogGraph("post-revert");
					Notify("Two-handed stance restored");
					return true;
				}
				auto* leftObj = player->GetEquippedObject(true);
				if (leftObj && leftObj != weap && g_slots.ready()) {
					if (auto* bound = leftObj->As<RE::TESBoundObject>()) {
						RE::ActorEquipManager::GetSingleton()->UnequipObject(
							player, bound, nullptr, 1, g_slots.left, false, true, false, true);
					}
				}
				if (!player->GetEquippedObject(true) && player->GetEquippedObject(false) == weap) {
					RE::ActorEquipManager::GetSingleton()->EquipObject(player, weap, nullptr, 1, g_slots.both, false, true, false, true);
				}
			}
			LogState("revert");
			LogGraph("post-revert");
			Notify("Two-handed stance restored");
			return true;
		}

		void Disable(const char* reason)
		{
			if (armed.exchange(0) && !Revert(reason)) Notify("Two-handed grip");
		}

		void PrepareLeft(RE::Actor* player);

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
			if (weap->IsBound()) {
				Notify("Bound weapons can't use the left-hand stance");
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

		void PrepareLeft(RE::Actor* player)
		{
			if (!armed || g_tracked || !player) return;
			auto* weap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(armed);
			if (!weap || player->GetEquippedObject(false) != weap || weap->GetEquipSlot() != g_slots.both) {
				return;
			}
			// A two-handed weapon is handed to the one-handed animation class: the engine then treats
			// it as a one-handed weapon in every layer (idle, attacks, blocking, left-hand use).
			originalAnimType = static_cast<std::uint8_t>(weap->weaponData.animationType.get());
			if (weap->IsTwoHandedAxe()) {
				weap->weaponData.animationType = RE::WEAPON_TYPE::kOneHandAxe;
			} else if (weap->IsTwoHandedSword()) {
				weap->weaponData.animationType = RE::WEAPON_TYPE::kOneHandSword;
			}
			weap->SetEquipSlot(g_slots.right);
			g_tracked = weap->GetFormID();
			convertedWeapon = g_tracked;
			SKSE::log::info("switched {:08X} '{}' to RightHand slot, animation type {} -> {}", g_tracked, weap->GetName(),
				static_cast<int>(originalAnimType), static_cast<int>(weap->weaponData.animationType.get()));

			auto* leftObj = player->GetEquippedObject(true);
			if (leftObj == static_cast<RE::TESForm*>(weap)) {
				// Clearing the process pointer alone leaves the inventory's left equip entry behind.
				RE::ActorEquipManager::GetSingleton()->UnequipObject(
					player, weap, nullptr, 1, g_slots.left, false, true, false, false);
				// After a previous revert the mirror can exist without a left inventory entry.
				if (g_tracked && player->GetEquippedObject(false) == weap && player->GetEquippedObject(true) == weap) {
					player->GetActorRuntimeData().currentProcess->equippedObjects[RE::AIProcess::Hands::kLeft] = nullptr;
				}
				if (!g_tracked || player->GetEquippedObject(false) != weap || player->GetEquippedObject(true)) {
					Revert("left slot unavailable");
					return;
				}
			}
		}

		void OnObject(RE::ActorEquipManager* manager, RE::Actor* actor, RE::TESBoundObject* object, RE::ExtraDataList* extra,
			std::uint32_t count, const RE::BGSEquipSlot* slot, bool queue, bool force, bool sound, bool apply)
		{
			if (actor == RE::PlayerCharacter::GetSingleton() && object) {
				SKSE::log::info("EquipObject '{}' slot={:08X} armed={:08X} tracked={:08X}",
					object->GetName(), slot ? slot->GetFormID() : 0u, armed.load(), g_tracked);
			}
			if (g_tracked && actor == RE::PlayerCharacter::GetSingleton() && object && object->As<RE::TESObjectWEAP>() &&
				object->GetFormID() != g_tracked) {
				// A different weapon must be allowed to replace the tracked one.
				g_tracked = 0;
			}
			equipObject(manager, actor, object, extra, count, slot, queue, force, sound, apply);
		}

		bool InstallEquipHook()
		{
			REL::Relocation<EquipObjectFn> objectEntry{ RELOCATION_ID(37938, 38894) };
			equipObject = objectEntry.get();
			if (DetourTransactionBegin() != NO_ERROR) return false;
			if (DetourUpdateThread(GetCurrentThread()) != NO_ERROR ||
				DetourAttach(reinterpret_cast<PVOID*>(&equipObject), reinterpret_cast<PVOID>(OnObject)) != NO_ERROR) {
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

				if (device == settings.toggleDevice && code == settings.toggleKey) {
					SKSE::GetTaskInterface()->AddTask([] { Toggle(); });
					continue;
				}

				if (settings.autoRevertOnSheathe && armed) {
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
			if (who != player || !armed) {
				return RE::BSEventNotifyControl::kContinue;
			}

			if (a_event->baseObject == armed) {
				SKSE::GetTaskInterface()->AddTask([] {
					auto* actor = RE::PlayerCharacter::GetSingleton();
					if (!armed || !actor) return;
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
		case SKSE::MessagingInterface::kSaveGame:
			Disable("save/load");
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

	return true;
}
