#include "PCH.h"
#include "test_ipc.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <fstream>
#include <functional>
#include <future>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <windows.h>

namespace GripSwitchTests
{
	namespace
	{
		constexpr const char* kConfigPath = "Data/SKSE/Plugins/GripSwitchTests.cfg";

		// Vanilla Skyrim.esm FormIDs (zero mod dependencies)
		constexpr RE::FormID kRightHandSlot = 0x00013F42;
		constexpr RE::FormID kLeftHandSlot = 0x00013F43;
		constexpr RE::FormID kBothHandsSlot = 0x00013F45;

		constexpr RE::FormID kIronWarhammer = 0x00013981;  // kTwoHandAxe (type 6)
		constexpr RE::FormID kIronGreatsword = 0x0001359D; // kTwoHandSword (type 5)
		constexpr RE::FormID kIronDagger = 0x0001397E;     // kOneHandDagger (type 2)
		constexpr RE::FormID kIronSword = 0x00012EB7;      // kOneHandSword (type 1)
		constexpr RE::FormID kHuntingBow = 0x00013985;     // kBow
		constexpr RE::FormID kIronShield = 0x00012EB6;     // Shield
		constexpr RE::FormID kTorch = 0x0001D4EC;          // Torch
		constexpr RE::FormID kFlamesSpell = 0x00012FCD;    // Flames
		constexpr RE::FormID kBoundBattleaxeSpell = 0x000211EC;
		constexpr RE::FormID kBoundSwordSpell = 0x000211EB;

		struct RunConfig
		{
			bool        enabled{ false };
			std::string saveName;
			std::string filter;
			std::string resultsPath{ "Data/SKSE/Plugins/GripSwitchTests.results.json" };
			bool        exitAfter{ true };
		};

		RunConfig             g_cfg;
		std::atomic<bool>     g_saveLoadRequested{ false };
		std::atomic<bool>     g_testsStarted{ false };

		struct AnimEventRecord
		{
			std::uint64_t ms{ 0 };
			std::string   tag;
			std::int32_t  rt{ -1 };
			std::int32_t  re{ -1 };
			std::int32_t  lt{ -1 };
			std::int32_t  mode{ -1 };
			std::int32_t  iState{ -1 };
		};

		std::mutex                   g_eventMutex;
		std::vector<AnimEventRecord> g_events;
		std::uint64_t                g_runStartMs{ 0 };

		std::uint64_t NowMs()
		{
			return ::GetTickCount64();
		}

		std::string ToLower(std::string s)
		{
			std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
				return static_cast<char>(std::tolower(c));
			});
			return s;
		}

		std::string JsonEscape(std::string_view in)
		{
			std::string out;
			out.reserve(in.size() + 8);
			for (char c : in) {
				switch (c) {
				case '"':  out += "\\\""; break;
				case '\\': out += "\\\\"; break;
				case '\n': out += "\\n"; break;
				case '\r': out += "\\r"; break;
				case '\t': out += "\\t"; break;
				default:
					if (static_cast<unsigned char>(c) < 0x20) {
						out += ' ';
					} else {
						out += c;
					}
					break;
				}
			}
			return out;
		}

		bool LoadConfig()
		{
			std::ifstream f(kConfigPath);
			if (!f.is_open()) {
				return false;
			}
			g_cfg = RunConfig{};
			g_cfg.enabled = true;
			std::string line;
			while (std::getline(f, line)) {
				while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
					line.pop_back();
				}
				if (line.empty() || line[0] == '#') {
					continue;
				}
				const auto eq = line.find('=');
				if (eq == std::string::npos) {
					continue;
				}
				const auto key = line.substr(0, eq);
				const auto val = line.substr(eq + 1);
				if (key == "save") {
					g_cfg.saveName = val;
				} else if (key == "filter") {
					g_cfg.filter = val;
				} else if (key == "results") {
					g_cfg.resultsPath = val;
				} else if (key == "exit_after") {
					g_cfg.exitAfter = (val != "0" && val != "false");
				}
			}
			return g_cfg.enabled;
		}

		template <class Fn>
		auto RunOnGameThread(Fn&& a_fn) -> decltype(a_fn())
		{
			using Ret = decltype(a_fn());
			auto prom = std::make_shared<std::promise<Ret>>();
			auto fut = prom->get_future();
			SKSE::GetTaskInterface()->AddTask([prom, fn = std::forward<Fn>(a_fn)]() mutable {
				try {
					if constexpr (std::is_void_v<Ret>) {
						fn();
						prom->set_value();
					} else {
						prom->set_value(fn());
					}
				} catch (...) {
					prom->set_exception(std::current_exception());
				}
			});
			return fut.get();
		}

		void SleepMs(std::uint32_t a_ms)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(a_ms));
		}

		class TestAnimSink final : public RE::BSTEventSink<RE::BSAnimationGraphEvent>
		{
		public:
			static TestAnimSink* GetSingleton()
			{
				static TestAnimSink s;
				return &s;
			}

			RE::BSEventNotifyControl ProcessEvent(
				const RE::BSAnimationGraphEvent* a_event,
				RE::BSTEventSource<RE::BSAnimationGraphEvent>*) override
			{
				if (!a_event) {
					return RE::BSEventNotifyControl::kContinue;
				}
				AnimEventRecord rec;
				rec.ms = NowMs() - g_runStartMs;
				rec.tag = a_event->tag.c_str() ? a_event->tag.c_str() : "";
				if (auto* player = RE::PlayerCharacter::GetSingleton()) {
					player->GetGraphVariableInt("iRightHandType", rec.rt);
					player->GetGraphVariableInt("iRightHandEquipped", rec.re);
					player->GetGraphVariableInt("iLeftHandType", rec.lt);
					player->GetGraphVariableInt("iGripSwitchMode", rec.mode);
					player->GetGraphVariableInt("iState", rec.iState);
				}
				std::lock_guard lock(g_eventMutex);
				if (g_events.size() > 2000) {
					g_events.erase(g_events.begin(), g_events.begin() + 1000);
				}
				g_events.push_back(std::move(rec));
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		void ClearEvents()
		{
			std::lock_guard lock(g_eventMutex);
			g_events.clear();
		}

		std::vector<AnimEventRecord> GetEventsSnapshot()
		{
			std::lock_guard lock(g_eventMutex);
			return g_events;
		}

		int CountEvents(std::string_view a_tag)
		{
			std::lock_guard lock(g_eventMutex);
			int n = 0;
			for (const auto& e : g_events) {
				if (e.tag == a_tag) {
					++n;
				}
			}
			return n;
		}

		bool WaitForEvent(std::string_view a_tag, std::uint32_t a_timeoutMs, std::size_t a_fromIndex = 0)
		{
			const auto deadline = NowMs() + a_timeoutMs;
			while (NowMs() < deadline) {
				{
					std::lock_guard lock(g_eventMutex);
					for (std::size_t i = a_fromIndex; i < g_events.size(); ++i) {
						if (g_events[i].tag == a_tag) {
							return true;
						}
					}
				}
				SleepMs(20);
			}
			return false;
		}

		std::size_t EventMark()
		{
			std::lock_guard lock(g_eventMutex);
			return g_events.size();
		}

		struct GraphSnapshot
		{
			std::int32_t             rt{ -1 };
			std::int32_t             re{ -1 };
			std::int32_t             lt{ -1 };
			std::int32_t             mode{ -1 };
			std::int32_t             iState{ -1 };
			std::vector<std::string> clips;
		};

		struct BoneSnapshot
		{
			int weaponHand{ 0 };
			int weaponBack{ 0 };
			int weaponMace{ 0 };
			int weaponAxe{ 0 };
			int weaponSword{ 0 };
			int shield{ 0 };
			int torch{ 0 };
		};

		struct StateSnapshot
		{
			int                        weaponState{ 0 };
			std::uint32_t              rightForm{ 0 };
			std::uint32_t              leftForm{ 0 };
			std::string                rightName;
			std::string                leftName;
			bool                       isFirstPerson{ false };
			int                        boundEffectCount{ 0 };
			float                      weaponSpeedMult{ 0.0f };
			GripSwitchIPC::TestState   modState{};
			GraphSnapshot              graph3P;
			GraphSnapshot              graph1P;
			BoneSnapshot               bones3P;
			BoneSnapshot               bones1P;
		};

		void CollectClips(RE::BShkbAnimationGraph* a_graph, std::vector<std::string>& a_out)
		{
			if (!a_graph || !a_graph->behaviorGraph || !a_graph->behaviorGraph->activeNodes) {
				return;
			}
			const auto& nodes = *a_graph->behaviorGraph->activeNodes;
			for (int i = 0; i < nodes.size(); ++i) {
				auto* node = nodes[i].nodeClone ? nodes[i].nodeClone : nodes[i].nodeTemplate;
				if (!node) {
					continue;
				}
				// Safe RTTI/vtable check via hkClass name or dynamic_cast-free check on hkbClipGenerator
				auto* clip = skyrim_cast<RE::hkbClipGenerator*>(node);
				if (clip && clip->animationName.c_str() && clip->animationName.c_str()[0] != '\0') {
					a_out.emplace_back(clip->animationName.c_str());
				}
			}
		}

		GraphSnapshot ReadGraph(RE::BShkbAnimationGraph* a_graph)
		{
			GraphSnapshot gs;
			if (!a_graph) {
				return gs;
			}
			a_graph->GetGraphVariableInt("iRightHandType", gs.rt);
			a_graph->GetGraphVariableInt("iRightHandEquipped", gs.re);
			a_graph->GetGraphVariableInt("iLeftHandType", gs.lt);
			a_graph->GetGraphVariableInt("iGripSwitchMode", gs.mode);
			a_graph->GetGraphVariableInt("iState", gs.iState);
			CollectClips(a_graph, gs.clips);
			return gs;
		}

		int CountNodeChildren(RE::NiAVObject* a_root, const char* a_boneName)
		{
			if (!a_root) {
				return 0;
			}
			auto* obj = a_root->GetObjectByName(a_boneName);
			auto* node = obj ? obj->AsNode() : nullptr;
			if (!node) {
				return 0;
			}
			int count = 0;
			for (auto& child : node->GetChildren()) {
				if (child && !child->GetAppCulled()) {
					++count;
				}
			}
			return count;
		}

		BoneSnapshot ReadBones(RE::NiAVObject* a_root)
		{
			BoneSnapshot b;
			b.weaponHand = CountNodeChildren(a_root, "Weapon");
			b.weaponBack = CountNodeChildren(a_root, "WeaponBack");
			b.weaponMace = CountNodeChildren(a_root, "WeaponMace");
			b.weaponAxe = CountNodeChildren(a_root, "WeaponAxe");
			b.weaponSword = CountNodeChildren(a_root, "WeaponSword");
			b.shield = CountNodeChildren(a_root, "SHIELD");
			b.torch = CountNodeChildren(a_root, "Torch");
			return b;
		}

		GripSwitchIPC::TestState QueryModStateOnGameThread()
		{
			GripSwitchIPC::TestState st{};
			if (auto* msg = SKSE::GetMessagingInterface()) {
				msg->Dispatch(GripSwitchIPC::kQueryState, &st, sizeof(st), GripSwitchIPC::kPluginName);
			}
			return st;
		}

		StateSnapshot CaptureState()
		{
			return RunOnGameThread([]() -> StateSnapshot {
				StateSnapshot s;
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (!player) {
					return s;
				}
				s.weaponState = static_cast<int>(player->AsActorState()->GetWeaponState());
				if (auto* r = player->GetEquippedObject(false)) {
					s.rightForm = r->GetFormID();
					s.rightName = r->GetName() ? r->GetName() : "";
				}
				if (auto* l = player->GetEquippedObject(true)) {
					s.leftForm = l->GetFormID();
					s.leftName = l->GetName() ? l->GetName() : "";
				}
				if (auto* cam = RE::PlayerCamera::GetSingleton()) {
					s.isFirstPerson = cam->IsInFirstPerson();
				}
				if (auto* mt = player->AsMagicTarget()) {
					if (auto* list = mt->GetActiveEffectList()) {
						for (auto* eff : *list) {
							if (eff && eff->effect && eff->effect->baseEffect &&
								eff->effect->baseEffect->HasArchetype(RE::EffectArchetypes::ArchetypeID::kBoundWeapon) &&
								!eff->flags.any(RE::ActiveEffect::Flag::kInactive) &&
								!eff->flags.any(RE::ActiveEffect::Flag::kDispelled)) {
								++s.boundEffectCount;
							}
						}
					}
				}
				s.weaponSpeedMult = player->AsActorValueOwner()->GetActorValue(RE::ActorValue::kWeaponSpeedMult);
				s.modState = QueryModStateOnGameThread();

				RE::BSTSmartPointer<RE::BSAnimationGraphManager> mgr;
				if (player->GetAnimationGraphManager(mgr) && mgr) {
					if (mgr->graphs.size() > 0 && mgr->graphs[0]) {
						s.graph3P = ReadGraph(mgr->graphs[0].get());
					}
					if (mgr->graphs.size() > 1 && mgr->graphs[1]) {
						s.graph1P = ReadGraph(mgr->graphs[1].get());
					}
				}
				s.bones3P = ReadBones(player->Get3D(false));
				s.bones1P = ReadBones(player->Get3D(true));
				return s;
			});
		}

		// --- Engine action drivers ---

		void SetSettings(bool a_remember, bool a_autoGrip, bool a_sheathOnHip)
		{
			RunOnGameThread([=] {
				GripSwitchIPC::TestSettings s{ a_remember, a_autoGrip, a_sheathOnHip };
				if (auto* msg = SKSE::GetMessagingInterface()) {
					msg->Dispatch(GripSwitchIPC::kSetSettings, &s, sizeof(s), GripSwitchIPC::kPluginName);
				}
			});
		}

		void ClearRemembered()
		{
			RunOnGameThread([] {
				if (auto* msg = SKSE::GetMessagingInterface()) {
					msg->Dispatch(GripSwitchIPC::kClearRemembered, nullptr, 0, GripSwitchIPC::kPluginName);
				}
			});
		}

		void ToggleGrip()
		{
			RunOnGameThread([] {
				if (auto* msg = SKSE::GetMessagingInterface()) {
					msg->Dispatch(GripSwitchIPC::kToggleGrip, nullptr, 0, GripSwitchIPC::kPluginName);
				}
			});
		}

		void EnsureInventory()
		{
			RunOnGameThread([] {
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (!player) {
					return;
				}
				const RE::FormID items[] = {
					kIronWarhammer, kIronGreatsword, kIronDagger, kIronSword, kHuntingBow, kIronShield, kTorch
				};
				auto inv = player->GetInventory();
				for (auto id : items) {
					auto* obj = RE::TESForm::LookupByID<RE::TESBoundObject>(id);
					if (!obj) {
						continue;
					}
					auto it = inv.find(obj);
					if (it == inv.end() || it->second.first <= 0) {
						player->AddObjectToContainer(obj, nullptr, 1, nullptr);
					}
				}
				const RE::FormID spells[] = { kFlamesSpell, kBoundBattleaxeSpell, kBoundSwordSpell };
				for (auto id : spells) {
					if (auto* sp = RE::TESForm::LookupByID<RE::SpellItem>(id)) {
						if (!player->HasSpell(sp)) {
							player->AddSpell(sp);
						}
					}
				}
			});
		}

		void EquipItem(RE::FormID a_formId, RE::FormID a_slotId = 0)
		{
			RunOnGameThread([=] {
				auto* player = RE::PlayerCharacter::GetSingleton();
				auto* obj = RE::TESForm::LookupByID<RE::TESBoundObject>(a_formId);
				auto* slot = a_slotId ? RE::TESForm::LookupByID<RE::BGSEquipSlot>(a_slotId) : nullptr;
				if (player && obj) {
					RE::ActorEquipManager::GetSingleton()->EquipObject(player, obj, nullptr, 1, slot, false, false, false, false);
				}
			});
		}

		void UnequipItem(RE::FormID a_formId, RE::FormID a_slotId = 0)
		{
			RunOnGameThread([=] {
				auto* player = RE::PlayerCharacter::GetSingleton();
				auto* obj = RE::TESForm::LookupByID<RE::TESBoundObject>(a_formId);
				auto* slot = a_slotId ? RE::TESForm::LookupByID<RE::BGSEquipSlot>(a_slotId) : nullptr;
				if (player && obj) {
					RE::ActorEquipManager::GetSingleton()->UnequipObject(player, obj, nullptr, 1, slot, false, false, false, false, nullptr);
				}
			});
		}

		void EquipSpell(RE::FormID a_spellId, RE::FormID a_slotId)
		{
			RunOnGameThread([=] {
				auto* player = RE::PlayerCharacter::GetSingleton();
				auto* sp = RE::TESForm::LookupByID<RE::SpellItem>(a_spellId);
				auto* slot = RE::TESForm::LookupByID<RE::BGSEquipSlot>(a_slotId);
				if (player && sp && slot) {
					RE::ActorEquipManager::GetSingleton()->EquipSpell(player, sp, slot);
				}
			});
		}

		void UnequipSpell(RE::FormID a_spellId, RE::FormID a_slotId)
		{
			RunOnGameThread([=] {
				auto* player = RE::PlayerCharacter::GetSingleton();
				auto* sp = RE::TESForm::LookupByID<RE::SpellItem>(a_spellId);
				auto* slot = RE::TESForm::LookupByID<RE::BGSEquipSlot>(a_slotId);
				if (player && sp) {
					player->DeselectSpell(sp);
					if (slot) {
						RE::ActorEquipManager::GetSingleton()->UnequipObject(player, sp, nullptr, 1, slot, false, false, false, false, nullptr);
					}
				}
			});
		}

		void EquipItemAndWait(RE::FormID a_formId, RE::FormID a_slotId)
		{
			const auto mark = EventMark();
			EquipItem(a_formId, a_slotId);
			if (WaitForEvent("weaponDraw", 1800, mark)) {
				const auto postDraw = EventMark();
				WaitForEvent("attackStop", 2000, postDraw);
			} else {
				WaitForEvent("attackStop", 1000, mark);
			}
			SleepMs(150);
		}

		void EquipSpellAndWait(RE::FormID a_spellId, RE::FormID a_slotId)
		{
			const auto mark = EventMark();
			EquipSpell(a_spellId, a_slotId);
			if (WaitForEvent("weaponDraw", 1800, mark)) {
				const auto postDraw = EventMark();
				WaitForEvent("attackStop", 2000, postDraw);
			} else {
				WaitForEvent("attackStop", 1000, mark);
			}
			SleepMs(150);
		}

		void CastBoundSpell(RE::FormID a_spellId, bool a_leftHand)
		{
			RunOnGameThread([=] {
				auto* player = RE::PlayerCharacter::GetSingleton();
				auto* sp = RE::TESForm::LookupByID<RE::SpellItem>(a_spellId);
				if (!player || !sp) {
					return;
				}
				const auto source = a_leftHand ? RE::MagicSystem::CastingSource::kLeftHand
				                               : RE::MagicSystem::CastingSource::kRightHand;
				if (auto* caster = player->GetMagicCaster(source)) {
					caster->CastSpellImmediate(sp, false, nullptr, 1.0f, false, 0.0f, nullptr);
				}
			});
		}

		void DrawWeapon(bool a_draw)
		{
			RunOnGameThread([=] {
				if (auto* player = RE::PlayerCharacter::GetSingleton()) {
					player->DrawWeaponMagicHands(a_draw);
				}
			});
		}

		void DrawAndWait(bool a_draw)
		{
			const auto mark = EventMark();
			DrawWeapon(a_draw);
			if (a_draw) {
				if (WaitForEvent("weaponDraw", 2500, mark)) {
					const auto postDraw = EventMark();
					WaitForEvent("attackStop", 2000, postDraw);
				}
				SleepMs(200);
			} else {
				WaitForEvent("WeaponSheathe", 2500, mark);
				SleepMs(300);
			}
		}
		void SetCamera(bool a_firstPerson)
		{
			RunOnGameThread([=] {
				if (auto* cam = RE::PlayerCamera::GetSingleton()) {
					if (a_firstPerson) {
						cam->ForceFirstPerson();
					} else {
						cam->ForceThirdPerson();
					}
				}
			});
		}

		bool SendAnimEvent(const char* a_eventName)
		{
			return RunOnGameThread([a_eventName]() -> bool {
				auto* player = RE::PlayerCharacter::GetSingleton();
				return player ? player->NotifyAnimationGraph(a_eventName) : false;
			});
		}

		enum class MoveMode
		{
			kStanding,
			kWalking,
			kRunning,
			kErratic
		};

		void SetMoveVec(float a_x, float a_y, bool a_running = true)
		{
			RunOnGameThread([=] {
				if (auto* pc = RE::PlayerControls::GetSingleton()) {
					pc->data.running = a_running;
					pc->data.moveInputVec.x = a_x;
					pc->data.moveInputVec.y = a_y;
				}
			});
		}

		void ResetPlayerClean()
		{
			SetMoveVec(0.0f, 0.0f, true);
			SetCamera(false);
			SetSettings(false, false, true);
			ClearRemembered();
			DrawWeapon(false);
			SleepMs(400);
			RunOnGameThread([] {
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (!player) return;
				auto* mgr = RE::ActorEquipManager::GetSingleton();
				auto* rSlot = RE::TESForm::LookupByID<RE::BGSEquipSlot>(kRightHandSlot);
				auto* lSlot = RE::TESForm::LookupByID<RE::BGSEquipSlot>(kLeftHandSlot);
				if (auto* r = player->GetEquippedObject(false)) {
					if (auto* bo = r->As<RE::TESBoundObject>()) {
						mgr->UnequipObject(player, bo, nullptr, 1, rSlot, false, false, false, false, nullptr);
					}
				}
				if (auto* l = player->GetEquippedObject(true)) {
					if (auto* bo = l->As<RE::TESBoundObject>()) {
						mgr->UnequipObject(player, bo, nullptr, 1, lSlot, false, false, false, false, nullptr);
					}
				}
				for (auto slotIdx : { RE::Actor::SlotTypes::kLeftHand, RE::Actor::SlotTypes::kRightHand }) {
					if (auto* magic = player->GetActorRuntimeData().selectedSpells[slotIdx]) {
						if (auto* sp = magic->As<RE::SpellItem>()) {
							player->DeselectSpell(sp);
						}
					}
				}
				// Dispel any lingering bound weapon effects
				if (auto* mt = player->AsMagicTarget()) {
					if (auto* list = mt->GetActiveEffectList()) {
						for (auto* eff : *list) {
							if (eff && eff->effect && eff->effect->baseEffect &&
								eff->effect->baseEffect->HasArchetype(RE::EffectArchetypes::ArchetypeID::kBoundWeapon)) {
								eff->Dispel(true);
							}
						}
					}
				}
			});
			SleepMs(350);
			ClearEvents();
		}

		// --- Assertion helpers ---

		bool ClipsContainAny(const std::vector<std::string>& a_clips, std::initializer_list<const char*> a_needles)
		{
			for (const auto& clip : a_clips) {
				const auto low = ToLower(clip);
				for (const char* needle : a_needles) {
					if (low.find(needle) != std::string::npos) {
						return true;
					}
				}
			}
			return false;
		}

		struct TestFailure
		{
			std::string                  message;
			StateSnapshot                snapshot;
			std::vector<AnimEventRecord> recentEvents;
		};

		struct TestResult
		{
			std::string              name;
			bool                     passed{ true };
			std::uint64_t            durationMs{ 0 };
			std::vector<TestFailure> failures;
		};

		struct TestContext
		{
			TestResult result;

			void Check(bool a_cond, const std::string& a_msg)
			{
				if (a_cond) {
					return;
				}
				result.passed = false;
				TestFailure f;
				f.message = a_msg;
				f.snapshot = CaptureState();
				auto ev = GetEventsSnapshot();
				if (ev.size() > 30) {
					ev.erase(ev.begin(), ev.end() - 30);
				}
				f.recentEvents = std::move(ev);
				result.failures.push_back(std::move(f));
				SKSE::log::warn("[TEST FAIL] {}: {}", result.name, a_msg);
			}

			void CheckNoH2H(const StateSnapshot& a_st, const std::string& a_when)
			{
				const bool h2h3 = ClipsContainAny(a_st.graph3P.clips, { "h2h_" });
				const bool h2h1 = ClipsContainAny(a_st.graph1P.clips, { "h2h_" });
				Check(!h2h3, a_when + ": 3P entered h2h clip");
				Check(!h2h1, a_when + ": 1P entered h2h clip");
			}

			void CheckCanSwing(const std::string& a_when, MoveMode a_move)
			{
				static constexpr float kErraticDirs[4][2] = {
					{ -1.0f,  1.0f },  // strafe left + forward
					{  1.0f, -1.0f },  // strafe right + back
					{ -1.0f, -1.0f },  // strafe left + back
					{  1.0f,  1.0f }   // strafe right + forward
				};
				const auto mark = EventMark();
				if (a_move == MoveMode::kWalking) {
					SetMoveVec(0.0f, 1.0f, false);
					SleepMs(120);
				} else if (a_move == MoveMode::kRunning) {
					SetMoveVec(0.0f, 1.0f, true);
					SleepMs(120);
				} else if (a_move == MoveMode::kErratic) {
					SetMoveVec(kErraticDirs[0][0], kErraticDirs[0][1], true);
					SleepMs(80);
				}
				SendAnimEvent("attackStart");

				bool sawSwing = false;
				bool sawStop = false;
				int  preHitCount = 0;
				const auto deadline = NowMs() + 3500;
				int step = 1;
				while (NowMs() < deadline) {
					if (a_move == MoveMode::kErratic) {
						const auto& d = kErraticDirs[step % 4];
						SetMoveVec(d[0], d[1], true);
						++step;
					}
					SleepMs(50);
					auto evs = GetEventsSnapshot();
					preHitCount = 0;
					for (std::size_t i = mark; i < evs.size(); ++i) {
						if (evs[i].tag == "weaponSwing" || evs[i].tag == "HitFrame") {
							sawSwing = true;
						}
						if (evs[i].tag == "preHitFrame") {
							++preHitCount;
						}
						if (sawSwing && evs[i].tag == "attackStop") {
							sawStop = true;
						}
					}
					if (sawSwing && sawStop) {
						break;
					}
				}
				if (a_move != MoveMode::kStanding) {
					SetMoveVec(0.0f, 0.0f, true);
					SleepMs(120);
				}
				Check(sawSwing, a_when + ": swing never reached weaponSwing/HitFrame");
				Check(sawStop, a_when + ": swing never reached attackStop");
				Check(preHitCount <= 2, a_when + ": swing re-initiated repeatedly (preHitFrame=" + std::to_string(preHitCount) + ")");
			}

			void CheckCanSwing(const std::string& a_when, bool a_erraticMove)
			{
				CheckCanSwing(a_when, a_erraticMove ? MoveMode::kErratic : MoveMode::kStanding);
			}

			void CheckCanBlock(const std::string& a_when)
			{
				const auto mark = EventMark();
				SendAnimEvent("blockStart");
				const bool started = WaitForEvent("blockStartOut", 1000, mark);
				SleepMs(200);
				SendAnimEvent("blockStop");
				const bool stopped = WaitForEvent("blockStop", 1000, mark);
				Check(started, a_when + ": block never reached blockStartOut");
				Check(stopped, a_when + ": block never reached blockStop");
			}

			void CheckSheatheAndUnsheathe(const std::string& a_when, bool a_expect1H, bool a_sheathOnHip, MoveMode a_drawMove)
			{
				// Sheathe
				const auto markSheathe = EventMark();
				DrawWeapon(false);
				const bool sheathed = WaitForEvent("WeaponSheathe", 2500, markSheathe);
				SleepMs(350);
				Check(sheathed, a_when + ": WeaponSheathe did not fire");
				auto sheatheEvs = GetEventsSnapshot();
				std::int32_t sheatheRt = -1;
				for (std::size_t i = markSheathe; i < sheatheEvs.size(); ++i) {
					if (sheatheEvs[i].tag == "BeginWeaponSheathe") {
						sheatheRt = sheatheEvs[i].rt;
						break;
					}
				}
				if (a_expect1H && a_sheathOnHip) {
					Check(sheatheRt == 1 || sheatheRt == 2 || sheatheRt == 4,
						a_when + ": expected 1H hip-sheathe animation (rt=1/2/4), got rt=" + std::to_string(sheatheRt));
				} else {
					Check(sheatheRt == 5 || sheatheRt == 6,
						a_when + ": expected 2H back-sheathe animation (rt=5/6), got rt=" + std::to_string(sheatheRt));
				}


				auto stSheathed = CaptureState();
				if (a_expect1H && a_sheathOnHip) {
					const bool onHip = (stSheathed.bones3P.weaponMace > 0 ||
					                    stSheathed.bones3P.weaponAxe > 0 ||
					                    stSheathed.bones3P.weaponSword > 0);
					Check(onHip, a_when + ": expected weapon on hip bone when sheathOnHip=true");
				} else {
					Check(stSheathed.bones3P.weaponBack > 0, a_when + ": expected weapon on WeaponBack when 2H or sheathOnHip=false");
				}

				// Unsheathe (standing, walking, or running)
				const auto markDraw = EventMark();
				if (a_drawMove == MoveMode::kWalking) {
					SetMoveVec(0.0f, 1.0f, false);
					SleepMs(150);
				} else if (a_drawMove == MoveMode::kRunning) {
					SetMoveVec(0.0f, 1.0f, true);
					SleepMs(150);
				}
				DrawWeapon(true);
				const bool drew = WaitForEvent("weaponDraw", 2500, markDraw);
				if (drew) {
					const auto postDraw = EventMark();
					WaitForEvent("attackStop", 2000, postDraw);
				}
				SleepMs(200);
				auto stDrawn = CaptureState();
				if (a_drawMove != MoveMode::kStanding) {
					SetMoveVec(0.0f, 0.0f, true);
					SleepMs(150);
				}

				Check(drew, a_when + ": weaponDraw did not fire");
				Check(stDrawn.bones3P.weaponHand > 0, a_when + ": weapon not attached to 3P Weapon hand bone after draw");
				CheckNoH2H(stDrawn, a_when + " after draw");

				// Count BeginWeaponDraw events to detect double-draw cut-off & check draw animation type
				auto evs = GetEventsSnapshot();
				int drawStarts = 0;
				std::int32_t drawRt = -1;
				for (std::size_t i = markDraw; i < evs.size(); ++i) {
					if (evs[i].tag == "BeginWeaponDraw") {
						if (drawStarts == 0) {
							drawRt = evs[i].rt;
						}
						++drawStarts;
					}
				}
				Check(drawStarts == 1, a_when + ": expected 1 BeginWeaponDraw, got " + std::to_string(drawStarts));
				if (a_expect1H && a_sheathOnHip) {
					Check(drawRt == 1 || drawRt == 2 || drawRt == 4,
						a_when + ": expected 1H hip-draw animation (rt=1/2/4), got rt=" + std::to_string(drawRt));
				} else {
					Check(drawRt == 5 || drawRt == 6,
						a_when + ": expected 2H back-draw animation (rt=5/6), got rt=" + std::to_string(drawRt));
				}

				if (a_expect1H) {
					Check(stDrawn.graph3P.mode == 1, a_when + ": expected 3P iGripSwitchMode==1 after draw");
					const bool has2HRunOrIdle = ClipsContainAny(stDrawn.graph3P.clips, { "2hm_idle", "2hw_idle", "2hm_run", "2hw_run", "2hm_walk", "2hw_walk" });
					Check(!has2HRunOrIdle, a_when + ": 2H hold/locomotion clip active after 1H unsheathe");
				} else {
					Check(stDrawn.graph3P.mode == 0, a_when + ": expected 3P iGripSwitchMode==0 in 2H mode");
				}
			}

			void CheckSheatheAndUnsheathe(const std::string& a_when, bool a_expect1H, bool a_sheathOnHip, bool a_runOnDraw)
			{
				CheckSheatheAndUnsheathe(a_when, a_expect1H, a_sheathOnHip, a_runOnDraw ? MoveMode::kRunning : MoveMode::kStanding);
			}
		};

		// --- Test cases ---

		using TestFn = std::function<void(TestContext&)>;
		struct TestCase
		{
			std::string name;
			TestFn      fn;
		};

		std::vector<TestCase> BuildTestSuite()
		{
			std::vector<TestCase> suite;

			suite.push_back({ "01_control_2h_warhammer", [](TestContext& t) {
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SleepMs(300);
				DrawAndWait(true);
				auto st = CaptureState();
				t.Check(st.rightForm == kIronWarhammer, "warhammer not equipped");
				t.Check(st.graph3P.mode == 0, "expected mode=0 in 2H");
				t.Check(st.bones3P.weaponHand > 0, "warhammer not in 3P hand");
				t.CheckNoH2H(st, "2H warhammer drawn");
				t.CheckCanSwing("2H warhammer standing", false);
				t.CheckCanSwing("2H warhammer erratic move", true);
				t.CheckCanBlock("2H warhammer block");
				t.CheckSheatheAndUnsheathe("2H warhammer sheathe/draw", false, false, false);
			} });

			suite.push_back({ "02_control_2h_greatsword", [](TestContext& t) {
				EquipItem(kIronGreatsword, kBothHandsSlot);
				SleepMs(300);
				DrawAndWait(true);
				auto st = CaptureState();
				t.Check(st.rightForm == kIronGreatsword, "greatsword not equipped");
				t.Check(st.graph3P.mode == 0, "expected mode=0 in 2H");
				t.CheckCanSwing("2H greatsword erratic move", true);
				t.CheckCanBlock("2H greatsword block");
			} });

			suite.push_back({ "03_manual_warhammer_hip", [](TestContext& t) {
				SetSettings(true, false, true);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SleepMs(250);
				DrawAndWait(true);

				ToggleGrip();
				SleepMs(500);
				auto st = CaptureState();
				t.Check(st.graph3P.mode == 1, "3P mode should be 1 after manual toggle");
				t.Check(st.graph3P.rt == 4, "3P iRightHandType should be 4 (mace) for warhammer");
				t.Check(st.bones3P.weaponHand > 0, "weapon missing from 3P hand in 1H");
				t.CheckNoH2H(st, "manual 1H warhammer");
				t.CheckCanSwing("manual 1H warhammer standing", false);
				t.CheckCanSwing("manual 1H warhammer erratic move", true);
				t.CheckCanBlock("manual 1H warhammer block");
				t.CheckSheatheAndUnsheathe("manual 1H hip standing", true, true, false);
				t.CheckSheatheAndUnsheathe("manual 1H hip running", true, true, true);
				t.CheckCanSwing("manual 1H after running draw", false);

				ToggleGrip();
				SleepMs(500);
				auto st2 = CaptureState();
				t.Check(st2.graph3P.mode == 0, "3P mode should be 0 after revert to 2H");
				t.CheckCanSwing("reverted 2H warhammer", false);
				t.CheckCanBlock("reverted 2H warhammer block");
			} });

			suite.push_back({ "04_manual_warhammer_back", [](TestContext& t) {
				SetSettings(true, false, false);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SleepMs(250);
				DrawAndWait(true);

				ToggleGrip();
				SleepMs(500);
				t.CheckSheatheAndUnsheathe("manual 1H back standing", true, false, false);
				t.CheckSheatheAndUnsheathe("manual 1H back running", true, false, true);
				t.CheckCanSwing("manual 1H back after running draw", true);
				t.CheckCanBlock("manual 1H back block after draw");
			} });

			suite.push_back({ "05_manual_greatsword", [](TestContext& t) {
				SetSettings(true, false, true);
				EquipItem(kIronGreatsword, kBothHandsSlot);
				SleepMs(250);
				DrawAndWait(true);

				ToggleGrip();
				SleepMs(500);
				auto st = CaptureState();
				t.Check(st.graph3P.mode == 1, "greatsword 1H mode should be 1");
				t.Check(st.graph3P.rt == 1, "greatsword 1H iRightHandType should be 1 (sword)");
				t.CheckNoH2H(st, "manual 1H greatsword");
				t.CheckCanSwing("manual 1H greatsword erratic move", true);
				t.CheckCanBlock("manual 1H greatsword block");

				ToggleGrip();
				SleepMs(500);
				t.CheckCanSwing("reverted 2H greatsword", false);
			} });

			suite.push_back({ "06_manual_1h_left_hand_cleanup_and_1p", [](TestContext& t) {
				SetSettings(true, false, true);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SleepMs(250);
				DrawAndWait(true);
				ToggleGrip();
				SleepMs(450);

				// Equip Flames in left hand, switch to 1st person, then revert to 2H
				EquipSpell(kFlamesSpell, kLeftHandSlot);
				SleepMs(400);
				SetCamera(true);
				SleepMs(300);
				auto st1P = CaptureState();
				t.Check(st1P.leftForm == kFlamesSpell, "Flames should be equipped in left hand");
				t.CheckNoH2H(st1P, "1P 1H+Flames");

				ToggleGrip();
				SleepMs(500);
				auto stReverted = CaptureState();
				t.Check(stReverted.leftForm != kFlamesSpell, "left-hand spell should be unequipped on revert to 2H");
				t.Check(stReverted.graph1P.lt != 9, "1P iLeftHandType should not be magic (9) after revert to 2H");
				t.Check(stReverted.graph3P.mode == 0, "3P mode should be 0 after revert");
				t.CheckCanSwing("1P reverted 2H swing", false);
				t.CheckCanBlock("1P reverted 2H block");
				SetCamera(false);
			} });

			suite.push_back({ "07_auto_grip_torch", [](TestContext& t) {
				SetSettings(false, true, false);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SleepMs(250);
				DrawAndWait(true);

				EquipItemAndWait(kTorch, kLeftHandSlot);
				auto st = CaptureState();
				t.Check(st.graph3P.mode == 1, "auto-grip torch should enter 1H");
				t.Check(st.leftForm == kTorch, "torch should be in left hand");
				t.CheckNoH2H(st, "auto-grip torch");
				t.CheckCanSwing("auto-grip torch erratic move", true);

				// Sheathe & unsheathe with torch (standing & running)
				t.CheckSheatheAndUnsheathe("auto-grip torch standing", true, false, false);
				auto stAfterSheathe = CaptureState();
				t.Check(stAfterSheathe.leftForm == kTorch, "torch should remain equipped after sheathe/unsheathe");
				t.CheckSheatheAndUnsheathe("auto-grip torch running", true, false, true);

				// Unequip torch -> auto-revert to 2H
				UnequipItem(kTorch, kLeftHandSlot);
				SleepMs(600);
				auto stRev = CaptureState();
				t.Check(stRev.graph3P.mode == 0, "unequipping torch should auto-revert to 2H");
				t.CheckCanSwing("after auto-revert from torch", false);
				t.CheckCanBlock("block after auto-revert from torch");
			} });

			suite.push_back({ "08_auto_grip_shield_3p_and_1p", [](TestContext& t) {
				SetSettings(false, true, false);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SleepMs(250);
				DrawAndWait(true);

				EquipItemAndWait(kIronShield, kLeftHandSlot);
				auto st = CaptureState();
				t.Check(st.graph3P.mode == 1, "auto-grip shield should enter 1H");
				t.Check(st.graph3P.lt == 10, "3P iLeftHandType should be 10 (shield)");
				t.Check(st.bones3P.shield > 0, "shield should be on 3P SHIELD bone");
				t.CheckCanBlock("auto-grip shield block");
				t.CheckCanSwing("auto-grip shield erratic move", true);

				// Sheathe & unsheathe with shield on back (3P and 1P)
				t.CheckSheatheAndUnsheathe("auto-grip shield back running", true, false, true);
				auto stAfter = CaptureState();
				t.Check(stAfter.graph3P.lt == 10, "3P iLeftHandType should remain 10 after draw");
				t.CheckCanBlock("auto-grip shield block after draw");

				SetCamera(true);
				SleepMs(300);
				auto st1P = CaptureState();
				t.Check(st1P.graph1P.lt == 10, "1P iLeftHandType should be 10 (shield)");
				t.CheckNoH2H(st1P, "1P auto-grip shield");
				SetCamera(false);

				UnequipItem(kIronShield, kLeftHandSlot);
				SleepMs(600);
				auto stRev = CaptureState();
				t.Check(stRev.graph3P.mode == 0, "unequipping shield should auto-revert to 2H");
				t.CheckCanSwing("after auto-revert from shield", false);
				t.CheckCanBlock("block after auto-revert from shield");
			} });

			suite.push_back({ "09_auto_grip_spell", [](TestContext& t) {
				SetSettings(false, true, false);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SleepMs(250);
				DrawAndWait(true);

				EquipSpellAndWait(kFlamesSpell, kLeftHandSlot);
				auto st = CaptureState();
				t.Check(st.graph3P.mode == 1, "auto-grip spell should enter 1H");
				t.Check(st.leftForm == kFlamesSpell, "Flames should be in left hand");
				t.CheckNoH2H(st, "auto-grip spell");
				t.CheckCanSwing("auto-grip spell swing", true);
				t.CheckSheatheAndUnsheathe("auto-grip spell back", true, false, false);
				auto stAfterSpellDraw = CaptureState();
				t.Check(stAfterSpellDraw.leftForm == kFlamesSpell, "Flames should remain equipped after back sheathe/unsheathe");
				t.CheckCanSwing("auto-grip spell after back draw", false);

				UnequipSpell(kFlamesSpell, kLeftHandSlot);
				SleepMs(600);
				auto stRev = CaptureState();
				t.Check(stRev.graph3P.mode == 0, "unequipping spell should auto-revert to 2H");
				t.CheckCanSwing("after auto-revert from spell", false);
				t.CheckCanBlock("block after auto-revert from spell");
			} });

			suite.push_back({ "10_auto_grip_offhand_weapon", [](TestContext& t) {
				SetSettings(false, true, true);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SleepMs(250);
				DrawAndWait(true);

				EquipItemAndWait(kIronDagger, kLeftHandSlot);
				auto st = CaptureState();
				t.Check(st.graph3P.mode == 1, "auto-grip dagger should enter 1H");
				t.Check(st.leftForm == kIronDagger, "dagger should be in left hand");
				t.CheckCanSwing("auto-grip offhand right swing", true);

				UnequipItem(kIronDagger, kLeftHandSlot);
				SleepMs(600);
				auto stRev = CaptureState();
				t.Check(stRev.graph3P.mode == 0, "unequipping dagger should auto-revert to 2H");
				t.CheckCanSwing("after auto-revert from dagger", false);
				t.CheckCanBlock("block after auto-revert from dagger");
			} });

			suite.push_back({ "11_bound_2h_manual_and_spell", [](TestContext& t) {
				SetSettings(true, false, true);
				CastBoundSpell(kBoundBattleaxeSpell, false);
				SleepMs(1400);
				auto st0 = CaptureState();
				t.Check(st0.boundEffectCount == 1, "expected 1 active bound effect after cast");
				t.Check(st0.bones3P.weaponHand > 0, "bound battleaxe should be in 3P hand");

				ToggleGrip();
				SleepMs(500);
				auto st1 = CaptureState();
				t.Check(st1.graph3P.mode == 1, "bound 2H should enter 1H");
				t.Check(st1.boundEffectCount == 1, "bound 2H should not dispel or stack on toggle");
				t.CheckCanSwing("bound 2H 1H swing", true);
				t.CheckCanBlock("bound 2H 1H block");

				EquipSpellAndWait(kFlamesSpell, kLeftHandSlot);
				auto stSp = CaptureState();
				t.Check(stSp.boundEffectCount == 1, "bound 2H must not dispel on left-hand spell equip");
				t.Check(stSp.leftForm == kFlamesSpell, "Flames should be in left hand");
				t.CheckNoH2H(stSp, "bound 2H 1H + Flames");
				t.CheckCanSwing("bound 2H 1H + Flames swing", false);

				UnequipSpell(kFlamesSpell, kLeftHandSlot);
				SleepMs(500);
				t.CheckCanSwing("bound 2H after unequipping Flames", false);
				t.CheckCanBlock("bound 2H block after unequipping Flames");

				// Sheathe bound 2H -> must cleanly dispel
				DrawWeapon(false);
				SleepMs(1100);
				auto stSh = CaptureState();
				t.Check(stSh.boundEffectCount == 0, "bound 2H must dispel on sheathe in 1H mode");
			} });

			suite.push_back({ "12_bound_2h_auto_grip_torch_and_spell", [](TestContext& t) {
				SetSettings(false, true, false);
				CastBoundSpell(kBoundBattleaxeSpell, false);
				SleepMs(1400);

				EquipItemAndWait(kTorch, kLeftHandSlot);
				auto stT = CaptureState();
				t.Check(stT.graph3P.mode == 1, "bound 2H auto-grip torch should enter 1H");
				t.Check(stT.boundEffectCount == 1, "bound 2H should not dispel on auto-grip torch");
				UnequipItem(kTorch, kLeftHandSlot);
				SleepMs(600);
				t.CheckCanSwing("bound 2H after auto-revert from torch", false);
				t.CheckCanBlock("bound 2H block after auto-revert from torch");

				EquipSpellAndWait(kFlamesSpell, kLeftHandSlot);
				auto stS = CaptureState();
				t.Check(stS.graph3P.mode == 1, "bound 2H auto-grip spell should enter 1H");
				t.Check(stS.boundEffectCount == 1, "bound 2H should not dispel on auto-grip spell");
				UnequipSpell(kFlamesSpell, kLeftHandSlot);
				SleepMs(600);
				t.CheckCanSwing("bound 2H after auto-revert from spell", false);
				t.CheckCanBlock("bound 2H block after auto-revert from spell");

				// Bound 2H back-sheathe with sheathOnHip=false -> must play 2H sheathe and dispel cleanly
				ToggleGrip();
				SleepMs(500);
				const auto markBoundSheathe = EventMark();
				DrawWeapon(false);
				WaitForEvent("WeaponSheathe", 2500, markBoundSheathe);
				SleepMs(600);
				auto bEvs = GetEventsSnapshot();
				std::int32_t bSheatheRt = -1;
				for (std::size_t i = markBoundSheathe; i < bEvs.size(); ++i) {
					if (bEvs[i].tag == "BeginWeaponSheathe") {
						bSheatheRt = bEvs[i].rt;
						break;
					}
				}
				t.Check(bSheatheRt == 5 || bSheatheRt == 6,
					"bound 2H back-sheathe (sheathOnHip=false) expected 2H sheathe (rt=5/6), got rt=" + std::to_string(bSheatheRt));
				auto stBoundSh = CaptureState();
				t.Check(stBoundSh.boundEffectCount == 0, "bound 2H must dispel on back-sheathe in 1H mode");
			} });

			suite.push_back({ "13_remembered_grip_weapon_swap", [](TestContext& t) {
				SetSettings(true, false, true);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SleepMs(250);
				DrawAndWait(true);
				ToggleGrip();
				SleepMs(500);

				// Swap to bow then back to warhammer while in combat stance
				EquipItemAndWait(kHuntingBow, kBothHandsSlot);
				const auto mark = EventMark();
				EquipItemAndWait(kIronWarhammer, kBothHandsSlot);

				auto st = CaptureState();
				t.Check(st.graph3P.mode == 1, "remembered 1H grip should restore after swapping back from bow");
				t.Check(st.bones3P.weaponHand > 0, "weapon must be in 3P hand after swap back");
				t.CheckCanSwing("remembered 1H swing after swap back", false);
				(void)mark;
			} });

			suite.push_back({ "14_dual_wield_regression", [](TestContext& t) {
				SetSettings(true, true, true);
				EquipItem(kIronSword, kRightHandSlot);
				SleepMs(250);
				EquipItem(kIronDagger, kLeftHandSlot);
				SleepMs(300);
				DrawAndWait(true);
				auto st = CaptureState();
				t.Check(st.rightForm == kIronSword, "dual-wield right sword should stay equipped");
				t.Check(st.leftForm == kIronDagger, "dual-wield left dagger should stay equipped");
				t.Check(st.graph3P.mode == 0, "native 1H dual-wield should not activate GripSwitch mode");
				t.CheckCanSwing("native 1H dual-wield right swing", false);
			} });

			suite.push_back({ "15_movement_walk_run_erratic", [](TestContext& t) {
				SetSettings(true, true, false);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SleepMs(250);
				DrawAndWait(true);

				// 2H walking, running, erratic swings
				t.CheckCanSwing("2H walking swing", MoveMode::kWalking);
				t.CheckCanSwing("2H running swing", MoveMode::kRunning);
				t.CheckCanSwing("2H erratic strafe/back-forth swing", MoveMode::kErratic);

				// Toggle 2H -> 1H while walking
				SetMoveVec(0.0f, 1.0f, false);
				SleepMs(150);
				ToggleGrip();
				SleepMs(450);
				auto stWalk1H = CaptureState();
				SetMoveVec(0.0f, 0.0f, true);
				t.Check(stWalk1H.graph3P.mode == 1, "toggle 2H->1H while walking should enter 1H");
				t.CheckNoH2H(stWalk1H, "1H while walking");
				t.CheckCanSwing("1H walking swing", MoveMode::kWalking);
				t.CheckCanSwing("1H running swing", MoveMode::kRunning);
				t.CheckCanSwing("1H erratic strafe/back-forth swing", MoveMode::kErratic);

				// Walking & running back-sheathe / unsheathe
				t.CheckSheatheAndUnsheathe("1H back walking draw", true, false, MoveMode::kWalking);
				t.CheckSheatheAndUnsheathe("1H back running draw", true, false, MoveMode::kRunning);

				// Auto-grip left-hand equip while running + erratic swing
				ToggleGrip();
				SleepMs(450);
				SetMoveVec(0.0f, 1.0f, true);
				SleepMs(120);
				EquipItemAndWait(kTorch, kLeftHandSlot);
				auto stRunTorch = CaptureState();
				SetMoveVec(0.0f, 0.0f, true);
				t.Check(stRunTorch.graph3P.mode == 1, "auto-grip torch while running should enter 1H");
				t.CheckNoH2H(stRunTorch, "auto-grip torch while running");
				t.CheckCanSwing("auto-grip torch walking swing", MoveMode::kWalking);
				t.CheckCanSwing("auto-grip torch erratic swing", MoveMode::kErratic);

				UnequipItem(kTorch, kLeftHandSlot);
				SleepMs(600);
				auto stRev = CaptureState();
				t.Check(stRev.graph3P.mode == 0, "auto-revert from torch should return to 2H");
				t.CheckCanSwing("reverted 2H erratic swing", MoveMode::kErratic);
			} });

			return suite;
		}

		void WriteResultsJson(const std::vector<TestResult>& a_results, bool a_complete)
		{
			std::ofstream out(g_cfg.resultsPath, std::ios::trunc);
			if (!out.is_open()) {
				SKSE::log::error("failed to write results to {}", g_cfg.resultsPath);
				return;
			}
			int passed = 0;
			int failed = 0;
			for (const auto& r : a_results) {
				if (r.passed) ++passed; else ++failed;
			}
			out << "{\n";
			out << "  \"complete\": " << (a_complete ? "true" : "false") << ",\n";
			out << "  \"save\": \"" << JsonEscape(g_cfg.saveName) << "\",\n";
			out << "  \"passed\": " << passed << ",\n";
			out << "  \"failed\": " << failed << ",\n";
			out << "  \"tests\": [\n";
			for (std::size_t i = 0; i < a_results.size(); ++i) {
				const auto& r = a_results[i];
				out << "    {\n";
				out << "      \"name\": \"" << JsonEscape(r.name) << "\",\n";
				out << "      \"passed\": " << (r.passed ? "true" : "false") << ",\n";
				out << "      \"duration_ms\": " << r.durationMs << ",\n";
				out << "      \"failures\": [\n";
				for (std::size_t j = 0; j < r.failures.size(); ++j) {
					const auto& f = r.failures[j];
					const auto& s = f.snapshot;
					out << "        {\n";
					out << "          \"message\": \"" << JsonEscape(f.message) << "\",\n";
					out << "          \"state\": {\n";
					out << "            \"ws\": " << s.weaponState << ", \"1p\": " << (s.isFirstPerson ? "true" : "false")
					    << ", \"right\": \"" << JsonEscape(s.rightName) << "\", \"left\": \"" << JsonEscape(s.leftName)
					    << "\", \"bound_fx\": " << s.boundEffectCount
					    << ", \"rt3\": " << s.graph3P.rt << ", \"re3\": " << s.graph3P.re << ", \"lt3\": " << s.graph3P.lt
					    << ", \"mode3\": " << s.graph3P.mode << ", \"iState3\": " << s.graph3P.iState
					    << ", \"rt1\": " << s.graph1P.rt << ", \"re1\": " << s.graph1P.re << ", \"lt1\": " << s.graph1P.lt
					    << ", \"mode1\": " << s.graph1P.mode
					    << ", \"bones3\": {\"hand\":" << s.bones3P.weaponHand << ",\"back\":" << s.bones3P.weaponBack
					    << ",\"mace\":" << s.bones3P.weaponMace << ",\"axe\":" << s.bones3P.weaponAxe
					    << ",\"sword\":" << s.bones3P.weaponSword << ",\"shield\":" << s.bones3P.shield
					    << ",\"torch\":" << s.bones3P.torch << "},\n";
					out << "            \"clips3\": [";
					for (std::size_t c = 0; c < s.graph3P.clips.size(); ++c) {
						out << (c ? ", " : "") << "\"" << JsonEscape(s.graph3P.clips[c]) << "\"";
					}
					out << "],\n";
					out << "            \"clips1\": [";
					for (std::size_t c = 0; c < s.graph1P.clips.size(); ++c) {
						out << (c ? ", " : "") << "\"" << JsonEscape(s.graph1P.clips[c]) << "\"";
					}
					out << "]\n";
					out << "          },\n";
					out << "          \"events\": [";
					for (std::size_t e = 0; e < f.recentEvents.size(); ++e) {
						const auto& ev = f.recentEvents[e];
						out << (e ? ", " : "") << "\"" << ev.ms << "ms:" << JsonEscape(ev.tag)
						    << "(rt=" << ev.rt << ",re=" << ev.re << ",lt=" << ev.lt << ",m=" << ev.mode << ")\"";
					}
					out << "]\n";
					out << "        }" << (j + 1 < r.failures.size() ? "," : "") << "\n";
				}
				out << "      ]\n";
				out << "    }" << (i + 1 < a_results.size() ? "," : "") << "\n";
			}
			out << "  ]\n";
			out << "}\n";
			out.flush();
			SKSE::log::info("GripSwitchTests complete: {} passed, {} failed -> {}", passed, failed, g_cfg.resultsPath);
		}

		void RunAllTestsWorker()
		{
			g_runStartMs = NowMs();
			SleepMs(1800);  // allow post-load tasks & animations to settle

			RunOnGameThread([] {
				if (auto* player = RE::PlayerCharacter::GetSingleton()) {
					player->AddAnimationGraphEventSink(TestAnimSink::GetSingleton());
				}
			});

			EnsureInventory();
			auto suite = BuildTestSuite();
			std::vector<TestResult> results;

			for (auto& tc : suite) {
				if (!g_cfg.filter.empty() && ToLower(tc.name).find(ToLower(g_cfg.filter)) == std::string::npos) {
					continue;
				}
				SKSE::log::info("[TEST START] {}", tc.name);
				ResetPlayerClean();
				TestContext ctx;
				ctx.result.name = tc.name;
				const auto t0 = NowMs();
				try {
					tc.fn(ctx);
				} catch (const std::exception& e) {
					ctx.Check(false, std::string("exception: ") + e.what());
				}
				ctx.result.durationMs = NowMs() - t0;
				SKSE::log::info("[TEST {}] {} ({} ms)", ctx.result.passed ? "PASS" : "FAIL", tc.name, ctx.result.durationMs);
				results.push_back(std::move(ctx.result));
				WriteResultsJson(results, false);
			}

			ResetPlayerClean();
			WriteResultsJson(results, true);

			if (g_cfg.exitAfter) {
				SleepMs(300);
				RunOnGameThread([] {
					if (auto* main = RE::Main::GetSingleton()) {
						main->GetRuntimeData().quitGame = true;
					}
				});
			}
		}

		class MainMenuSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
		{
		public:
			static MainMenuSink* GetSingleton()
			{
				static MainMenuSink s;
				return &s;
			}

			RE::BSEventNotifyControl ProcessEvent(
				const RE::MenuOpenCloseEvent* a_event,
				RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
			{
				if (!a_event || !a_event->opening || a_event->menuName != RE::MainMenu::MENU_NAME) {
					return RE::BSEventNotifyControl::kContinue;
				}
				if (!g_cfg.enabled || g_cfg.saveName.empty() || g_saveLoadRequested.exchange(true)) {
					return RE::BSEventNotifyControl::kContinue;
				}
				SKSE::log::info("MainMenu opened; auto-loading save '{}'", g_cfg.saveName);
				std::thread([] {
					SleepMs(800);
					RunOnGameThread([] {
						if (auto* slm = RE::BGSSaveLoadManager::GetSingleton()) {
							slm->Load(g_cfg.saveName.c_str());
						}
					});
				}).detach();
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		void MessageHandler(SKSE::MessagingInterface::Message* a_msg)
		{
			if (!a_msg || !g_cfg.enabled) {
				return;
			}
			if (a_msg->type == SKSE::MessagingInterface::kDataLoaded) {
				if (auto* ui = RE::UI::GetSingleton()) {
					ui->AddEventSink(MainMenuSink::GetSingleton());
				}
			} else if (a_msg->type == SKSE::MessagingInterface::kPostLoadGame) {
				if (!g_testsStarted.exchange(true)) {
					std::thread(RunAllTestsWorker).detach();
				}
			}
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	if (!GripSwitchTests::LoadConfig()) {
		SKSE::log::info("GripSwitchTests dormant (no {})", GripSwitchTests::kConfigPath);
		return true;
	}
	SKSE::log::info("GripSwitchTests armed: save='{}' filter='{}' results='{}'",
		GripSwitchTests::g_cfg.saveName,
		GripSwitchTests::g_cfg.filter,
		GripSwitchTests::g_cfg.resultsPath);
	if (auto* msg = SKSE::GetMessagingInterface()) {
		msg->RegisterListener(GripSwitchTests::MessageHandler);
	}
	return true;
}
