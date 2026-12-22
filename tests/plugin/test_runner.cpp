#include "PCH.h"
#include "test_ipc.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <fstream>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <source_location>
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
		constexpr RE::FormID kHealingSpell = 0x00012FCC;   // Healing
		constexpr RE::FormID kBoundBattleaxeSpell = 0x000211EC;
		constexpr RE::FormID kBoundSwordSpell = 0x000211EB;
		constexpr RE::FormID kBoundBattleaxe = 0x00058F5E;

		struct RunConfig
		{
			bool                     enabled{ false };
			std::string              saveName;
			std::string              filter;
			std::string              tier{ "full" };
			std::vector<std::string> tests;  // exact run names (--rerun-failed); overrides filter and tier
			bool                     failFast{ false };
			std::string              resultsPath{ "Data/SKSE/Plugins/GripSwitchTests.results.json" };
			bool                     exitAfter{ true };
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

		std::vector<std::string> SplitCsv(std::string_view a_text)
		{
			std::vector<std::string> out;
			std::size_t pos = 0;
			while (pos <= a_text.size()) {
				const auto comma = a_text.find(',', pos);
				const auto tok = a_text.substr(pos, comma == std::string_view::npos ? std::string_view::npos : comma - pos);
				if (!tok.empty()) {
					out.emplace_back(tok);
				}
				if (comma == std::string_view::npos) {
					break;
				}
				pos = comma + 1;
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
				} else if (key == "tier") {
					g_cfg.tier = val;
				} else if (key == "tests") {
					g_cfg.tests = SplitCsv(val);
				} else if (key == "fail_fast") {
					g_cfg.failFast = (val == "1" || val == "true");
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

		// Where the suite spends its waiting time, by source line (written to results.json).
		struct WaitSite
		{
			std::uint64_t ms{ 0 };
			std::uint32_t calls{ 0 };
			std::uint32_t capped{ 0 };  // SettleMs calls that ran to their cap
		};
		std::mutex                        g_waitMutex;
		std::map<std::uint32_t, WaitSite> g_waitSites;
		std::atomic<std::uint64_t>        g_testWaitMs{ 0 };

		void RecordWait(const std::source_location& a_loc, std::uint64_t a_ms, bool a_capped)
		{
			g_testWaitMs.fetch_add(a_ms, std::memory_order_relaxed);
			std::lock_guard lock(g_waitMutex);
			auto& site = g_waitSites[a_loc.line()];
			site.ms += a_ms;
			++site.calls;
			if (a_capped) {
				++site.capped;
			}
		}

		void SleepMs(std::uint32_t a_ms, std::source_location a_loc = std::source_location::current())
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(a_ms));
			RecordWait(a_loc, a_ms, false);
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

		bool WaitForEvent(std::string_view a_tag, std::uint32_t a_timeoutMs, std::size_t a_fromIndex = 0,
			std::source_location a_loc = std::source_location::current())
		{
			const auto t0 = NowMs();
			const auto deadline = t0 + a_timeoutMs;
			bool       found = false;
			while (!found && NowMs() < deadline) {
				{
					std::lock_guard lock(g_eventMutex);
					for (std::size_t i = a_fromIndex; i < g_events.size(); ++i) {
						if (g_events[i].tag == a_tag) {
							found = true;
							break;
						}
					}
				}
				if (!found) {
					std::this_thread::sleep_for(std::chrono::milliseconds(20));
				}
			}
			RecordWait(a_loc, NowMs() - t0, !found);
			return found;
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
			int weaponBackLeft{ 0 };
			int weaponBackAxeMaceLeft{ 0 };
			int weaponSwordLeft{ 0 };
			int weaponAxeLeft{ 0 };
			int weaponMaceLeft{ 0 };
		};

		struct StateSnapshot
		{
			int                        weaponState{ 0 };
			std::uint32_t              rightForm{ 0 };
			std::uint32_t              leftForm{ 0 };
			std::uint32_t              rightEntryForm{ 0 };
			std::uint32_t              leftEntryForm{ 0 };
			std::string                rightName;
			std::string                leftName;
			bool                       rightIsWeapon{ false };
			bool                       rightIsBound{ false };
			bool                       rightIsBow{ false };
			bool                       leftIsWeapon{ false };
			bool                       leftIsShield{ false };
			bool                       leftIsTorch{ false };
			bool                       isFirstPerson{ false };
			int                        boundEffectCount{ 0 };
			int                        boundInventoryCount{ 0 };
			float                      weaponSpeedMult{ 0.0f };
			float                      leftWeaponSpeedMult{ 0.0f };
			float                      speed{ 0.0f };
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
			b.weaponBackLeft = CountNodeChildren(a_root, "WeaponBackLeft");
			b.weaponBackAxeMaceLeft = CountNodeChildren(a_root, "WeaponBackAxeMaceLeft");
			b.weaponSwordLeft = CountNodeChildren(a_root, "WeaponSwordLeft");
			b.weaponAxeLeft = CountNodeChildren(a_root, "WeaponAxeLeft");
			b.weaponMaceLeft = CountNodeChildren(a_root, "WeaponMaceLeft");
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

		std::mutex  g_extraInvMutex;
		std::string g_extraInvError;

		void RecordExtraInvError(const std::string& a_err)
		{
			std::scoped_lock lk(g_extraInvMutex);
			if (g_extraInvError.empty()) {
				g_extraInvError = a_err;
				SKSE::log::error("[EXTRA-UAF] {}", a_err);
			}
		}

		void ValidateHandExtraLists(RE::PlayerCharacter* a_player)
		{
			if (!a_player) return;
			auto* inv = a_player->GetInventoryChanges();
			auto* re = a_player->GetEquippedEntryData(false);
			auto* le = a_player->GetEquippedEntryData(true);
			auto checkEntry = [&](const char* a_hand, RE::InventoryEntryData* a_entry) {
				if (!a_entry || !a_entry->object || !a_entry->extraLists) return;
				// Skip bound weapons (temporary forms created outside standard entryList extras)
				if (auto* w = a_entry->object->As<RE::TESObjectWEAP>(); w && w->IsBound()) return;
				std::vector<RE::ExtraDataList*> liveExtras;
				if (inv && inv->entryList) {
					for (auto* ie : *inv->entryList) {
						if (!ie || ie->object != a_entry->object || !ie->extraLists) continue;
						for (auto* xl : *ie->extraLists) {
							if (xl) liveExtras.push_back(xl);
						}
					}
				}
				for (auto* xl : *a_entry->extraLists) {
					if (!xl) continue;
					if (std::find(liveExtras.begin(), liveExtras.end(), xl) == liveExtras.end()) {
						RecordExtraInvError(std::string("dangling ") + a_hand + " ExtraDataList* on '" +
							(a_entry->object->GetName() ? a_entry->object->GetName() : "?") + "' (not in InventoryChanges)");
					}
				}
			};
			checkEntry("rightHand", re);
			checkEntry("leftHand", le);
			if (re && le && re->object && re->object == le->object && re->extraLists && le->extraLists) {
				for (auto* rx : *re->extraLists) {
					if (!rx) continue;
					for (auto* lx : *le->extraLists) {
						if (lx && lx == rx) {
							RecordExtraInvError(std::string("rightHand and leftHand share identical ExtraDataList* on '") +
								(re->object->GetName() ? re->object->GetName() : "?") + "'");
						}
					}
				}
			}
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
				s.modState = QueryModStateOnGameThread();
				auto* r = player->GetEquippedObject(false);
				if (r) {
					s.rightForm = r->GetFormID();
					s.rightName = r->GetName() ? r->GetName() : "";
					if (auto* rw = r->As<RE::TESObjectWEAP>()) {
						s.rightIsWeapon = true;
						s.rightIsBound = rw->IsBound();
						s.rightIsBow = rw->IsBow() || rw->IsCrossbow();
					}
				}
				if (auto* l = player->GetEquippedObject(true)) {
					s.leftForm = l->GetFormID();
					s.leftName = l->GetName() ? l->GetName() : "";
					if (l != r || (s.modState.leftTracked != 0 && l->GetFormID() == s.modState.leftTracked)) {
						s.leftIsWeapon = l->As<RE::TESObjectWEAP>() != nullptr;
						s.leftIsShield = l->As<RE::TESObjectARMO>() != nullptr;
						s.leftIsTorch = l->As<RE::TESObjectLIGH>() != nullptr;
					}
				}
				ValidateHandExtraLists(player);
				if (auto* re = player->GetEquippedEntryData(false); re && re->object) {
					s.rightEntryForm = re->object->GetFormID();
				}
				if (auto* le = player->GetEquippedEntryData(true); le && le->object) {
					s.leftEntryForm = le->object->GetFormID();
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
				for (auto& [obj, data] : player->GetInventory()) {
					if (obj && data.first > 0) {
						if (auto* w = obj->As<RE::TESObjectWEAP>(); w && w->IsBound()) {
							s.boundInventoryCount += data.first;
						}
					}
				}
				s.weaponSpeedMult = player->AsActorValueOwner()->GetActorValue(RE::ActorValue::kWeaponSpeedMult);
				s.leftWeaponSpeedMult = player->AsActorValueOwner()->GetActorValue(RE::ActorValue::kLeftWeaponSpeedMultiply);
				player->GetGraphVariableFloat("Speed", s.speed);
				// modState already captured above before leftIsWeapon check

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

		// Everything that must hold still for the player to count as settled. Empty while the mod has
		// delayed work pending or a timing window open, the weapon is mid-draw/sheathe, or an equip
		// clip is still playing in the active camera's graph.
		std::string SettleKey(const StateSnapshot& a_s)
		{
			if (a_s.modState.pendingTasks != 0 || a_s.modState.timingWindowOpen) {
				return {};
			}
			if (a_s.weaponState != static_cast<int>(RE::WEAPON_STATE::kSheathed) &&
				a_s.weaponState != static_cast<int>(RE::WEAPON_STATE::kDrawn)) {
				return {};
			}
			const auto& active = a_s.isFirstPerson ? a_s.graph1P : a_s.graph3P;
			for (const auto& clip : active.clips) {
				if (ToLower(clip).find("equip") != std::string::npos) {
					return {};
				}
			}
			std::ostringstream k;
			k << a_s.weaponState << '|' << a_s.isFirstPerson << '|' << a_s.rightForm << '|' << a_s.leftForm << '|'
			  << a_s.boundEffectCount << '|' << a_s.boundInventoryCount << '|' << a_s.modState.armed << '|'
			  << a_s.modState.tracked << '|' << a_s.modState.leftTracked << '|' << a_s.modState.autoSwitched;
			for (const auto* g : { &a_s.graph3P, &a_s.graph1P }) {
				auto clips = g->clips;
				std::ranges::sort(clips);
				k << '|' << g->rt << ',' << g->re << ',' << g->lt << ',' << g->mode << ',' << g->iState;
				for (const auto& c : clips) {
					k << ',' << c;
				}
			}
			for (const auto* b : { &a_s.bones3P, &a_s.bones1P }) {
				k << '|' << b->weaponHand << b->weaponBack << b->weaponMace << b->weaponAxe << b->weaponSword
				  << b->shield << b->torch;
			}
			return k.str();
		}

		// Replaces a fixed settle sleep: returns once the mod is idle and the player state has held
		// still, or after a_capMs (the old sleep). A third of the cap (at most 300 ms) always elapses,
		// so an action that takes a few frames to start is not mistaken for a settled state.
		void SettleMs(std::uint32_t a_capMs, std::source_location a_loc = std::source_location::current())
		{
			constexpr std::uint64_t kStableMs = 120;
			const std::uint64_t     minMs = (std::min)(a_capMs / 3u, 300u);
			const auto              t0 = NowMs();
			if (a_capMs <= minMs + kStableMs) {
				std::this_thread::sleep_for(std::chrono::milliseconds(a_capMs));
				RecordWait(a_loc, a_capMs, false);
				return;
			}
			const auto    deadline = t0 + a_capMs;
			std::string   lastKey;
			std::uint64_t stableSince = 0;
			bool          settled = false;
			while (NowMs() < deadline) {
				auto       key = SettleKey(CaptureState());
				const auto now = NowMs();
				if (key.empty() || key != lastKey) {
					stableSince = key.empty() ? 0 : now;
					lastKey = std::move(key);
				} else if (now - t0 >= minMs && now - stableSince >= kStableMs) {
					settled = true;
					break;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(15));
			}
			RecordWait(a_loc, NowMs() - t0, !settled);
		}

		// --- Engine action drivers ---

		void SetSettings(bool a_remember, bool a_autoGrip, bool a_sheathOnHip, bool a_allowLeftHand2H = true, bool a_iedIntegration = true)
		{
			RunOnGameThread([=] {
				GripSwitchIPC::TestSettings s{ a_remember, a_autoGrip, a_sheathOnHip, a_allowLeftHand2H, a_iedIntegration };
				if (auto* msg = SKSE::GetMessagingInterface()) {
					msg->Dispatch(GripSwitchIPC::kSetSettings, &s, sizeof(s), GripSwitchIPC::kPluginName);
				}
			});
		}

		void ToggleSheathOnHipLive(bool a_toHip)
		{
			RunOnGameThread([a_toHip] {
				bool v = a_toHip;
				if (auto* msg = SKSE::GetMessagingInterface()) {
					msg->Dispatch(GripSwitchIPC::kToggleSheathOnHip, &v, sizeof(v), GripSwitchIPC::kPluginName);
				}
			});
		}

		void SetItemFavorite(RE::FormID a_formId, bool a_favorite)
		{
			RunOnGameThread([a_formId, a_favorite] {
				auto* player = RE::PlayerCharacter::GetSingleton();
				auto* inv = player ? player->GetInventoryChanges() : nullptr;
				auto* form = RE::TESForm::LookupByID<RE::TESBoundObject>(a_formId);
				if (!inv || !inv->entryList || !form) return;
				for (auto* entry : *inv->entryList) {
					if (!entry || entry->object != form) continue;
					RE::ExtraDataList* xList = (entry->extraLists && !entry->extraLists->empty())
						? entry->extraLists->front()
						: nullptr;
					if (a_favorite) {
						if (!xList) {
							xList = new RE::ExtraDataList();
							entry->AddExtraList(xList);
						}
						inv->SetFavorite(entry, xList);
					} else if (xList) {
						inv->RemoveFavorite(entry, xList);
					}
					break;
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
				const RE::FormID spells[] = { kFlamesSpell, kHealingSpell, kBoundBattleaxeSpell, kBoundSwordSpell };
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

		// Equips apply at once; what takes time is the equip animation (when drawn) and the mod's
		// follow-up tasks, which SettleMs waits out. 3100 ms is the old draw/attackStop event-wait worst case.
		void EquipItemAndWait(RE::FormID a_formId, RE::FormID a_slotId, std::source_location a_loc = std::source_location::current())
		{
			EquipItem(a_formId, a_slotId);
			SettleMs(3100, a_loc);
		}

		void UnequipItemAndWait(RE::FormID a_formId, RE::FormID a_slotId = 0, std::source_location a_loc = std::source_location::current())
		{
			UnequipItem(a_formId, a_slotId);
			SettleMs(3100, a_loc);
		}

		void EquipSpellAndWait(RE::FormID a_spellId, RE::FormID a_slotId, std::source_location a_loc = std::source_location::current())
		{
			EquipSpell(a_spellId, a_slotId);
			SettleMs(3100, a_loc);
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

		RE::WEAPON_STATE GetWeaponState()
		{
			RE::WEAPON_STATE ws = RE::WEAPON_STATE::kSheathed;
			RunOnGameThread([&] {
				if (auto* p = RE::PlayerCharacter::GetSingleton()) {
					ws = p->AsActorState()->GetWeaponState();
				}
			});
			return ws;
		}

		void DrawAndWait(bool a_draw)
		{
			const auto cur = GetWeaponState();
			if (!a_draw && cur == RE::WEAPON_STATE::kSheathed) {
				return;
			}
			if (a_draw && cur == RE::WEAPON_STATE::kDrawn) {
				return;
			}
			const auto mark = EventMark();
			DrawWeapon(a_draw);
			if (a_draw) {
				if (WaitForEvent("weaponDraw", 2500, mark)) {
					const auto postDraw = EventMark();
					WaitForEvent("attackStop", 2000, postDraw);
				}
				SleepMs(200);
			} else {
				const auto deadline = NowMs() + 3000;
				while (NowMs() < deadline && GetWeaponState() != RE::WEAPON_STATE::kSheathed) {
					SleepMs(30);
				}
				SleepMs(150);
			}
		}
		void SetCamera(bool a_firstPerson)
		{
			RunOnGameThread([=] {
				if (auto* cam = RE::PlayerCamera::GetSingleton()) {
					if (a_firstPerson) {
						cam->ForceFirstPerson();
						if (!cam->IsInFirstPerson()) {
							cam->PushCameraState(RE::CameraState::kFirstPerson);
						}
					} else {
						cam->ForceThirdPerson();
						if (cam->IsInFirstPerson()) {
							cam->PushCameraState(RE::CameraState::kThirdPerson);
						}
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

		std::atomic<bool>  g_moveActive{ false };
		std::atomic<float> g_moveX{ 0.0f };
		std::atomic<float> g_moveY{ 0.0f };
		std::atomic<bool>  g_moveRunning{ true };

		using PlayerControlsProcessEventFn = RE::BSEventNotifyControl (*)(
			RE::BSTEventSink<RE::InputEvent*>*, RE::InputEvent* const*, RE::BSTEventSource<RE::InputEvent*>*);
		PlayerControlsProcessEventFn g_origPCProcessEvent{};

		RE::BSEventNotifyControl OnPlayerControlsProcessEvent(
			RE::BSTEventSink<RE::InputEvent*>* a_this,
			RE::InputEvent* const* a_event,
			RE::BSTEventSource<RE::InputEvent*>* a_source)
		{
			const auto res = g_origPCProcessEvent(a_this, a_event, a_source);
			if (g_moveActive.load(std::memory_order_acquire)) {
				if (auto* pc = RE::PlayerControls::GetSingleton()) {
					pc->data.autoMove = false;
					pc->data.running = g_moveRunning.load(std::memory_order_relaxed);
					pc->data.moveInputVec.x = g_moveX.load(std::memory_order_relaxed);
					pc->data.moveInputVec.y = g_moveY.load(std::memory_order_relaxed);
				}
			}
			return res;
		}

		void InstallMoveHook()
		{
			REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_PlayerControls[0] };
			g_origPCProcessEvent = reinterpret_cast<PlayerControlsProcessEventFn>(
				vtbl.write_vfunc(0x01, reinterpret_cast<std::uintptr_t>(OnPlayerControlsProcessEvent)));
		}

		void SetMoveVec(float a_x, float a_y, bool a_running = true)
		{
			const bool active = (a_x != 0.0f || a_y != 0.0f);
			g_moveX.store(a_x, std::memory_order_relaxed);
			g_moveY.store(a_y, std::memory_order_relaxed);
			g_moveRunning.store(a_running, std::memory_order_relaxed);
			g_moveActive.store(active, std::memory_order_release);
			RunOnGameThread([=] {
				if (auto* pc = RE::PlayerControls::GetSingleton()) {
					pc->data.autoMove = false;
					pc->data.running = a_running;
					pc->data.moveInputVec.x = a_x;
					pc->data.moveInputVec.y = a_y;
				}
			});
		}

		RE::NiPoint3      g_arenaOrigin{};
		bool              g_hasArenaOrigin{ false };
		std::atomic<bool> g_locomotionMode{ false };
		std::atomic<bool> g_firstPersonMode{ false };

		void StopOrResumeLocomotion()
		{
			if (g_locomotionMode.load(std::memory_order_acquire)) {
				SetMoveVec(0.0f, 1.0f, true);
			} else {
				SetMoveVec(0.0f, 0.0f, true);
			}
		}

		void TeleportToTestArena()
		{
			RunOnGameThread([] {
				if (auto* pl = RE::ProcessLists::GetSingleton()) {
					pl->runDetection = false;
				}
				if (auto* player = RE::PlayerCharacter::GetSingleton()) {
					player->SetGodMode(true);
					if (auto* pl = RE::ProcessLists::GetSingleton()) {
						pl->StopCombatAndAlarmOnActor(player, true);
					}
					g_arenaOrigin = player->GetPosition();
					g_hasArenaOrigin = true;
					SKSE::log::info("Arena origin set at save position ({:.1f}, {:.1f}, {:.1f}), TGM=on",
						g_arenaOrigin.x, g_arenaOrigin.y, g_arenaOrigin.z);
				}
			});
		}

		void ResetPlayerClean()
		{
			SetMoveVec(0.0f, 0.0f, true);
			SetSettings(false, false, true);
			ClearRemembered();
			DrawAndWait(false);
			RunOnGameThread([] {
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (!player) return;
				player->SetGodMode(true);
				if (auto* pl = RE::ProcessLists::GetSingleton()) {
					pl->runDetection = false;
					pl->StopCombatAndAlarmOnActor(player, true);
				}
				if (g_hasArenaOrigin) {
					player->SetPosition(g_arenaOrigin, true);
					player->SetAngle({ 0.0f, 0.0f, 0.0f });
				}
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
			SettleMs(350);
			if (CaptureState().weaponState != 0) {
				DrawAndWait(false);
			}
			SetCamera(g_firstPersonMode.load(std::memory_order_acquire));
			SleepMs(100);
			ClearEvents();
			if (g_locomotionMode.load(std::memory_order_acquire)) {
				SetMoveVec(0.0f, 1.0f, true);
				SleepMs(150);
			}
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
			std::uint64_t            waitMs{ 0 };  // time spent in SleepMs/SettleMs during the test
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
			void CheckRenderedModels(const StateSnapshot& a_st, const std::string& a_when)
			{
				if (a_st.weaponState == 3) {
					if (a_st.rightIsWeapon && !a_st.rightIsBow) {
						Check(a_st.bones3P.weaponHand > 0,
							a_when + ": 3P right-hand weapon model missing from Weapon bone (weaponHand=0)");
						Check(a_st.bones1P.weaponHand > 0,
							a_when + ": 1P right-hand weapon model missing from Weapon bone (weaponHand=0)");
					} else if (!a_st.rightIsWeapon) {
						Check(a_st.bones3P.weaponHand == 0,
							a_when + ": unexpected 3P weapon geometry still in Weapon bone when right hand has no weapon");
						Check(a_st.bones1P.weaponHand == 0,
							a_when + ": unexpected 1P weapon geometry still in Weapon bone when right hand has no weapon");
					}
					if (a_st.leftIsShield) {
						Check(a_st.bones3P.shield > 0, a_when + ": 3P shield model missing from SHIELD bone");
					} else if (a_st.leftIsTorch) {
						Check(a_st.bones3P.torch > 0 || a_st.bones3P.shield > 0,
							a_when + ": 3P torch model missing from Torch/SHIELD bone");
					} else if (a_st.leftIsWeapon) {
						Check(a_st.bones3P.shield > 0, a_when + ": 3P left-hand weapon model missing from SHIELD bone");
						Check(a_st.bones1P.shield > 0, a_when + ": 1P left-hand weapon model missing from SHIELD bone");
					}
				} else if (a_st.weaponState == 0) {
					Check(a_st.bones3P.weaponHand == 0,
						a_when + ": 3P weapon still stuck in Weapon hand bone while sheathed");
					Check(a_st.bones1P.weaponHand == 0,
						a_when + ": 1P weapon still stuck in Weapon hand bone while sheathed");
					if (a_st.rightIsWeapon && !a_st.rightIsBound && !a_st.rightIsBow) {
						const bool sheathedVisible =
							a_st.bones3P.weaponBack > 0 || a_st.bones3P.weaponMace > 0 ||
							a_st.bones3P.weaponAxe > 0 || a_st.bones3P.weaponSword > 0;
						Check(sheathedVisible,
							a_when + ": sheathed weapon model missing from both back and hip bones");
					}
				}
			}


			void CheckCanSwing(const std::string& a_when, MoveMode a_move)
			{
				if (g_locomotionMode.load(std::memory_order_acquire) && a_move == MoveMode::kStanding) {
					a_move = MoveMode::kRunning;
				}
				static constexpr float kErraticDirs[4][2] = {
					{ -1.0f,  1.0f },  // strafe left + forward
					{  1.0f, -1.0f },  // strafe right + back
					{ -1.0f, -1.0f },  // strafe left + back
					{  1.0f,  1.0f }   // strafe right + forward
				};
				// Wait out any in-progress equip animation clip (e.g. 1HM_BoundSwordEquip / Shd_Equip_1HMOut) before swinging
				{
					const auto equipDeadline = NowMs() + 1200;
					while (NowMs() < equipDeadline) {
						auto stPre = CaptureState();
						if (!ClipsContainAny(stPre.graph3P.clips, { "equip" })) {
							break;
						}
						SleepMs(50);
					}
				}
				CheckRenderedModels(CaptureState(), a_when + " [pre-swing]");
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
					sawSwing = false;
					sawStop = false;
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
					StopOrResumeLocomotion();
					SleepMs(120);
				}
				Check(sawSwing, a_when + ": swing never reached weaponSwing/HitFrame");
				Check(sawStop, a_when + ": swing never reached attackStop");
				Check(preHitCount <= 2, a_when + ": swing re-initiated repeatedly (preHitFrame=" + std::to_string(preHitCount) + ")");
				CheckRenderedModels(CaptureState(), a_when + " [post-swing]");
			}

			void CheckCanSwing(const std::string& a_when, bool a_erraticMove)
			{
				CheckCanSwing(a_when, a_erraticMove ? MoveMode::kErratic : MoveMode::kStanding);
			}

			void CheckCanBlock(const std::string& a_when)
			{
				CheckRenderedModels(CaptureState(), a_when + " [pre-block]");
				const auto mark = EventMark();
				SendAnimEvent("blockStart");
				bool started = WaitForEvent("blockStartOut", 450, mark);
				if (!started) {
					SendAnimEvent("blockStart");
					started = WaitForEvent("blockStartOut", 1000, mark);
				}
				SleepMs(200);
				SendAnimEvent("blockStop");
				const bool stopped = WaitForEvent("blockStop", 1000, mark);
				Check(started, a_when + ": block never reached blockStartOut");
				Check(stopped, a_when + ": block never reached blockStop");
			}
			void CheckCanSwingLeft(const std::string& a_when)
			{
				CheckRenderedModels(CaptureState(), a_when + " [pre-left-swing]");
				const auto mark = EventMark();
				SendAnimEvent("attackStartLeftHand");
				bool sawSwing = false;
				bool sawStop = false;
				const auto deadline = NowMs() + 2500;
				while (NowMs() < deadline) {
					SleepMs(50);
					auto evs = GetEventsSnapshot();
					sawSwing = false;
					sawStop = false;
					for (std::size_t i = mark; i < evs.size(); ++i) {
						if (evs[i].tag == "weaponLeftSwing" || evs[i].tag == "HitFrame") {
							sawSwing = true;
						}
						if (sawSwing && evs[i].tag == "attackStop") {
							sawStop = true;
						}
					}
					if (sawSwing && sawStop) {
						break;
					}
				}
				Check(sawSwing, a_when + ": left swing never reached weaponLeftSwing/HitFrame");
				Check(sawStop, a_when + ": left swing never reached attackStop");
			}
			void CheckCanSwingLeftButton(const std::string& a_when)
			{
				for (int w = 0; w < 30; ++w) {
					bool idle = true;
					RunOnGameThread([&] {
						auto* p = RE::PlayerCharacter::GetSingleton();
						idle = !p || p->AsActorState()->GetAttackState() == RE::ATTACK_STATE_ENUM::kNone;
					});
					if (idle) break;
					SleepMs(50);
				}
				CheckRenderedModels(CaptureState(), a_when + " [pre-left-btn-swing]");
				const auto mark = EventMark();
				auto sendLeft = [](float a_val, float a_held) {
					RunOnGameThread([a_val, a_held] {
						auto* pc = RE::PlayerControls::GetSingleton();
						auto* abh = pc ? pc->attackBlockHandler : nullptr;
						auto* ue = RE::UserEvents::GetSingleton();
						if (!abh || !ue) return;
						if (auto* ev = RE::ButtonEvent::Create(
								RE::INPUT_DEVICE::kMouse, ue->leftAttack, 1, a_val, a_held)) {
							if (abh->CanProcess(ev)) {
								abh->UpdateHeldStateActive(ev);
								abh->ProcessButton(ev, &pc->data);
							}
							delete ev;
						}
					});
				};
				sendLeft(1.0f, 0.0f);
				SleepMs(30);
				sendLeft(1.0f, 0.03f);
				SleepMs(40);
				sendLeft(1.0f, 0.07f);
				SleepMs(40);
				sendLeft(1.0f, 0.11f);
				SleepMs(30);
				sendLeft(0.0f, 0.14f);

				bool sawSwing = false;
				bool sawStop = false;
				bool sawBlock = false;
				const auto deadline = NowMs() + 3000;
				while (NowMs() < deadline) {
					SleepMs(50);
					auto evs = GetEventsSnapshot();
					sawSwing = false;
					sawStop = false;
					sawBlock = false;
					for (std::size_t i = mark; i < evs.size(); ++i) {
						if (evs[i].tag == "weaponLeftSwing" || evs[i].tag == "HitFrame") {
							sawSwing = true;
						}
						if (evs[i].tag == "blockStartOut") {
							sawBlock = true;
						}
						if (sawSwing && evs[i].tag == "attackStop") {
							sawStop = true;
						}
					}
					if (sawSwing && sawStop) {
						break;
					}
				}
				Check(!sawBlock, a_when + ": RMB triggered blockStartOut instead of left-hand 2H swing");
				Check(sawSwing, a_when + ": RMB left-hand 2H swing never reached weaponLeftSwing/HitFrame");
				Check(sawStop, a_when + ": RMB left-hand 2H swing never reached attackStop");
				CheckRenderedModels(CaptureState(), a_when + " [post-left-btn-swing]");
			}

			void CheckCanDualAttackButton(const std::string& a_when)
			{
				for (int w = 0; w < 30; ++w) {
					bool idle = true;
					RunOnGameThread([&] {
						auto* p = RE::PlayerCharacter::GetSingleton();
						idle = !p || p->AsActorState()->GetAttackState() == RE::ATTACK_STATE_ENUM::kNone;
					});
					if (idle) break;
					SleepMs(50);
				}
				SleepMs(150);
				CheckRenderedModels(CaptureState(), a_when + " [pre-dual-attack]");
				const auto mark = EventMark();
				auto sendBoth = [](float a_val, float a_held) {
					RunOnGameThread([a_val, a_held] {
						auto* pc = RE::PlayerControls::GetSingleton();
						auto* abh = pc ? pc->attackBlockHandler : nullptr;
						auto* ue = RE::UserEvents::GetSingleton();
						if (!abh || !ue) return;
						if (auto* evR = RE::ButtonEvent::Create(
								RE::INPUT_DEVICE::kMouse, ue->rightAttack, 0, a_val, a_held)) {
							if (abh->CanProcess(evR)) {
								abh->UpdateHeldStateActive(evR);
								abh->ProcessButton(evR, &pc->data);
							}
							delete evR;
						}
						if (auto* evL = RE::ButtonEvent::Create(
								RE::INPUT_DEVICE::kMouse, ue->leftAttack, 1, a_val, a_held)) {
							if (abh->CanProcess(evL)) {
								abh->UpdateHeldStateActive(evL);
								abh->ProcessButton(evL, &pc->data);
							}
							delete evL;
						}
					});
				};
				sendBoth(1.0f, 0.0f);
				SleepMs(30);
				sendBoth(1.0f, 0.03f);
				SleepMs(40);
				sendBoth(1.0f, 0.07f);
				SleepMs(40);
				sendBoth(1.0f, 0.11f);
				SleepMs(30);
				sendBoth(0.0f, 0.14f);

				bool sawSwing = false;
				bool sawStop = false;
				const auto deadline = NowMs() + 3500;
				while (NowMs() < deadline) {
					SleepMs(50);
					auto evs = GetEventsSnapshot();
					sawSwing = false;
					sawStop = false;
					for (std::size_t i = mark; i < evs.size(); ++i) {
						if (evs[i].tag == "weaponSwing" || evs[i].tag == "weaponLeftSwing" || evs[i].tag == "HitFrame") {
							sawSwing = true;
						}
						if (sawSwing && evs[i].tag == "attackStop") {
							sawStop = true;
						}
					}
					if (sawSwing && sawStop) {
						break;
					}
				}
				Check(sawSwing, a_when + ": dual attack never reached weaponSwing/weaponLeftSwing/HitFrame");
				Check(sawStop, a_when + ": dual attack never reached attackStop");
				CheckRenderedModels(CaptureState(), a_when + " [post-dual-attack]");
			}

			void CheckCanCastSpell(const std::string& a_when, bool a_leftHand)
			{
				const auto mark = EventMark();
				const char* beginEvt = a_leftHand ? "BeginCastLeft" : "BeginCastRight";
				const char* fireEvt = a_leftHand ? "MLh_SpellFire_Event" : "MRh_SpellFire_Event";
				const char* prefix = a_leftHand ? "mlh_" : "mrh_";
				const auto source = a_leftHand
					? RE::MagicSystem::CastingSource::kLeftHand
					: RE::MagicSystem::CastingSource::kRightHand;

				const auto slot = a_leftHand
					? RE::Actor::SlotTypes::kLeftHand
					: RE::Actor::SlotTypes::kRightHand;
				bool hasSpell = false;
				RunOnGameThread([&] {
					auto* player = RE::PlayerCharacter::GetSingleton();
					if (!player) {
						return;
					}
					auto* sp = player->GetActorRuntimeData().selectedSpells[slot];
					auto* caster = player->GetMagicCaster(source);
					hasSpell = (sp != nullptr && caster != nullptr);
					if (hasSpell) {
						caster->SetCurrentSpell(sp);
						caster->RequestCastImpl();
					}
				});
				Check(hasSpell, a_when + ": no selectedSpell or MagicCaster in hand");
				if (!hasSpell) {
					return;
				}

				bool sawCast = false;
				const auto deadline = NowMs() + 1200;
				while (NowMs() < deadline) {
					SleepMs(60);
					auto evs = GetEventsSnapshot();
					for (std::size_t i = mark; i < evs.size(); ++i) {
						if (evs[i].tag == beginEvt || evs[i].tag == fireEvt) {
							sawCast = true;
							break;
						}
					}
					if (!sawCast) {
						auto stMid = CaptureState();
						for (const auto& c : stMid.graph3P.clips) {
							const auto lc = ToLower(c);
							if (lc.find(prefix) != std::string::npos &&
							    (lc.find("con") != std::string::npos ||
							     lc.find("cast") != std::string::npos ||
							     lc.find("charge") != std::string::npos ||
							     lc.find("release") != std::string::npos ||
							     lc.find("ready") != std::string::npos)) {
								sawCast = true;
								break;
							}
						}
					}
					if (sawCast) {
						break;
					}
				}
				RunOnGameThread([&] {
					if (auto* player = RE::PlayerCharacter::GetSingleton()) {
						if (auto* caster = player->GetMagicCaster(source)) {
							caster->InterruptCast(true);
						}
					}
				});
				SleepMs(150);
				auto stPost = CaptureState();
				const bool hasSpellClip = ClipsContainAny(stPost.graph3P.clips, { prefix, "mag_", "magic_" });
				Check(sawCast, a_when + ": spell cast never triggered (" + beginEvt + "/" + fireEvt + ")");
				Check(hasSpellClip, a_when + ": 3P graph missing " + std::string(prefix) + " spell clip (acting like fist?)");
			}

			void CheckCanDrawBow(const std::string& a_when)
			{
				const auto mark = EventMark();
				SendAnimEvent("bowAttackStart");
				const bool drew = WaitForEvent("bowDraw", 1200, mark) || WaitForEvent("arrowAttach", 300, mark);
				SendAnimEvent("bowReset");
				SleepMs(200);
				Check(drew, a_when + ": bow never reached bowDraw/arrowAttach");
			}


			void CheckSheatheAndUnsheathe(const std::string& a_when, bool a_expect1H, bool a_sheathOnHip, MoveMode a_drawMove)
			{
				if (g_locomotionMode.load(std::memory_order_acquire) && a_drawMove == MoveMode::kStanding) {
					a_drawMove = MoveMode::kRunning;
				}
				// Sheathe
				const auto markSheathe = EventMark();
				DrawWeapon(false);
				const bool sheathed = WaitForEvent("WeaponSheathe", 2500, markSheathe);
				SettleMs(350);
				Check(sheathed, a_when + ": WeaponSheathe did not fire");
				auto sheatheEvs = GetEventsSnapshot();
				std::int32_t sheatheRt = -1;
				for (std::size_t i = markSheathe; i < sheatheEvs.size(); ++i) {
					if (sheatheEvs[i].tag == "BeginWeaponSheathe") {
						sheatheRt = sheatheEvs[i].rt;
						break;
					}
				}
				auto stSheathed = CaptureState();
				if (a_expect1H && (a_sheathOnHip || stSheathed.modState.iedDrawAnimActive)) {
					Check(sheatheRt == 1 || sheatheRt == 2 || sheatheRt == 3 || sheatheRt == 4,
						a_when + ": expected 1H sheathe animation (rt=1/2/3/4), got rt=" + std::to_string(sheatheRt));
				} else {
					Check(sheatheRt == 5 || sheatheRt == 6,
						a_when + ": expected 2H back-sheathe animation (rt=5/6), got rt=" + std::to_string(sheatheRt));
				}

				if (a_expect1H && a_sheathOnHip && !stSheathed.modState.iedDrawAnimActive) {
					const bool onHip = (stSheathed.bones3P.weaponMace > 0 ||
					                    stSheathed.bones3P.weaponAxe > 0 ||
					                    stSheathed.bones3P.weaponSword > 0);
					Check(onHip, a_when + ": expected weapon on hip bone when sheathOnHip=true");
				} else {
					Check(stSheathed.bones3P.weaponBack > 0, a_when + ": expected weapon on WeaponBack when 2H or sheathOnHip=false/IED-managed");
				}
				CheckRenderedModels(stSheathed, a_when + " [sheathed]");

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
				const bool beganDraw = WaitForEvent("BeginWeaponDraw", 1800, markDraw);
				std::vector<std::string> midDrawClips;
				std::vector<std::string> midDrawClips1P;
				if (beganDraw) {
					SleepMs(80);
					auto stMid = CaptureState();
					midDrawClips = std::move(stMid.graph3P.clips);
					midDrawClips1P = std::move(stMid.graph1P.clips);
				}
				const bool drew = WaitForEvent("weaponDraw", 2500, markDraw);
				if (drew) {
					const auto postDraw = EventMark();
					WaitForEvent("attackStop", 2000, postDraw);
				}
				SettleMs(450);
				auto stDrawn = CaptureState();
				if (a_drawMove != MoveMode::kStanding) {
					StopOrResumeLocomotion();
					SleepMs(150);
				}

				Check(drew, a_when + ": weaponDraw did not fire");
				Check(stDrawn.bones3P.weaponHand > 0, a_when + ": weapon not attached to 3P Weapon hand bone after draw");
				CheckRenderedModels(stDrawn, a_when + " [unsheathed]");
				CheckNoH2H(stDrawn, a_when + " after draw");

				// Count BeginWeaponDraw events to detect double-draw cut-off & check draw animation type
				auto evs = GetEventsSnapshot();
				int drawStarts = 0;
				int weaponDraws = 0;
				std::int32_t drawRt = -1;
				bool allSameDrawRt = true;
				for (std::size_t i = markDraw; i < evs.size(); ++i) {
					if (evs[i].tag == "BeginWeaponDraw") {
						if (drawStarts == 0) {
							drawRt = evs[i].rt;
						} else if (evs[i].rt != drawRt) {
							allSameDrawRt = false;
						}
						++drawStarts;
					} else if (evs[i].tag == "weaponDraw") {
						++weaponDraws;
					}
				}
				// Weapon Styles' mac_equip/mac_mac_equip clips emit a second BeginWeaponDraw (+0.20s) with the
				// same 1H rt and a single weaponDraw; vanilla 1P 1H+shield also emits one per hand.
				const bool allowedDualStart =
					drawStarts == 2 && weaponDraws == 1 && allSameDrawRt && drawRt >= 1 && drawRt <= 4 &&
					(stDrawn.modState.iedDrawAnimActive || (stDrawn.isFirstPerson && stDrawn.graph1P.lt == 10));
				Check(drawStarts == 1 || allowedDualStart,
					a_when + ": expected 1 BeginWeaponDraw, got " + std::to_string(drawStarts));
				auto joinClips = [](const std::vector<std::string>& v) {
					std::string out;
					for (std::size_t i = 0; i < v.size(); ++i) {
						if (i) out += ", ";
						out += v[i];
					}
					return out;
				};
				if (a_expect1H && (a_sheathOnHip || stDrawn.modState.iedDrawAnimActive)) {
					Check(drawRt == 1 || drawRt == 2 || drawRt == 3 || drawRt == 4,
						a_when + ": expected 1H draw animation (rt=1/2/3/4), got rt=" + std::to_string(drawRt));
					const bool played2HClip = ClipsContainAny(midDrawClips, { "2hm_equip", "2hw_equip", "2hc_equip" });
					Check(!played2HClip, a_when + ": unexpected 2H equip clip during 1H draw: [" + joinClips(midDrawClips) + "]");
				} else {
					Check(drawRt == 5 || drawRt == 6,
						a_when + ": expected 2H back-draw animation (rt=5/6), got rt=" + std::to_string(drawRt));
					const bool played2HClip = ClipsContainAny(midDrawClips, { "2hm_equip", "2hw_equip", "2hc_equip" });
					const bool played1HClip = ClipsContainAny(midDrawClips, { "1hm_equip" });
					Check(played2HClip && !played1HClip,
						a_when + ": expected 2H back-draw clip (2hm/2hw/2hc_equip) without 1hm_equip, got 3P=[" + joinClips(midDrawClips) + "] 1P=[" + joinClips(midDrawClips1P) + "]");
				}
				if (a_drawMove != MoveMode::kStanding) {
					Check(stDrawn.speed > 40.0f,
						a_when + ": character was not actually moving during locomotion draw (Speed=" + std::to_string(stDrawn.speed) + ")");
				}
				if (a_expect1H) {
					Check(stDrawn.graph3P.mode == 1, a_when + ": expected 3P iGripSwitchMode==1 after draw");
					const bool has2HClip = ClipsContainAny(stDrawn.graph3P.clips, { "2hm_", "2hw_", "2hc_" });
					Check(!has2HClip, a_when + ": 2H hold/locomotion clip active after 1H unsheathe: [" + joinClips(stDrawn.graph3P.clips) + "]");
				} else {
					Check(stDrawn.graph3P.mode == 0, a_when + ": expected 3P iGripSwitchMode==0 in 2H mode");
				}
			}

			void CheckSheatheAndUnsheathe(const std::string& a_when, bool a_expect1H, bool a_sheathOnHip, bool a_runOnDraw)
			{
				CheckSheatheAndUnsheathe(a_when, a_expect1H, a_sheathOnHip, a_runOnDraw ? MoveMode::kRunning : MoveMode::kStanding);
			}

			void CheckBoundSheatheDispel(
				const std::string& a_when,
				bool a_expect1H,
				bool a_sheathOnHip,
				RE::FormID a_expectedLeftForm = 0,
				MoveMode a_move = MoveMode::kStanding)
			{
				if (g_locomotionMode.load(std::memory_order_acquire) && a_move == MoveMode::kStanding) {
					a_move = MoveMode::kRunning;
				}
				const auto mark = EventMark();
				if (a_move == MoveMode::kWalking) {
					SetMoveVec(0.0f, 1.0f, false);
					SleepMs(120);
				} else if (a_move == MoveMode::kRunning) {
					SetMoveVec(0.0f, 1.0f, true);
					SleepMs(120);
				}
				DrawWeapon(false);
				const bool sheathed = WaitForEvent("WeaponSheathe", 2500, mark);
				SettleMs(750);
				if (a_move != MoveMode::kStanding) {
					StopOrResumeLocomotion();
					SleepMs(150);
				}

				auto evs = GetEventsSnapshot();
				std::int32_t sheatheRt = -1;
				for (std::size_t i = mark; i < evs.size(); ++i) {
					if (evs[i].tag == "BeginWeaponSheathe") {
						sheatheRt = evs[i].rt;
						break;
					}
				}
				Check(sheathed, a_when + ": WeaponSheathe did not fire");
				auto st = CaptureState();
				if (a_expect1H && (a_sheathOnHip || st.modState.iedDrawAnimActive)) {
					Check(sheatheRt == 1 || sheatheRt == 2 || sheatheRt == 3 || sheatheRt == 4,
						a_when + ": expected 1H sheathe (rt=1/2/3/4), got rt=" + std::to_string(sheatheRt));
				} else {
					Check(sheatheRt == 5 || sheatheRt == 6,
						a_when + ": expected 2H back-sheathe (rt=5/6), got rt=" + std::to_string(sheatheRt));
				}
				Check(st.boundEffectCount == 0,
					a_when + ": bound 2H effect did not dispel on sheathe (boundEffectCount=" + std::to_string(st.boundEffectCount) + ")");
				Check(st.boundInventoryCount == 0,
					a_when + ": bound 2H weapon still present in inventory after sheathe (boundInventoryCount=" + std::to_string(st.boundInventoryCount) + ")");
				Check(st.rightForm == 0,
					a_when + ": bound 2H weapon still equipped in right hand after sheathe (" + st.rightName + ")");
				Check(st.bones3P.weaponHand == 0 && st.bones3P.weaponBack == 0 &&
				      st.bones3P.weaponMace == 0 && st.bones3P.weaponAxe == 0 && st.bones3P.weaponSword == 0,
					a_when + ": bound 2H geometry still attached to 3P weapon bones after dispel");
				Check(st.graph3P.mode == 0, a_when + ": iGripSwitchMode should be 0 after bound dispel");
				Check(st.modState.tracked == 0 && st.modState.armed == 0,
					a_when + ": modState tracked/armed not cleared after bound dispel");
				if (a_expectedLeftForm != 0) {
					Check(st.leftForm == a_expectedLeftForm,
						a_when + ": expected left-hand item to remain equipped after bound dispel");
					if (a_expectedLeftForm == kIronShield) {
						Check(st.bones3P.shield > 0, a_when + ": shield missing from SHIELD bone after bound dispel");
						Check(st.graph3P.lt == 10, a_when + ": iLeftHandType should remain 10 (shield) after bound dispel");
					}
				}

				// Concrete dispel check: re-enter fighting stance and verify no ghost bound weapon unsheathes
				DrawAndWait(true);
				SleepMs(200);
				auto stRedraw = CaptureState();
				Check(stRedraw.boundEffectCount == 0,
					a_when + " (re-draw): bound effect reappeared on entering fighting stance");
				Check(stRedraw.boundInventoryCount == 0,
					a_when + " (re-draw): bound weapon still exists in inventory on entering fighting stance");
				Check(stRedraw.rightForm == 0,
					a_when + " (re-draw): ghost bound weapon unsheathed on entering fighting stance (" + stRedraw.rightName + ")");
				Check(stRedraw.bones3P.weaponHand == 0 && stRedraw.bones3P.weaponBack == 0 &&
				      stRedraw.bones3P.weaponMace == 0 && stRedraw.bones3P.weaponAxe == 0 && stRedraw.bones3P.weaponSword == 0,
					a_when + " (re-draw): ghost bound weapon geometry appeared on 3P bones on entering fighting stance");
				Check(stRedraw.graph3P.rt == 0,
					a_when + " (re-draw): expected bare right hand (rt=0) after bound dispel, got rt=" + std::to_string(stRedraw.graph3P.rt));
				Check(stRedraw.graph3P.mode == 0,
					a_when + " (re-draw): iGripSwitchMode should remain 0 on re-draw after bound dispel");
				if (a_expectedLeftForm != 0) {
					Check(stRedraw.leftForm == a_expectedLeftForm,
						a_when + " (re-draw): expected left-hand item to remain equipped on re-draw");
					if (a_expectedLeftForm == kIronShield) {
						Check(stRedraw.bones3P.shield > 0 && stRedraw.graph3P.lt == 10,
							a_when + " (re-draw): shield should remain active (lt=10, SHIELD bone) on re-draw");
					} else if (a_expectedLeftForm == kTorch) {
						Check((stRedraw.bones3P.torch > 0 || stRedraw.bones3P.shield > 0) && stRedraw.graph3P.lt == 11,
							a_when + " (re-draw): torch should remain active (lt=11, torch/shield bone) on re-draw");
					} else if (a_expectedLeftForm == kFlamesSpell) {
						Check(stRedraw.graph3P.lt == 9,
							a_when + " (re-draw): left spell should remain active (lt=9) on re-draw");
					} else if (a_expectedLeftForm == kIronDagger) {
						Check(stRedraw.graph3P.lt == 2,
							a_when + " (re-draw): left dagger should remain active (lt=2) on re-draw");
					}
				}
				DrawAndWait(false);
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
				SettleMs(300);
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
				SettleMs(300);
				DrawAndWait(true);
				auto st = CaptureState();
				t.Check(st.rightForm == kIronGreatsword, "greatsword not equipped");
				t.Check(st.graph3P.mode == 0, "expected mode=0 in 2H");
				t.CheckCanSwing("2H greatsword erratic move", true);
				t.CheckCanBlock("2H greatsword block");
			} });

			suite.push_back({ "03_manual_warhammer_hip", [](TestContext& t) {
				SetSettings(true, false, true, true, false);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SettleMs(250);
				DrawAndWait(true);

				ToggleGrip();
				SettleMs(500);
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
				SettleMs(500);
				auto st2 = CaptureState();
				t.Check(st2.graph3P.mode == 0, "3P mode should be 0 after revert to 2H");
				t.CheckCanSwing("reverted 2H warhammer", false);
				t.CheckCanBlock("reverted 2H warhammer block");
			} });

			suite.push_back({ "04_manual_warhammer_back", [](TestContext& t) {
				SetSettings(true, false, false);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SettleMs(250);
				DrawAndWait(true);

				ToggleGrip();
				SettleMs(500);
				t.CheckSheatheAndUnsheathe("manual 1H back standing", true, false, false);
				t.CheckSheatheAndUnsheathe("manual 1H back running", true, false, true);
				t.CheckCanSwing("manual 1H back after running draw", true);
				t.CheckCanBlock("manual 1H back block after draw");
			} });

			suite.push_back({ "05_manual_greatsword", [](TestContext& t) {
				SetSettings(true, false, true);
				EquipItem(kIronGreatsword, kBothHandsSlot);
				SettleMs(250);
				DrawAndWait(true);

				ToggleGrip();
				SettleMs(500);
				auto st = CaptureState();
				t.Check(st.graph3P.mode == 1, "greatsword 1H mode should be 1");
				t.Check(st.graph3P.rt == 1, "greatsword 1H iRightHandType should be 1 (sword)");
				t.CheckNoH2H(st, "manual 1H greatsword");
				t.CheckCanSwing("manual 1H greatsword erratic move", true);
				t.CheckCanBlock("manual 1H greatsword block");

				ToggleGrip();
				SettleMs(500);
				t.CheckCanSwing("reverted 2H greatsword", false);
			} });

			suite.push_back({ "06_manual_1h_left_hand_cleanup_and_1p", [](TestContext& t) {
				SetSettings(true, false, true);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SettleMs(250);
				DrawAndWait(true);
				ToggleGrip();
				SettleMs(450);

				// Equip Flames in left hand, switch to 1st person, then revert to 2H
				EquipSpell(kFlamesSpell, kLeftHandSlot);
				SettleMs(400);
				SetCamera(true);
				SettleMs(300);
				auto st1P = CaptureState();
				t.Check(st1P.leftForm == kFlamesSpell, "Flames should be equipped in left hand");
				t.CheckNoH2H(st1P, "1P 1H+Flames");

				ToggleGrip();
				SettleMs(900);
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
				SettleMs(250);
				DrawAndWait(true);

				EquipItemAndWait(kTorch, kLeftHandSlot);
				auto st = CaptureState();
				t.Check(st.graph3P.mode == 1, "auto-grip torch should enter 1H");
				t.Check(st.leftForm == kTorch, "torch should be in left hand");
				t.CheckNoH2H(st, "auto-grip torch");
				t.Check(!ClipsContainAny(st.graph3P.clips, { "2hm_", "2hw_", "2hc_" }),
					"auto-grip torch should not leave 2H clip active");
				t.CheckCanSwing("auto-grip torch erratic move", true);

				// Sheathe & unsheathe with torch (standing & running)
				t.CheckSheatheAndUnsheathe("auto-grip torch standing", true, false, false);
				auto stAfterSheathe = CaptureState();
				t.Check(stAfterSheathe.leftForm == kTorch, "torch should remain equipped after sheathe/unsheathe");
				t.CheckSheatheAndUnsheathe("auto-grip torch running", true, false, true);

				// Unequip torch -> auto-revert to 2H
				UnequipItem(kTorch, kLeftHandSlot);
				SettleMs(600);
				auto stRev = CaptureState();
				t.Check(stRev.graph3P.mode == 0, "unequipping torch should auto-revert to 2H");
				t.CheckCanSwing("after auto-revert from torch", false);
				t.CheckCanBlock("block after auto-revert from torch");
			} });

			suite.push_back({ "08_auto_grip_shield_3p_and_1p", [](TestContext& t) {
				SetSettings(false, true, false);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SettleMs(250);
				DrawAndWait(true);

				EquipItemAndWait(kIronShield, kLeftHandSlot);
				auto st = CaptureState();
				t.Check(st.graph3P.mode == 1, "auto-grip shield should enter 1H");
				t.Check(st.graph3P.lt == 10, "3P iLeftHandType should be 10 (shield)");
				t.Check(st.bones3P.shield > 0, "shield should be on 3P SHIELD bone");
				t.CheckCanBlock("auto-grip shield block");
				t.CheckCanSwing("auto-grip shield erratic move", true);

				// Sheathe & unsheathe with shield on back (standing & running, 3P and 1P)
				t.CheckSheatheAndUnsheathe("auto-grip shield back standing", true, false, MoveMode::kStanding);
				t.CheckSheatheAndUnsheathe("auto-grip shield back running", true, false, MoveMode::kRunning);
				auto stAfter = CaptureState();
				t.Check(stAfter.graph3P.lt == 10, "3P iLeftHandType should remain 10 after draw");
				t.CheckCanBlock("auto-grip shield block after draw");

				SetCamera(true);
				SettleMs(300);
				auto st1P = CaptureState();
				t.Check(st1P.graph1P.lt == 10, "1P iLeftHandType should be 10 (shield)");
				t.CheckNoH2H(st1P, "1P auto-grip shield");
				SetCamera(false);

				UnequipItem(kIronShield, kLeftHandSlot);
				SettleMs(600);
				auto stRev = CaptureState();
				t.Check(stRev.graph3P.mode == 0, "unequipping shield should auto-revert to 2H");
				t.CheckCanSwing("after auto-revert from shield", false);
				t.CheckCanBlock("block after auto-revert from shield");
			} });

			suite.push_back({ "09_auto_grip_spell", [](TestContext& t) {
				SetSettings(false, true, false);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SettleMs(250);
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
				SettleMs(600);
				auto stRev = CaptureState();
				t.Check(stRev.graph3P.mode == 0, "unequipping spell should auto-revert to 2H");
				t.CheckCanSwing("after auto-revert from spell", false);
				t.CheckCanBlock("block after auto-revert from spell");
			} });

			suite.push_back({ "10_auto_grip_offhand_weapon", [](TestContext& t) {
				SetSettings(false, true, true);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SettleMs(250);
				DrawAndWait(true);

				EquipItemAndWait(kIronDagger, kLeftHandSlot);
				auto st = CaptureState();
				t.Check(st.graph3P.mode == 1, "auto-grip dagger should enter 1H");
				t.Check(st.leftForm == kIronDagger, "dagger should be in left hand");
				t.CheckCanSwing("auto-grip offhand right swing", true);

				UnequipItem(kIronDagger, kLeftHandSlot);
				SettleMs(600);
				auto stRev = CaptureState();
				t.Check(stRev.graph3P.mode == 0, "unequipping dagger should auto-revert to 2H");
				t.CheckCanSwing("after auto-revert from dagger", false);
				t.CheckCanBlock("block after auto-revert from dagger");
			} });

			suite.push_back({ "11_bound_2h_manual_and_spell", [](TestContext& t) {
				SetSettings(true, false, true);
				CastBoundSpell(kBoundBattleaxeSpell, false);
				SettleMs(1400);
				auto st0 = CaptureState();
				t.Check(st0.boundEffectCount == 1, "expected 1 active bound effect after cast");
				t.Check(st0.bones3P.weaponHand > 0, "bound battleaxe should be in 3P hand");

				ToggleGrip();
				SettleMs(500);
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
				SettleMs(500);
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
				SettleMs(1400);

				EquipItemAndWait(kTorch, kLeftHandSlot);
				auto stT = CaptureState();
				t.Check(stT.graph3P.mode == 1, "bound 2H auto-grip torch should enter 1H");
				t.Check(stT.boundEffectCount == 1, "bound 2H should not dispel on auto-grip torch");
				UnequipItem(kTorch, kLeftHandSlot);
				SettleMs(600);
				t.CheckCanSwing("bound 2H after auto-revert from torch", false);
				t.CheckCanBlock("bound 2H block after auto-revert from torch");

				EquipSpellAndWait(kFlamesSpell, kLeftHandSlot);
				auto stS = CaptureState();
				t.Check(stS.graph3P.mode == 1, "bound 2H auto-grip spell should enter 1H");
				t.Check(stS.boundEffectCount == 1, "bound 2H should not dispel on auto-grip spell");
				UnequipSpell(kFlamesSpell, kLeftHandSlot);
				SettleMs(600);
				t.CheckCanSwing("bound 2H after auto-revert from spell", false);
				t.CheckCanBlock("bound 2H block after auto-revert from spell");

				// Bound 2H back-sheathe with sheathOnHip=false -> must play 2H sheathe and dispel cleanly
				ToggleGrip();
				SettleMs(500);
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
				auto stBoundSh = CaptureState();
				if (stBoundSh.modState.iedDrawAnimActive) {
					t.Check(bSheatheRt >= 1 && bSheatheRt <= 4,
						"bound 2H back-sheathe (IED active) expected 1H sheathe (rt=1..4), got rt=" + std::to_string(bSheatheRt));
				} else {
					t.Check(bSheatheRt == 5 || bSheatheRt == 6,
						"bound 2H back-sheathe (sheathOnHip=false) expected 2H sheathe (rt=5/6), got rt=" + std::to_string(bSheatheRt));
				}
				t.Check(stBoundSh.boundEffectCount == 0, "bound 2H must dispel on back-sheathe in 1H mode");
			} });

			suite.push_back({ "13_remembered_grip_weapon_swap", [](TestContext& t) {
				SetSettings(true, false, true);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SettleMs(250);
				DrawAndWait(true);
				ToggleGrip();
				SettleMs(500);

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
				SettleMs(250);
				EquipItem(kIronDagger, kLeftHandSlot);
				SettleMs(300);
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
				SettleMs(250);
				DrawAndWait(true);

				// 2H walking, running, erratic swings
				t.CheckCanSwing("2H walking swing", MoveMode::kWalking);
				t.CheckCanSwing("2H running swing", MoveMode::kRunning);
				t.CheckCanSwing("2H erratic strafe/back-forth swing", MoveMode::kErratic);

				// Toggle 2H -> 1H while walking
				SetMoveVec(0.0f, 1.0f, false);
				SleepMs(150);
				ToggleGrip();
				SettleMs(450);
				auto stWalk1H = CaptureState();
				SetMoveVec(0.0f, 0.0f, true);
				t.Check(stWalk1H.graph3P.mode == 1, "toggle 2H->1H while walking should enter 1H");
				t.Check(stWalk1H.speed > 40.0f, "toggle 2H->1H while walking: Speed=" + std::to_string(stWalk1H.speed));
				t.Check(!ClipsContainAny(stWalk1H.graph3P.clips, { "2hm_", "2hw_", "2hc_" }),
					"toggle 2H->1H while walking left 2H locomotion clip active");
				t.CheckNoH2H(stWalk1H, "1H while walking");
				t.CheckCanSwing("1H running swing", MoveMode::kRunning);
				t.CheckCanSwing("1H erratic strafe/back-forth swing", MoveMode::kErratic);

				// Walking & running back-sheathe / unsheathe
				t.CheckSheatheAndUnsheathe("1H back walking draw", true, false, MoveMode::kWalking);
				t.CheckSheatheAndUnsheathe("1H back running draw", true, false, MoveMode::kRunning);

				// Auto-grip left-hand equip while running + erratic swing
				ToggleGrip();
				SettleMs(450);
				SetMoveVec(0.0f, 1.0f, true);
				SleepMs(120);
				EquipItemAndWait(kTorch, kLeftHandSlot);
				auto stRunTorch = CaptureState();
				SetMoveVec(0.0f, 0.0f, true);
				t.Check(stRunTorch.graph3P.mode == 1, "auto-grip torch while running should enter 1H");
				t.Check(stRunTorch.speed > 40.0f, "auto-grip torch while running: Speed=" + std::to_string(stRunTorch.speed));
				t.Check(!ClipsContainAny(stRunTorch.graph3P.clips, { "2hm_", "2hw_", "2hc_" }),
					"auto-grip torch while running left 2H locomotion clip active");
				t.CheckNoH2H(stRunTorch, "auto-grip torch while running");
				t.CheckCanSwing("auto-grip torch erratic swing", MoveMode::kErratic);

				UnequipItem(kTorch, kLeftHandSlot);
				SettleMs(600);
				auto stRev = CaptureState();
				t.Check(stRev.graph3P.mode == 0, "auto-revert from torch should return to 2H");
				t.CheckCanSwing("reverted 2H erratic swing", MoveMode::kErratic);
			} });

			suite.push_back({ "16_manual_shield_back_and_hip", [](TestContext& t) {
				SetSettings(true, false, false);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SettleMs(250);
				DrawAndWait(true);

				ToggleGrip();
				SettleMs(450);
				EquipItemAndWait(kIronShield, kLeftHandSlot);
				auto st = CaptureState();
				t.Check(st.graph3P.mode == 1, "manual 1H + shield should stay in 1H");
				t.Check(st.graph3P.lt == 10, "3P iLeftHandType should be 10 (shield)");
				t.Check(st.bones3P.shield > 0, "shield should be on 3P SHIELD bone");
				t.CheckNoH2H(st, "manual 1H + shield");
				t.CheckCanBlock("manual 1H + shield block");
				t.CheckCanSwing("manual 1H + shield erratic swing", MoveMode::kErratic);

				// Back sheathe & draw (sheathOnHip=false) standing, walking, running
				t.CheckSheatheAndUnsheathe("manual 1H + shield back standing", true, false, MoveMode::kStanding);
				t.CheckSheatheAndUnsheathe("manual 1H + shield back walking", true, false, MoveMode::kWalking);
				t.CheckSheatheAndUnsheathe("manual 1H + shield back running", true, false, MoveMode::kRunning);
				auto stAfterBack = CaptureState();
				t.Check(stAfterBack.graph3P.lt == 10, "3P iLeftHandType should remain 10 after back draw");
				t.CheckCanBlock("manual 1H + shield block after back draw");
				t.CheckCanSwing("manual 1H + shield swing after back draw", MoveMode::kStanding);

				// 1P check
				SetCamera(true);
				SettleMs(300);
				auto st1P = CaptureState();
				t.Check(st1P.graph1P.lt == 10, "1P iLeftHandType should be 10 (shield)");
				t.CheckNoH2H(st1P, "1P manual 1H + shield");
				t.CheckSheatheAndUnsheathe("manual 1H + shield back 1P standing", true, false, MoveMode::kStanding);
				t.CheckSheatheAndUnsheathe("manual 1H + shield back 1P running", true, false, MoveMode::kRunning);
				SetCamera(false);

				// Walking & running swings with shield
				t.CheckCanSwing("manual 1H + shield walking swing", MoveMode::kWalking);
				t.CheckCanSwing("manual 1H + shield running swing", MoveMode::kRunning);

				// Greatsword + shield back-sheathe/unsheathe (rt=5)
				SetSettings(true, true, false);
				EquipItemAndWait(kIronGreatsword, kBothHandsSlot);
				t.CheckSheatheAndUnsheathe("greatsword + shield back standing", true, false, MoveMode::kStanding);
				t.CheckSheatheAndUnsheathe("greatsword + shield back running", true, false, MoveMode::kRunning);
				SetSettings(true, false, false);
				ClearRemembered();
				EquipItemAndWait(kIronWarhammer, kBothHandsSlot);
				if (CaptureState().graph3P.mode == 0) {
					ToggleGrip();
					SettleMs(400);
				}
				EquipItemAndWait(kIronShield, kLeftHandSlot);
				// Hip sheathe & draw (sheathOnHip=true)
				SetSettings(true, false, true);
				SleepMs(150);
				t.CheckSheatheAndUnsheathe("manual 1H + shield hip standing", true, true, MoveMode::kStanding);
				t.CheckSheatheAndUnsheathe("manual 1H + shield hip running", true, true, MoveMode::kRunning);
				t.CheckCanBlock("manual 1H + shield block after hip draw");

				// Manual toggle back to 2H -> shield must be unequipped
				ToggleGrip();
				SettleMs(500);
				auto stRev = CaptureState();
				t.Check(stRev.graph3P.mode == 0, "manual revert from shield should return to 2H");
				t.Check(stRev.leftForm != kIronShield, "shield should be unequipped on revert to 2H");
				t.CheckCanSwing("reverted 2H after manual shield", MoveMode::kErratic);
				t.CheckCanBlock("reverted 2H block after manual shield");

				// Sheathed equip-order test with shield (autoGrip=true, sheathOnHip=false):
				// equip shield while sheathed -> equip 2H warhammer while sheathed -> unsheathe
				ResetPlayerClean();
				DrawAndWait(false);
				SetSettings(false, true, false);
				EquipItem(kIronShield, kLeftHandSlot);
				SettleMs(250);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SettleMs(300);
				{
					const auto markD = EventMark();
					DrawWeapon(true);
					const bool beganD = WaitForEvent("BeginWeaponDraw", 1800, markD);
					std::vector<std::string> clipsD;
					if (beganD) {
						SleepMs(80);
						clipsD = CaptureState().graph3P.clips;
					}
					if (WaitForEvent("weaponDraw", 2500, markD)) {
						const auto postD = EventMark();
						WaitForEvent("attackStop", 2000, postD);
					}
					SleepMs(200);
					auto stD = CaptureState();
					t.Check(stD.graph3P.mode == 1, "sheathed shield+warhammer draw should end in 1H mode");
					t.Check(stD.graph3P.lt == 10, "sheathed shield+warhammer draw should keep lt=10");
					const bool played2H = ClipsContainAny(clipsD, { "2hm_equip", "2hw_equip", "2hc_equip" });
					const bool played1H = ClipsContainAny(clipsD, { "1hm_equip" });
					if (stD.modState.iedDrawAnimActive) {
						t.Check(!played2H, "sheathed shield+warhammer back-draw (IED active) should not play vanilla 2H equip clip");
					} else {
						t.Check(played2H && !played1H, "sheathed shield+warhammer back-draw should play 2H equip clip");
					}
					t.CheckCanSwing("sheathed shield+warhammer swing", MoveMode::kErratic);
					t.CheckCanBlock("sheathed shield+warhammer block");
				}

				// Drawn shield -> equip 2H warhammer directly (autoGrip=true, sheathOnHip=false): must play 2H back-draw
				ResetPlayerClean();
				SetSettings(false, true, false);
				EquipItem(kIronShield, kLeftHandSlot);
				SleepMs(200);
				DrawAndWait(true);
				{
					const auto markS = EventMark();
					EquipItem(kIronWarhammer, kBothHandsSlot);
					const bool beganS = WaitForEvent("BeginWeaponDraw", 1800, markS);
					std::vector<std::string> clipsS;
					if (beganS) {
						SleepMs(80);
						clipsS = CaptureState().graph3P.clips;
					}
					if (WaitForEvent("weaponDraw", 2500, markS)) {
						const auto postS = EventMark();
						WaitForEvent("attackStop", 2000, postS);
					}
					SleepMs(200);
					auto stS = CaptureState();
					t.Check(stS.graph3P.mode == 1, "drawn shield -> equip 2H warhammer should end in 1H mode");
					const bool played2H = ClipsContainAny(clipsS, { "2hm_equip", "2hw_equip", "2hc_equip" });
					const bool played1H = ClipsContainAny(clipsS, { "1hm_equip" });
					if (stS.modState.iedDrawAnimActive) {
						t.Check(!played2H, "drawn shield -> equip 2H warhammer (IED active) should not play vanilla 2H equip clip");
					} else {
						t.Check(played2H && !played1H, "drawn shield -> equip 2H warhammer should play 2H back-draw clip");
					}
					t.CheckCanSwing("drawn shield -> equip 2H warhammer swing", MoveMode::kErratic);
					t.CheckCanBlock("drawn shield -> equip 2H warhammer block");
				}
			} });

			suite.push_back({ "17_manual_offhand_weapon_back_and_hip", [](TestContext& t) {
				SetSettings(true, false, false);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SettleMs(250);
				DrawAndWait(true);

				ToggleGrip();
				SettleMs(450);
				EquipItemAndWait(kIronDagger, kLeftHandSlot);
				auto st = CaptureState();
				t.Check(st.graph3P.mode == 1, "manual 1H + dagger should stay in 1H");
				t.Check(st.leftForm == kIronDagger, "dagger should be in left hand");
				t.CheckNoH2H(st, "manual 1H + dagger");
				t.CheckCanSwing("manual 1H + dagger erratic swing", MoveMode::kErratic);

				// Back sheathe & draw (sheathOnHip=false) standing & running
				t.CheckSheatheAndUnsheathe("manual 1H + dagger back standing", true, false, MoveMode::kStanding);
				t.CheckSheatheAndUnsheathe("manual 1H + dagger back running", true, false, MoveMode::kRunning);
				auto stAfterBack = CaptureState();
				t.Check(stAfterBack.leftForm == kIronDagger, "dagger should stay equipped after back draw");
				t.CheckCanSwing("manual 1H + dagger swing after back draw", MoveMode::kStanding);

				// Hip sheathe & draw (sheathOnHip=true)
				SetSettings(true, false, true);
				SleepMs(150);
				t.CheckSheatheAndUnsheathe("manual 1H + dagger hip standing", true, true, MoveMode::kStanding);
				t.CheckCanSwing("manual 1H + dagger swing after hip draw", MoveMode::kStanding);

				// Manual toggle back to 2H -> dagger must be unequipped
				ToggleGrip();
				SettleMs(500);
				auto stRev = CaptureState();
				t.Check(stRev.graph3P.mode == 0, "manual revert from dagger should return to 2H");
				t.Check(stRev.leftForm != kIronDagger, "dagger should be unequipped on revert to 2H");
				t.CheckCanSwing("reverted 2H after manual dagger", MoveMode::kErratic);
				t.CheckCanBlock("reverted 2H block after manual dagger");
			} });

			suite.push_back({ "18_auto_grip_offhand_weapon_back", [](TestContext& t) {
				SetSettings(false, true, false);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SettleMs(250);
				DrawAndWait(true);

				EquipItemAndWait(kIronDagger, kLeftHandSlot);
				auto st = CaptureState();
				t.Check(st.graph3P.mode == 1, "auto-grip dagger (back) should enter 1H");
				t.Check(st.leftForm == kIronDagger, "dagger should be in left hand");
				t.CheckCanSwing("auto-grip dagger erratic swing", MoveMode::kErratic);

				t.CheckSheatheAndUnsheathe("auto-grip dagger back standing", true, false, MoveMode::kStanding);
				t.CheckSheatheAndUnsheathe("auto-grip dagger back running", true, false, MoveMode::kRunning);
				auto stAfter = CaptureState();
				t.Check(stAfter.leftForm == kIronDagger, "dagger should stay equipped after back draw");
				t.CheckCanSwing("auto-grip dagger swing after back draw", MoveMode::kStanding);

				UnequipItem(kIronDagger, kLeftHandSlot);
				SettleMs(600);
				auto stRev = CaptureState();
				t.Check(stRev.graph3P.mode == 0, "unequipping dagger should auto-revert to 2H");
				t.CheckCanSwing("after auto-revert from dagger", MoveMode::kStanding);
				t.CheckCanBlock("block after auto-revert from dagger");
			} });

			suite.push_back({ "19_bound_2h_control_and_clean_slate", [](TestContext& t) {
				SetSettings(true, true, false);
				// Equip shield first; summoning bound 2H must act as a clean-slate 2H weapon
				EquipItem(kIronShield, kLeftHandSlot);
				SettleMs(250);
				const auto markCast = EventMark();
				CastBoundSpell(kBoundBattleaxeSpell, false);
				if (WaitForEvent("weaponDraw", 2500, markCast)) {
					const auto postCast = EventMark();
					WaitForEvent("attackStop", 2500, postCast);
				}
				SleepMs(200);
				auto st0 = CaptureState();
				t.Check(st0.boundEffectCount == 1, "expected 1 active bound effect after cast");
				t.Check(st0.graph3P.mode == 0, "freshly summoned bound 2H must start in 2H mode");
				t.Check(st0.leftForm != kIronShield, "freshly summoned bound 2H should dismiss left-hand shield");
				t.Check(st0.bones3P.weaponHand > 0, "bound battleaxe should be in 3P hand");
				t.CheckNoH2H(st0, "bound 2H clean slate 2H");
				t.CheckCanSwing("bound 2H standing swing", MoveMode::kStanding);
				t.CheckCanSwing("bound 2H walking swing", MoveMode::kWalking);
				t.CheckCanSwing("bound 2H running swing", MoveMode::kRunning);
				t.CheckCanSwing("bound 2H erratic swing", MoveMode::kErratic);
				t.CheckCanBlock("bound 2H block");

				// Sheathe in 2H mode -> clean dispel
				t.CheckBoundSheatheDispel("bound 2H control sheathe", false, false);

				// Toggle to 1H, sheathe (dispel), then recast -> must NOT be remembered as 1H (clean slate)
				CastBoundSpell(kBoundBattleaxeSpell, false);
				SettleMs(1400);
				ToggleGrip();
				SettleMs(450);
				t.CheckBoundSheatheDispel("bound 2H 1H sheathe before recast", true, false);

				CastBoundSpell(kBoundBattleaxeSpell, false);
				SettleMs(1400);
				auto stClean = CaptureState();
				t.Check(stClean.graph3P.mode == 0, "re-summoned bound 2H must start in 2H (not remembered as 1H)");
				t.Check(stClean.boundEffectCount == 1, "re-summoned bound 2H should have 1 active effect");

				// Recast while in 1H mode (right hand and left hand) -> clean-slate 2H, no effect stacking
				ToggleGrip();
				SettleMs(450);
				CastBoundSpell(kBoundBattleaxeSpell, false);
				SettleMs(1400);
				auto stRecastR = CaptureState();
				t.Check(stRecastR.graph3P.mode == 0, "right-hand recast while 1H should reset to 2H");
				t.Check(stRecastR.boundEffectCount == 1, "right-hand recast must not stack bound effects");
				t.Check(stRecastR.bones3P.weaponHand > 0, "right-hand recast must keep 3P weapon model");

				ToggleGrip();
				SettleMs(450);
				CastBoundSpell(kBoundBattleaxeSpell, true);
				SettleMs(1900);
				auto stRecastL = CaptureState();
				t.Check(stRecastL.graph3P.mode == 0, "left-hand recast while 1H should reset to 2H");
				t.Check(stRecastL.boundEffectCount == 1, "left-hand recast must not stack bound effects");
				t.Check(stRecastL.bones3P.weaponHand > 0, "left-hand recast must keep 3P weapon model");
				t.CheckBoundSheatheDispel("bound 2H after left recast sheathe", false, false);
			} });

			suite.push_back({ "20_bound_2h_manual_hip_and_back_movement", [](TestContext& t) {
				// Part A: sheathOnHip=false, manual 1H, movement, 1P/3P, sheathe while running
				SetSettings(true, false, false);
				CastBoundSpell(kBoundBattleaxeSpell, false);
				SettleMs(1400);

				ToggleGrip();
				SettleMs(450);
				auto st1 = CaptureState();
				t.Check(st1.graph3P.mode == 1, "bound 2H manual 1H (back) mode should be 1");
				t.Check(st1.boundEffectCount == 1, "bound 2H should stay active on manual 1H");
				t.CheckNoH2H(st1, "bound 2H manual 1H 3P");
				t.CheckCanSwing("bound 2H 1H walking swing", MoveMode::kWalking);
				t.CheckCanSwing("bound 2H 1H running swing", MoveMode::kRunning);
				t.CheckCanSwing("bound 2H 1H erratic swing", MoveMode::kErratic);
				t.CheckCanBlock("bound 2H 1H block");

				SetCamera(true);
				SettleMs(300);
				auto st1P = CaptureState();
				t.CheckNoH2H(st1P, "bound 2H manual 1H 1P");
				// Sheathe bound 2H while in 1st person (sheathOnHip=false) -> must dispel cleanly
				t.CheckBoundSheatheDispel("bound 2H manual 1H back 1P sheathe", true, false);
				SetCamera(false);

				// Re-summon, toggle 1H while walking, sheathe while running -> must dispel cleanly
				CastBoundSpell(kBoundBattleaxeSpell, false);
				SettleMs(1500);
				SetMoveVec(0.0f, 1.0f, false);
				SleepMs(150);
				ToggleGrip();
				SettleMs(450);
				SetMoveVec(0.0f, 0.0f, true);
				t.CheckBoundSheatheDispel("bound 2H manual 1H back running sheathe", true, false, 0, MoveMode::kRunning);

				// Part B: sheathOnHip=true, manual 1H -> sheathe -> dispel; then 1H->2H -> sheathe -> dispel
				SetSettings(true, false, true);
				CastBoundSpell(kBoundBattleaxeSpell, false);
				SettleMs(1400);
				ToggleGrip();
				SettleMs(450);
				t.CheckBoundSheatheDispel("bound 2H manual 1H hip sheathe", true, true);

				CastBoundSpell(kBoundBattleaxeSpell, false);
				SettleMs(1400);
				ToggleGrip();
				SettleMs(450);
				ToggleGrip();
				SettleMs(450);
				auto stRev = CaptureState();
				t.Check(stRev.graph3P.mode == 0, "bound 2H manual revert should return to 2H");
				t.CheckCanSwing("bound 2H reverted 2H swing", MoveMode::kStanding);
				t.CheckBoundSheatheDispel("bound 2H reverted 2H sheathe", false, true);
			} });

			suite.push_back({ "21_bound_2h_shield_manual_and_auto", [](TestContext& t) {
				// Auto-grip shield (sheathOnHip=false)
				SetSettings(false, true, false);
				CastBoundSpell(kBoundBattleaxeSpell, false);
				SettleMs(1400);

				EquipItemAndWait(kIronShield, kLeftHandSlot);
				auto st = CaptureState();
				t.Check(st.graph3P.mode == 1, "bound 2H auto-grip shield should enter 1H");
				t.Check(st.boundEffectCount == 1, "bound 2H must not dispel on auto-grip shield");
				t.Check(st.graph3P.lt == 10, "3P iLeftHandType should be 10 (shield)");
				t.Check(st.bones3P.shield > 0, "shield should be on 3P SHIELD bone");
				t.CheckCanBlock("bound 2H auto-grip shield block");
				t.CheckCanSwing("bound 2H auto-grip shield erratic swing", MoveMode::kErratic);

				SetCamera(true);
				SettleMs(300);
				auto st1P = CaptureState();
				t.Check(st1P.graph1P.lt == 10, "1P iLeftHandType should be 10 (shield) with bound 2H");
				t.CheckNoH2H(st1P, "1P bound 2H + shield");
				SetCamera(false);

				UnequipItem(kIronShield, kLeftHandSlot);
				SettleMs(600);
				auto stRev = CaptureState();
				t.Check(stRev.graph3P.mode == 0, "unequipping shield should auto-revert bound 2H to 2H");
				t.Check(stRev.boundEffectCount == 1, "bound 2H should stay active on auto-revert from shield");
				t.CheckCanSwing("bound 2H after auto-revert from shield", MoveMode::kStanding);
				t.CheckCanBlock("bound 2H block after auto-revert from shield");

				// Re-equip shield -> sheathe while holding shield (sheathOnHip=false) -> bound 2H MUST dispel, shield preserved
				EquipItemAndWait(kIronShield, kLeftHandSlot);
				t.CheckBoundSheatheDispel("bound 2H auto-grip shield back sheathe", true, false, kIronShield);

				// Manual 1H + shield (sheathOnHip=true) -> sheathe while holding shield -> bound 2H MUST dispel, shield preserved
				SetSettings(false, false, true);
				CastBoundSpell(kBoundBattleaxeSpell, false);
				SettleMs(1400);
				ToggleGrip();
				SettleMs(450);
				EquipItemAndWait(kIronShield, kLeftHandSlot);
				t.CheckCanBlock("bound 2H manual 1H + shield block");
				t.CheckCanSwing("bound 2H manual 1H + shield swing", MoveMode::kStanding);
				t.CheckBoundSheatheDispel("bound 2H manual 1H + shield hip sheathe", true, true, kIronShield);
			} });

			suite.push_back({ "22_bound_2h_offhand_weapon_manual_and_auto", [](TestContext& t) {
				// Auto-grip dagger (sheathOnHip=false)
				SetSettings(false, true, false);
				CastBoundSpell(kBoundBattleaxeSpell, false);
				SettleMs(1400);

				EquipItemAndWait(kIronDagger, kLeftHandSlot);
				auto st = CaptureState();
				t.Check(st.graph3P.mode == 1, "bound 2H auto-grip dagger should enter 1H");
				t.Check(st.boundEffectCount == 1, "bound 2H must not dispel on auto-grip dagger");
				t.Check(st.leftForm == kIronDagger, "dagger should be in left hand");
				t.CheckCanSwing("bound 2H auto-grip dagger erratic swing", MoveMode::kErratic);

				UnequipItem(kIronDagger, kLeftHandSlot);
				SettleMs(600);
				auto stRev = CaptureState();
				t.Check(stRev.graph3P.mode == 0, "unequipping dagger should auto-revert bound 2H to 2H");
				t.Check(stRev.boundEffectCount == 1, "bound 2H should stay active on auto-revert from dagger");
				t.CheckCanSwing("bound 2H after auto-revert from dagger", MoveMode::kStanding);
				t.CheckCanBlock("bound 2H block after auto-revert from dagger");

				// Re-equip dagger -> sheathe while holding dagger (sheathOnHip=false) -> bound 2H MUST dispel, dagger preserved
				EquipItemAndWait(kIronDagger, kLeftHandSlot);
				t.CheckBoundSheatheDispel("bound 2H auto-grip dagger back sheathe", true, false, kIronDagger);

				// Manual 1H + dagger (sheathOnHip=true) -> toggle back to 2H -> sheathe -> dispel
				SetSettings(false, false, true);
				CastBoundSpell(kBoundBattleaxeSpell, false);
				SettleMs(1400);
				ToggleGrip();
				SettleMs(450);
				EquipItemAndWait(kIronDagger, kLeftHandSlot);
				t.CheckCanSwing("bound 2H manual 1H + dagger swing", MoveMode::kStanding);
				ToggleGrip();
				SettleMs(500);
				auto stManRev = CaptureState();
				t.Check(stManRev.graph3P.mode == 0, "manual revert from dagger should return bound 2H to 2H");
				t.Check(stManRev.leftForm != kIronDagger, "dagger should be unequipped on manual revert to 2H");
				t.CheckCanSwing("bound 2H after manual revert from dagger", MoveMode::kStanding);
				t.CheckBoundSheatheDispel("bound 2H after manual revert from dagger sheathe", false, true);
			} });

			suite.push_back({ "23_bound_2h_torch_and_spell_sheathe_dispel", [](TestContext& t) {
				// Bound 2H + Torch sheathe dispel (sheathOnHip=false & true)
				SetSettings(false, true, false);
				CastBoundSpell(kBoundBattleaxeSpell, false);
				SettleMs(1400);
				EquipItemAndWait(kTorch, kLeftHandSlot);
				t.CheckCanSwing("bound 2H + torch erratic swing", MoveMode::kErratic);
				t.CheckBoundSheatheDispel("bound 2H + torch back sheathe", true, false, kTorch);

				ResetPlayerClean();
				SetSettings(false, true, true);
				CastBoundSpell(kBoundBattleaxeSpell, false);
				SettleMs(1400);
				EquipItemAndWait(kTorch, kLeftHandSlot);
				t.CheckBoundSheatheDispel("bound 2H + torch hip sheathe", true, true, kTorch);

				// Bound 2H + Flames spell sheathe dispel (sheathOnHip=false & true)
				ResetPlayerClean();
				SetSettings(false, true, false);
				CastBoundSpell(kBoundBattleaxeSpell, false);
				SettleMs(1400);
				EquipSpellAndWait(kFlamesSpell, kLeftHandSlot);
				t.CheckCanSwing("bound 2H + Flames swing", MoveMode::kStanding);
				t.CheckBoundSheatheDispel("bound 2H + Flames back sheathe", true, false, kFlamesSpell);

				ResetPlayerClean();
				SetSettings(false, true, true);
				CastBoundSpell(kBoundBattleaxeSpell, false);
				SettleMs(1400);
				EquipSpellAndWait(kFlamesSpell, kLeftHandSlot);
				t.CheckBoundSheatheDispel("bound 2H + Flames hip sheathe", true, true, kFlamesSpell);
			} });

			suite.push_back({ "24_locomotion_transitions_static_and_bound", [](TestContext& t) {
				SetSettings(false, true, false);
				// Static 2H: auto-grip equip/unequip while running for shield, dagger, and Flames
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SettleMs(250);
				DrawAndWait(true);

				// Shield while running
				SetMoveVec(0.0f, 1.0f, true);
				SleepMs(120);
				EquipItemAndWait(kIronShield, kLeftHandSlot);
				auto stRunSh = CaptureState();
				SetMoveVec(0.0f, 0.0f, true);
				t.Check(stRunSh.graph3P.mode == 1 && stRunSh.graph3P.lt == 10, "auto-grip shield while running should enter 1H + shield");
				t.CheckCanSwing("static shield walking swing", MoveMode::kWalking);
				t.CheckCanSwing("static shield erratic swing", MoveMode::kErratic);
				SetMoveVec(0.0f, 1.0f, false);
				SleepMs(100);
				UnequipItem(kIronShield, kLeftHandSlot);
				SettleMs(600);
				SetMoveVec(0.0f, 0.0f, true);
				t.Check(CaptureState().graph3P.mode == 0, "auto-revert from shield while walking should return to 2H");
				t.CheckCanSwing("static reverted from shield erratic swing", MoveMode::kErratic);

				// Off-hand dagger while running
				SetMoveVec(0.0f, 1.0f, true);
				SleepMs(120);
				EquipItemAndWait(kIronDagger, kLeftHandSlot);
				auto stRunDag = CaptureState();
				SetMoveVec(0.0f, 0.0f, true);
				t.Check(stRunDag.graph3P.mode == 1 && stRunDag.leftForm == kIronDagger, "auto-grip dagger while running should enter 1H + dagger");
				t.CheckCanSwing("static dagger walking swing", MoveMode::kWalking);
				t.CheckCanSwing("static dagger erratic swing", MoveMode::kErratic);
				SetMoveVec(0.0f, 1.0f, true);
				SleepMs(100);
				UnequipItem(kIronDagger, kLeftHandSlot);
				SettleMs(600);
				SetMoveVec(0.0f, 0.0f, true);
				t.Check(CaptureState().graph3P.mode == 0, "auto-revert from dagger while running should return to 2H");
				t.CheckCanSwing("static reverted from dagger erratic swing", MoveMode::kErratic);

				// Flames spell while running
				SetMoveVec(0.0f, 1.0f, true);
				SleepMs(120);
				EquipSpellAndWait(kFlamesSpell, kLeftHandSlot);
				auto stRunSp = CaptureState();
				SetMoveVec(0.0f, 0.0f, true);
				t.Check(stRunSp.graph3P.mode == 1 && stRunSp.leftForm == kFlamesSpell, "auto-grip Flames while running should enter 1H + Flames");
				t.CheckCanSwing("static Flames walking swing", MoveMode::kWalking);
				t.CheckCanSwing("static Flames erratic swing", MoveMode::kErratic);
				SetMoveVec(0.0f, 1.0f, true);
				SleepMs(100);
				UnequipSpell(kFlamesSpell, kLeftHandSlot);
				SettleMs(600);
				SetMoveVec(0.0f, 0.0f, true);
				t.Check(CaptureState().graph3P.mode == 0, "auto-revert from Flames while running should return to 2H");
				t.CheckCanSwing("static reverted from Flames erratic swing", MoveMode::kErratic);

				// Bound 2H: auto-grip equip/unequip while running for shield, dagger, and Flames + moving sheathe dispel
				ResetPlayerClean();
				SetSettings(false, true, false);
				CastBoundSpell(kBoundBattleaxeSpell, false);
				SettleMs(1500);

				// Bound + shield while running
				SetMoveVec(0.0f, 1.0f, true);
				SleepMs(120);
				EquipItemAndWait(kIronShield, kLeftHandSlot);
				auto stBSh = CaptureState();
				SetMoveVec(0.0f, 0.0f, true);
				t.Check(stBSh.graph3P.mode == 1 && stBSh.boundEffectCount == 1 && stBSh.graph3P.lt == 10,
					"bound 2H auto-grip shield while running should enter 1H without dispelling");
				t.CheckCanSwing("bound shield walking swing", MoveMode::kWalking);
				t.CheckCanSwing("bound shield erratic swing", MoveMode::kErratic);
				SetMoveVec(0.0f, 1.0f, true);
				SleepMs(100);
				UnequipItem(kIronShield, kLeftHandSlot);
				SettleMs(600);
				SetMoveVec(0.0f, 0.0f, true);
				t.Check(CaptureState().graph3P.mode == 0 && CaptureState().boundEffectCount == 1,
					"bound 2H auto-revert from shield while running should return to 2H");
				t.CheckCanSwing("bound reverted from shield erratic swing", MoveMode::kErratic);

				// Bound + dagger while running
				SetMoveVec(0.0f, 1.0f, true);
				SleepMs(120);
				EquipItemAndWait(kIronDagger, kLeftHandSlot);
				auto stBDag = CaptureState();
				SetMoveVec(0.0f, 0.0f, true);
				t.Check(stBDag.graph3P.mode == 1 && stBDag.boundEffectCount == 1 && stBDag.leftForm == kIronDagger,
					"bound 2H auto-grip dagger while running should enter 1H without dispelling");
				t.CheckCanSwing("bound dagger walking swing", MoveMode::kWalking);
				t.CheckCanSwing("bound dagger erratic swing", MoveMode::kErratic);
				SetMoveVec(0.0f, 1.0f, true);
				SleepMs(100);
				UnequipItem(kIronDagger, kLeftHandSlot);
				SettleMs(600);
				SetMoveVec(0.0f, 0.0f, true);
				t.Check(CaptureState().graph3P.mode == 0 && CaptureState().boundEffectCount == 1,
					"bound 2H auto-revert from dagger while running should return to 2H");
				t.CheckCanSwing("bound reverted from dagger erratic swing", MoveMode::kErratic);

				// Bound + Flames while running, then sheathe while running -> must dispel cleanly
				SetMoveVec(0.0f, 1.0f, true);
				SleepMs(120);
				EquipSpellAndWait(kFlamesSpell, kLeftHandSlot);
				auto stBSp = CaptureState();
				SetMoveVec(0.0f, 0.0f, true);
				t.Check(stBSp.graph3P.mode == 1 && stBSp.boundEffectCount == 1 && stBSp.leftForm == kFlamesSpell,
					"bound 2H auto-grip Flames while running should enter 1H without dispelling");
				t.CheckCanSwing("bound Flames walking swing", MoveMode::kWalking);
				t.CheckCanSwing("bound Flames erratic swing", MoveMode::kErratic);
				t.CheckBoundSheatheDispel("bound 2H + Flames running sheathe", true, false, kFlamesSpell, MoveMode::kRunning);
			} });

			// --- Full 16-loadout transition matrix helpers ---
			enum class HandKind
			{
				kEmpty,
				kWeapon,
				kSpell,
				kArmorOrLight,
				kBow
			};

			struct LoadoutSpec
			{
				const char*  name;
				HandKind     rightKind;
				RE::FormID   rightId;
				HandKind     leftKind;
				RE::FormID   leftId;
				std::int32_t expectedRt;
				std::int32_t expectedLt;
				bool         canSwingRight;
				bool         canBlockShield;
			};

			static const LoadoutSpec kAllLoadouts[] = {
				{ "fist_fist",    HandKind::kEmpty,  0,            HandKind::kEmpty,        0,             0,  0, true,  false },
				{ "spell_fist",   HandKind::kSpell,  kFlamesSpell, HandKind::kEmpty,        0,             9,  0, false, false },
				{ "fist_spell",   HandKind::kEmpty,  0,            HandKind::kSpell,        kFlamesSpell,  0,  9, true,  false },
				{ "spell_spell",  HandKind::kSpell,  kFlamesSpell, HandKind::kSpell,        kHealingSpell, 9,  9, false, false },
				{ "1h_fist",      HandKind::kWeapon, kIronSword,   HandKind::kEmpty,        0,             1,  0, true,  false },
				{ "fist_1h",      HandKind::kEmpty,  0,            HandKind::kWeapon,       kIronDagger,   0,  2, true,  false },
				{ "1h_spell",     HandKind::kWeapon, kIronSword,   HandKind::kSpell,        kFlamesSpell,  1,  9, true,  false },
				{ "spell_1h",     HandKind::kSpell,  kFlamesSpell, HandKind::kWeapon,       kIronDagger,   9,  2, false, false },
				{ "1h_1h",        HandKind::kWeapon, kIronSword,   HandKind::kWeapon,       kIronDagger,   1,  2, true,  false },
				{ "1h_torch",     HandKind::kWeapon, kIronSword,   HandKind::kArmorOrLight, kTorch,        1, 11, true,  false },
				{ "shield_fist",  HandKind::kEmpty,  0,            HandKind::kArmorOrLight, kIronShield,   0, 10, true,  true  },
				{ "shield_1h",    HandKind::kWeapon, kIronSword,   HandKind::kArmorOrLight, kIronShield,   1, 10, true,  true  },
				{ "shield_spell", HandKind::kSpell,  kFlamesSpell, HandKind::kArmorOrLight, kIronShield,   9, 10, false, true  },
				{ "torch_fist",   HandKind::kEmpty,  0,            HandKind::kArmorOrLight, kTorch,        0, 11, true,  false },
				{ "torch_spell",  HandKind::kSpell,  kFlamesSpell, HandKind::kArmorOrLight, kTorch,        9, 11, false, false },
				{ "bow",          HandKind::kBow,    kHuntingBow,  HandKind::kEmpty,        0,             7,  7, false, false },
			};

			auto applyTargetLoadout = [](const LoadoutSpec& L, RE::FormID source2HId, bool unequipSourceFirst) {
				if (unequipSourceFirst && source2HId != 0) {
					UnequipItemAndWait(source2HId, 0);
				}
				if (L.rightKind == HandKind::kBow) {
					EquipItemAndWait(L.rightId, kBothHandsSlot);
					return;
				}
				if (L.rightKind == HandKind::kWeapon) {
					EquipItemAndWait(L.rightId, kRightHandSlot);
				} else if (L.rightKind == HandKind::kSpell) {
					EquipSpellAndWait(L.rightId, kRightHandSlot);
				} else if (!unequipSourceFirst && source2HId != 0) {
					if (L.leftKind == HandKind::kWeapon || L.leftKind == HandKind::kArmorOrLight) {
						EquipItemAndWait(L.leftId, kLeftHandSlot);
					} else if (L.leftKind == HandKind::kSpell) {
						EquipSpellAndWait(L.leftId, kLeftHandSlot);
					}
					auto cur = CaptureState();
					if (cur.rightForm == source2HId) {
						UnequipItemAndWait(source2HId, 0);
					}
					return;
				}

				if (L.leftKind == HandKind::kWeapon || L.leftKind == HandKind::kArmorOrLight) {
					EquipItemAndWait(L.leftId, kLeftHandSlot);
				} else if (L.leftKind == HandKind::kSpell) {
					EquipSpellAndWait(L.leftId, kLeftHandSlot);
				}
			};

			auto verifyTargetLoadout = [](TestContext& t, const std::string& label, const LoadoutSpec& L, bool expectBoundDispelled) {
				auto st = CaptureState();
				if (st.weaponState != 3) {
					DrawAndWait(true);
					SleepMs(150);
					st = CaptureState();
				}
				t.Check(st.graph3P.mode == 0, label + ": iGripSwitchMode should be 0");
				t.Check(st.modState.tracked == 0 && st.modState.armed == 0, label + ": modState tracked/armed should be 0");
				if (expectBoundDispelled) {
					t.Check(st.boundEffectCount == 0,
						label + ": bound effect must be dispelled (boundEffectCount=" + std::to_string(st.boundEffectCount) + ")");
					t.Check(st.boundInventoryCount == 0,
						label + ": bound weapon must be removed from inventory (boundInventoryCount=" + std::to_string(st.boundInventoryCount) + ")");
				}
				t.Check(st.rightForm == L.rightId,
					label + ": rightForm mismatch (got '" + st.rightName + "')");
				if (L.rightKind != HandKind::kBow) {
					t.Check(st.leftForm == L.leftId,
						label + ": leftForm mismatch (got '" + st.leftName + "')");
				}
				t.Check(st.graph3P.rt == L.expectedRt,
					label + ": expected 3P rt=" + std::to_string(L.expectedRt) + ", got " + std::to_string(st.graph3P.rt));
				t.Check(st.graph3P.lt == L.expectedLt,
					label + ": expected 3P lt=" + std::to_string(L.expectedLt) + ", got " + std::to_string(st.graph3P.lt));
				t.Check(st.graph1P.rt == L.expectedRt,
					label + ": expected 1P rt=" + std::to_string(L.expectedRt) + ", got " + std::to_string(st.graph1P.rt));
				t.Check(st.graph1P.lt == L.expectedLt,
					label + ": expected 1P lt=" + std::to_string(L.expectedLt) + ", got " + std::to_string(st.graph1P.lt));
				t.CheckRenderedModels(st, label + " [equip]");
				// Functional action verification for EVERY equipped hand (catches false-positive "equipped but acts like fist")
				if (L.rightKind == HandKind::kBow) {
					t.CheckCanDrawBow(label + " bow draw");
				} else {
					if (L.rightKind == HandKind::kWeapon) {
						t.CheckCanSwing(label + " R-weapon swing", MoveMode::kStanding);
					} else if (L.rightKind == HandKind::kEmpty) {
						t.CheckCanSwing(label + " R-fist swing", MoveMode::kStanding);
					} else if (L.rightKind == HandKind::kSpell) {
						t.CheckCanCastSpell(label + " R-spell cast", false);
					}

					if (L.leftKind == HandKind::kWeapon) {
						t.CheckCanSwingLeft(label + " L-weapon swing");
					} else if (L.leftKind == HandKind::kEmpty && L.rightKind == HandKind::kEmpty) {
						t.CheckCanSwingLeft(label + " L-fist swing");
					} else if (L.leftKind == HandKind::kSpell) {
						t.CheckCanCastSpell(label + " L-spell cast", true);
					} else if (L.leftId == kIronShield) {
						t.CheckCanBlock(label + " L-shield block");
					} else if (L.leftId == kTorch) {
						t.CheckCanBlock(label + " L-torch block");
					}
				}
			};

			suite.push_back({ "25_loadout_matrix_from_2h_mode", [=](TestContext& t) {
				for (const auto& L : kAllLoadouts) {
					ResetPlayerClean();
					SetSettings(false, false, false);
					EquipItemAndWait(kIronWarhammer, kBothHandsSlot);
					DrawAndWait(true);
					applyTargetLoadout(L, kIronWarhammer, false);
					SleepMs(200);
					verifyTargetLoadout(t, std::string("2H->") + L.name, L, false);
				}
			} });

			suite.push_back({ "26_loadout_matrix_from_1h_mode", [=](TestContext& t) {
				for (const auto& L : kAllLoadouts) {
					ResetPlayerClean();
					SetSettings(true, true, false);
					EquipItemAndWait(kIronWarhammer, kBothHandsSlot);
					DrawAndWait(true);
					ToggleGrip();
					SettleMs(350);
					applyTargetLoadout(L, kIronWarhammer, false);
					SleepMs(200);
					verifyTargetLoadout(t, std::string("1H->") + L.name, L, false);
				}
			} });

			suite.push_back({ "27_loadout_matrix_unequip_then_equip", [=](TestContext& t) {
				for (bool startIn1H : { false, true }) {
					const std::string prefix = startIn1H ? "1H_unequip->" : "2H_unequip->";
					for (const auto& L : kAllLoadouts) {
						ResetPlayerClean();
						SetSettings(true, true, false);
						EquipItemAndWait(kIronWarhammer, kBothHandsSlot);
						DrawAndWait(true);
						if (startIn1H) {
							ToggleGrip();
							SettleMs(350);
						}
						applyTargetLoadout(L, kIronWarhammer, true);
						SleepMs(200);
						verifyTargetLoadout(t, prefix + L.name, L, false);
					}
				}
			} });

			suite.push_back({ "28_bound_2h_dispel_and_loadout_matrix", [=](TestContext& t) {
				auto summonBound2H = [](bool a_fromLeft = false) -> RE::FormID {
					const auto mark = EventMark();
					CastBoundSpell(kBoundBattleaxeSpell, a_fromLeft);
					if (WaitForEvent("weaponDraw", 2500, mark)) {
						const auto post = EventMark();
						WaitForEvent("attackStop", 2500, post);
					}
					SleepMs(250);
					return CaptureState().rightForm;
				};

				// Part A: Concrete dispel + re-draw check across ALL off-hand types & both sheathOnHip modes
				struct BoundOffhandCase
				{
					const char* label;
					HandKind    kind;
					RE::FormID  leftId;
				};
				const BoundOffhandCase offhandCases[] = {
					{ "empty",  HandKind::kEmpty,        0            },
					{ "shield", HandKind::kArmorOrLight, kIronShield  },
					{ "torch",  HandKind::kArmorOrLight, kTorch       },
					{ "spell",  HandKind::kSpell,        kFlamesSpell },
					{ "dagger", HandKind::kWeapon,       kIronDagger  },
				};
				for (bool castFromLeft : { true, false }) {
					for (bool autoGrip : { true, false }) {
						for (bool sheathOnHip : { false, true }) {
							for (const auto& oc : offhandCases) {
								if (!autoGrip && oc.leftId != kIronShield) {
									continue;  // cover manual-1H + shield dispel/re-draw in both hip & back modes
								}
								if (!castFromLeft && !sheathOnHip && oc.kind == HandKind::kEmpty) {
									continue;
								}
								ResetPlayerClean();
								SetSettings(true, autoGrip, sheathOnHip);
								summonBound2H(castFromLeft);
								if (!autoGrip || oc.kind == HandKind::kEmpty) {
									ToggleGrip();
									SettleMs(350);
								}
								if (oc.kind == HandKind::kSpell) {
									EquipSpellAndWait(oc.leftId, kLeftHandSlot);
								} else if (oc.kind != HandKind::kEmpty) {
									EquipItemAndWait(oc.leftId, kLeftHandSlot);
								}
								const std::string tag = std::string(castFromLeft ? "bound(L-cast) " : "bound(R-cast) ") +
									(autoGrip ? "auto 1H+" : "manual 1H+") +
									oc.label + (sheathOnHip ? " (hip)" : " (back)");
								t.CheckBoundSheatheDispel(tag, true, sheathOnHip, oc.leftId, MoveMode::kStanding);
							}
						}
					}
				}

				// Part B: Bound 2H (from 2H mode and 1H mode) -> full 16-loadout transitions
				for (bool startIn1H : { false, true }) {
					const std::string prefix = startIn1H ? "bound1H->" : "bound2H->";
					for (const auto& L : kAllLoadouts) {
						ResetPlayerClean();
						SetSettings(false, startIn1H, false);
						const RE::FormID boundId = summonBound2H();
						if (startIn1H) {
							ToggleGrip();
							SettleMs(350);
						}
						applyTargetLoadout(L, boundId, false);
						SettleMs(250);
						verifyTargetLoadout(t, prefix + L.name, L, true);
					}
				}
			} });

			// 29. Left spell -> unequip left spell -> equip Left+Right spell in 1 go (bound 2H and static 2H)
			suite.push_back({ "29_equip_left_then_right_spell_in_one_go", [=](TestContext& t) {
				auto runCase = [&](const std::string& label, bool isBound, RE::FormID spellId, bool castBoundFromLeft) {
					ResetPlayerClean();
					SetSettings(false, true, false);  // autoGripSwitch=true, sheathOnHip=false
					if (isBound) {
						CastBoundSpell(kBoundBattleaxeSpell, castBoundFromLeft);
						SettleMs(1400);
					} else {
						EquipItemAndWait(kIronWarhammer, kBothHandsSlot);
						DrawAndWait(true);
					}
					SleepMs(250);

					// Step 1: equip spell in left hand (auto-grips to 1H)
					EquipSpellAndWait(spellId, kLeftHandSlot);
					SettleMs(250);
					auto st1 = CaptureState();
					t.Check(st1.graph3P.mode == 1, label + ": expected 1H mode after left spell");
					t.Check(st1.graph3P.lt == 9, label + ": expected lt=9 after left spell");

					// Step 2: unequip left-hand spell (auto-reverts to 2H)
					UnequipSpell(spellId, kLeftHandSlot);
					SettleMs(700);

					// Step 3: equip spell in Left AND Right hand in 1 go (~200ms apart, matching L+R menu click)
					EquipSpell(spellId, kLeftHandSlot);
					SleepMs(200);
					EquipSpell(spellId, kRightHandSlot);
					SettleMs(600);

					auto st2 = CaptureState();
					t.Check(st2.graph3P.mode == 0, label + ": mode should be 0 after dual-spell equip");
					t.Check(st2.modState.tracked == 0 && st2.modState.armed == 0, label + ": tracked/armed should be 0");
					if (isBound) {
						t.Check(st2.boundEffectCount == 0, label + ": bound effect must be dispelled");
						t.Check(st2.boundInventoryCount == 0, label + ": bound weapon must be removed from inventory");
						t.Check(st2.bones3P.weaponHand == 0, label + ": 3P weaponHand must be 0 after dispel");
					}
					t.Check(st2.rightForm == spellId, label + ": right hand should hold target spell");
					t.Check(st2.leftForm == spellId, label + ": left hand should hold target spell");
					t.Check(st2.graph3P.rt == 9, label + ": expected 3P rt=9, got " + std::to_string(st2.graph3P.rt));
					t.Check(st2.graph3P.lt == 9, label + ": expected 3P lt=9 (not fist!), got " + std::to_string(st2.graph3P.lt));
					if (spellId == kFlamesSpell) {
						t.CheckCanCastSpell(label + " R-spell cast", false);
						t.CheckCanCastSpell(label + " L-spell cast", true);
					}

					// Step 4 (bound only): re-summon Bound Battleaxe a second time and verify 3P + 1P model renders!
					if (isBound) {
						CastBoundSpell(kBoundBattleaxeSpell, castBoundFromLeft);
						SettleMs(1800);
						auto st3 = CaptureState();
						t.Check(st3.rightForm == 0x00058F5E, label + " re-summon: right hand should hold Bound Battleaxe");
						t.Check(st3.boundEffectCount == 1, label + " re-summon: expected 1 active bound effect, got " + std::to_string(st3.boundEffectCount));
						t.Check(st3.boundInventoryCount == 1, label + " re-summon: expected 1 bound weapon in inventory, got " + std::to_string(st3.boundInventoryCount));
						t.Check(st3.bones3P.weaponHand > 0, label + " re-summon: 3P Weapon hand bone has no rendered model (weaponHand=0)!");
						t.Check(st3.bones1P.weaponHand > 0, label + " re-summon: 1P Weapon hand bone has no rendered model (weaponHand=0)!");
						t.CheckCanSwing(label + " re-summon 2H swing", false);
					}
				};
				runCase("bound2H(L) Flames L->unequip->L+R->resummon", true, kFlamesSpell, true);
				runCase("bound2H(L) BoundSpell L->unequip->L+R->resummon", true, kBoundBattleaxeSpell, true);
				runCase("static2H Flames L->unequip->L+R", false, kFlamesSpell, false);
			} });
			// Helper lambdas for rapid menu-burst equip/unequip (left/right hand)
			auto equipLeftItem = [](HandKind kind, RE::FormID id) {
				if (kind == HandKind::kSpell) {
					EquipSpell(id, kLeftHandSlot);
				} else if (kind == HandKind::kWeapon) {
					EquipItem(id, kLeftHandSlot);
				} else if (kind == HandKind::kArmorOrLight) {
					EquipItem(id, 0);
				}
			};
			auto unequipLeftItem = [](HandKind kind, RE::FormID id) {
				if (kind == HandKind::kSpell) {
					UnequipSpell(id, kLeftHandSlot);
				} else if (kind == HandKind::kWeapon) {
					UnequipItem(id, kLeftHandSlot);
				} else if (kind == HandKind::kArmorOrLight) {
					UnequipItem(id, 0);
				}
			};
			auto equipRightItem = [](HandKind kind, RE::FormID id) {
				if (kind == HandKind::kSpell) {
					EquipSpell(id, kRightHandSlot);
				} else if (kind == HandKind::kWeapon) {
					EquipItem(id, kRightHandSlot);
				}
			};
			auto setup2HSource = [](bool isBound) {
				ResetPlayerClean();
				SetSettings(false, true, false); // autoGripSwitch=true, sheathOnHip=false
				if (isBound) {
					CastBoundSpell(kBoundBattleaxeSpell, true);
					SettleMs(1600);
				} else {
					EquipItemAndWait(kIronWarhammer, kBothHandsSlot);
					DrawAndWait(true);
				}
				SleepMs(200);
			};

			static const LoadoutSpec kLeftRightBurstPairs[] = {
				{ "1h_torch",     HandKind::kWeapon, kIronSword,   HandKind::kArmorOrLight, kTorch,       1, 11, true,  false },
				{ "torch_spell",  HandKind::kSpell,  kFlamesSpell, HandKind::kArmorOrLight, kTorch,       9, 11, false, false },
				{ "shield_1h",    HandKind::kWeapon, kIronSword,   HandKind::kArmorOrLight, kIronShield,  1, 10, true,  true  },
				{ "shield_spell", HandKind::kSpell,  kFlamesSpell, HandKind::kArmorOrLight, kIronShield,  9, 10, false, true  },
				{ "1h_1h",        HandKind::kWeapon, kIronSword,   HandKind::kWeapon,       kIronDagger,  1,  2, true,  false },
				{ "spell_1h",     HandKind::kSpell,  kFlamesSpell, HandKind::kWeapon,       kIronDagger,  9,  2, false, false },
				{ "1h_spell",     HandKind::kWeapon, kIronSword,   HandKind::kSpell,        kFlamesSpell, 1,  9, true,  false },
				{ "spell_spell",  HandKind::kSpell,  kFlamesSpell, HandKind::kSpell,        kFlamesSpell, 9,  9, false, false },
			};

			// 30. 2H -> equip Left (auto-1H) -> unequip Left (auto-2H) -> equip Left + Right in 1 go (all 8 pairs x static/bound)
			suite.push_back({ "30_left_unequip_reequip_with_right_matrix", [=](TestContext& t) {
				for (bool isBound : { false, true }) {
					const std::string src = isBound ? "bound2H" : "static2H";
					for (const auto& L : kLeftRightBurstPairs) {
						const std::string label = src + " burst->" + L.name;
						setup2HSource(isBound);

						// Step 1: equip Left (auto-grips to 1H)
						equipLeftItem(L.leftKind, L.leftId);
						SettleMs(350);
						auto st1 = CaptureState();
						t.Check(st1.graph3P.mode == 1, label + ": expected 1H mode after left equip");

						// Step 2: unequip Left (auto-reverts to 2H)
						unequipLeftItem(L.leftKind, L.leftId);
						SettleMs(700);

						// Step 3: re-equip Left + equip Right in 1 go (~200ms apart)
						equipLeftItem(L.leftKind, L.leftId);
						SleepMs(200);
						equipRightItem(L.rightKind, L.rightId);
						SettleMs(900);

						verifyTargetLoadout(t, label, L, isBound);
					}
				}
			} });

			// 31. Direct right-hand replace from 1H mode + cross-item swap + reverse-order burst
			suite.push_back({ "31_direct_1h_right_replace_and_cross_swap", [=](TestContext& t) {
				// Part A: Direct right-hand replace while in 1H mode (no unequip in between)
				for (bool isBound : { false, true }) {
					const std::string src = isBound ? "bound2H" : "static2H";
					for (const auto& L : kLeftRightBurstPairs) {
						const std::string label = src + " direct1H->" + L.name;
						setup2HSource(isBound);

						equipLeftItem(L.leftKind, L.leftId);
						SettleMs(350);
						equipRightItem(L.rightKind, L.rightId);
						SettleMs(900);

						verifyTargetLoadout(t, label, L, isBound);
					}
				}

				// Part B: Cross-item swap in 1 go (Left1 -> unequip Left1 -> DIFFERENT Left2 + Right)
				struct CrossSwap {
					HandKind    l1Kind;
					RE::FormID  l1Id;
					LoadoutSpec target;
				};
				static const CrossSwap kCrossSwaps[] = {
					{ HandKind::kArmorOrLight, kTorch,       { "torch_to_shield_1h",   HandKind::kWeapon, kIronSword,   HandKind::kArmorOrLight, kIronShield,  1, 10, true,  true  } },
					{ HandKind::kArmorOrLight, kIronShield,  { "shield_to_torch_spl",  HandKind::kSpell,  kFlamesSpell, HandKind::kArmorOrLight, kTorch,       9, 11, false, false } },
					{ HandKind::kSpell,        kFlamesSpell, { "spell_to_1h_1h",       HandKind::kWeapon, kIronSword,   HandKind::kWeapon,       kIronDagger,  1,  2, true,  false } },
					{ HandKind::kWeapon,       kIronDagger,  { "1h_to_torch_1h",       HandKind::kWeapon, kIronSword,   HandKind::kArmorOrLight, kTorch,       1, 11, true,  false } },
				};
				for (bool isBound : { false, true }) {
					const std::string src = isBound ? "bound2H" : "static2H";
					for (const auto& cs : kCrossSwaps) {
						const std::string label = src + " cross->" + cs.target.name;
						setup2HSource(isBound);

						equipLeftItem(cs.l1Kind, cs.l1Id);
						SettleMs(350);
						unequipLeftItem(cs.l1Kind, cs.l1Id);
						SettleMs(700);
						equipLeftItem(cs.target.leftKind, cs.target.leftId);
						SleepMs(200);
						equipRightItem(cs.target.rightKind, cs.target.rightId);
						SettleMs(900);

						verifyTargetLoadout(t, label, cs.target, isBound);
					}
				}

				// Part C: Reverse-order burst (Left -> unequip Left -> Right FIRST, then Left ~200ms later)
				for (const auto& L : kLeftRightBurstPairs) {
					const std::string label = std::string("static2H revburst->") + L.name;
					setup2HSource(false);

					equipLeftItem(L.leftKind, L.leftId);
					SettleMs(350);
					unequipLeftItem(L.leftKind, L.leftId);
					SettleMs(700);
					equipRightItem(L.rightKind, L.rightId);
					SleepMs(200);
					equipLeftItem(L.leftKind, L.leftId);
					SettleMs(900);

					verifyTargetLoadout(t, label, L, false);
				}
			} });

			suite.push_back({ "32_locomotion_torch_equip_and_re_equip_2h", [](TestContext& t) {
				// Part A: Drawn 2H weapon while running -> equip Torch (auto-grip) -> must NOT stay in 2H hold/locomotion clip
				struct Source2H {
					const char*  name;
					RE::FormID   weapId;
					bool         isBound;
					std::int32_t expected2HRt;
				};
				static constexpr Source2H kSources[] = {
					{ "warhammer", kIronWarhammer, false, 6 },
					{ "greatsword", kIronGreatsword, false, 5 },
					{ "bound_axe", 0, true, 6 },
				};
				for (const auto& src : kSources) {
					ResetPlayerClean();
					SetSettings(false, true, false);
					if (src.isBound) {
						CastBoundSpell(kBoundBattleaxeSpell, false);
						SettleMs(1200);
					} else {
						EquipItem(src.weapId, kBothHandsSlot);
						SettleMs(250);
						DrawAndWait(true);
					}

					SetMoveVec(0.0f, 1.0f, true);
					SleepMs(250);
					EquipItem(kTorch, kLeftHandSlot);
					SettleMs(700);
					auto stRun = CaptureState();
					SetMoveVec(0.0f, 0.0f, true);

					const std::string pfx = std::string("BugA running+torch ") + src.name;
					t.Check(stRun.graph3P.mode == 1, pfx + ": expected 1H mode=1");
					t.Check(stRun.leftForm == kTorch, pfx + ": torch should be equipped in left hand");
					t.Check(stRun.speed > 40.0f, pfx + ": expected running Speed>40, got " + std::to_string(stRun.speed));
					t.Check(!ClipsContainAny(stRun.graph3P.clips, { "2hm_", "2hw_", "2hc_" }),
						pfx + ": 2H locomotion/hold clip still active while running after equipping torch");
					t.CheckNoH2H(stRun, pfx);
					t.CheckRenderedModels(stRun, pfx);
				}

				// Part B: 2H in 1H grip with Torch/Flames/Shield -> take off left-hand AND take off 2H ->
				// equip 2H weapon while running -> must play 2H locomotion clip immediately (not 1H/H2H until stopping)
				struct LeftKindItem {
					const char* name;
					RE::FormID  id;
					bool        isSpell;
				};
				static constexpr LeftKindItem kLeftItems[] = {
					{ "torch", kTorch, false },
					{ "flames", kFlamesSpell, true },
					{ "shield", kIronShield, false },
				};
				for (bool rememberGrip : { false, true }) {
					for (const auto& li : kLeftItems) {
						ResetPlayerClean();
						SetSettings(rememberGrip, true, false);
						EquipItem(kIronWarhammer, kBothHandsSlot);
						SettleMs(250);
						DrawAndWait(true);

						if (li.isSpell) {
							EquipSpell(li.id, kLeftHandSlot);
						} else {
							EquipItem(li.id, kLeftHandSlot);
						}
						SleepMs(450);

						// Take off everything (left-hand item AND 2H weapon)
						if (li.isSpell) {
							UnequipSpell(li.id, kLeftHandSlot);
						} else {
							UnequipItem(li.id, kLeftHandSlot);
						}
						SleepMs(250);
						UnequipItem(kIronWarhammer, kBothHandsSlot);
						SettleMs(450);

						// While running (in combat stance), equip 2H weapon again
						DrawAndWait(true);
						SetMoveVec(0.0f, 1.0f, true);
						SleepMs(250);
						EquipItem(kIronWarhammer, kBothHandsSlot);
						SettleMs(1200);
						auto stReequip = CaptureState();
						SetMoveVec(0.0f, 0.0f, true);

						const std::string pfx = std::string("BugB strip(") + li.name + ",rem=" +
							(rememberGrip ? "1" : "0") + ")->run+equip2H";
						t.Check(stReequip.rightForm == kIronWarhammer, pfx + ": warhammer should be equipped");
						t.Check(stReequip.graph3P.mode == 0, pfx + ": expected 2H mode=0 after stripping all");
						t.Check(stReequip.graph3P.rt == 6, pfx + ": expected 3P rt=6 (2HW)");
						t.Check(stReequip.speed > 40.0f, pfx + ": expected running Speed>40, got " + std::to_string(stReequip.speed));
						t.Check(!ClipsContainAny(stReequip.graph3P.clips, { "1hm_", "h2h_", "handtohand" }),
							pfx + ": non-2H clip active while running after re-equipping 2H");
						t.Check(ClipsContainAny(stReequip.graph3P.clips, { "2hw_", "2hm_" }),
							pfx + ": expected 2H locomotion/hold clip while running after re-equipping 2H");
						t.CheckRenderedModels(stReequip, pfx);
					}
				}
			} });
			suite.push_back({ "33_lmb_draw_and_rapid_sheathe_stress", [](TestContext& t) {
				auto pressAttackButton = []() {
					auto send = [](float a_val, float a_held) {
						RunOnGameThread([a_val, a_held] {
							auto* pc = RE::PlayerControls::GetSingleton();
							auto* abh = pc ? pc->attackBlockHandler : nullptr;
							auto* ue = RE::UserEvents::GetSingleton();
							if (!abh || !ue) {
								return;
							}
							if (auto* ev = RE::ButtonEvent::Create(
									RE::INPUT_DEVICE::kMouse, ue->rightAttack, 0, a_val, a_held)) {
								if (abh->CanProcess(ev)) {
									abh->ProcessButton(ev, &pc->data);
								}
								delete ev;
							}
						});
					};
					send(1.0f, 0.0f);
					SleepMs(40);
					send(1.0f, 0.04f);
					SleepMs(40);
					send(0.0f, 0.08f);
				};

				// Part A: Drawing via AttackBlockHandler::ProcessButton (LMB) while sheathed with sheathOnHip=false
				// must play 2H back-draw (rt=5/6), never 1H draw (rt=4).
				struct OffhandCase {
					const char* name;
					RE::FormID  id;
					bool        isSpell;
				};
				static constexpr OffhandCase kLmbOffhands[] = {
					{ "flames", kFlamesSpell, true },
					{ "torch",  kTorch,       false },
					{ "shield", kIronShield,  false },
				};
				static constexpr OffhandCase kOffhands[] = {
					{ "dagger", kIronDagger, false },
					{ "flames", kFlamesSpell, true },
					{ "torch",  kTorch,       false },
					{ "shield", kIronShield,  false },
				};
				for (const auto& oh : kLmbOffhands) {
					ResetPlayerClean();
					SetSettings(false, true, false);

					EquipItem(kIronWarhammer, kBothHandsSlot);
					SettleMs(250);
					DrawAndWait(true);
					if (oh.isSpell) {
						EquipSpell(oh.id, kLeftHandSlot);
					} else {
						EquipItem(oh.id, kLeftHandSlot);
					}
					SleepMs(1200);

					// Sheathe cleanly
						DrawAndWait(false);
						SettleMs(600);

						// Draw via LMB (AttackBlockHandler::ProcessButton)
						const auto mark = EventMark();
						pressAttackButton();
						const bool drew = WaitForEvent("weaponDraw", 2500, mark);
						SleepMs(1100);

						const std::string pfx = std::string("LMB-draw(") + oh.name + ")";
						t.Check(drew, pfx + ": weaponDraw did not fire from AttackBlockHandler::ProcessButton");

						auto evs = GetEventsSnapshot();
						std::int32_t drawRt = -1;
						for (std::size_t i = mark; i < evs.size(); ++i) {
							if (evs[i].tag == "BeginWeaponDraw") {
								drawRt = evs[i].rt;
								break;
							}
						}
						auto st = CaptureState();
						if (st.modState.iedDrawAnimActive) {
							t.Check(drawRt >= 1 && drawRt <= 4,
								pfx + ": expected 1H Weapon Styles draw BeginWeaponDraw rt=1..4, got rt=" + std::to_string(drawRt));
						} else {
							t.Check(drawRt == 5 || drawRt == 6,
								pfx + ": expected 2H back-draw BeginWeaponDraw rt=5/6, got rt=" + std::to_string(drawRt));
						}
						t.Check(st.weaponState == static_cast<int>(RE::WEAPON_STATE::kDrawn),
							pfx + ": expected kDrawn after LMB draw");
						t.Check(st.graph3P.mode == 1, pfx + ": expected 3P mode=1 after back-draw completes");
						t.CheckNoH2H(st, pfx);
						t.CheckRenderedModels(st, pfx);
				}

				// Part B: Rapid sheathe/unsheathe stress in 1P + camera toggle to 3P (no missed/stacked sheathes)
				for (const auto& oh : kOffhands) {
					ResetPlayerClean();
					SetSettings(false, true, false);
					SetCamera(true);
					SleepMs(150);

					EquipItem(kIronWarhammer, kBothHandsSlot);
					SettleMs(250);
					DrawAndWait(true);
					if (oh.isSpell) {
						EquipSpell(oh.id, kLeftHandSlot);
					} else {
						EquipItem(oh.id, kLeftHandSlot);
					}
					SleepMs(450);

					// Repeated full sheathe/draw cycles in 1P, then toggle to 3P and verify clean state (no stacking)
					for (int cycle = 0; cycle < 2; ++cycle) {
						DrawAndWait(false);
						SleepMs(100);
						DrawAndWait(true);
						SleepMs(100);
					}
					DrawAndWait(false);
					SleepMs(200);

					SetCamera(false);
					SettleMs(300);

					const std::string pfx = std::string("RapidSheathe(") + oh.name + ")";
					auto stSheathed = CaptureState();
					t.Check(stSheathed.weaponState == static_cast<int>(RE::WEAPON_STATE::kSheathed),
						pfx + ": expected kSheathed after 3x 1P sheathe/draw cycles, got ws=" +
						std::to_string(stSheathed.weaponState));
					// Single draw must reach kDrawn with weapon in hand (no stacking)
					DrawAndWait(true);
					SettleMs(400);
					auto stDrawn = CaptureState();
					t.Check(stDrawn.weaponState == static_cast<int>(RE::WEAPON_STATE::kDrawn),
						pfx + ": single draw after rapid sheathe did not reach kDrawn, got ws=" +
						std::to_string(stDrawn.weaponState));
					t.Check(stDrawn.bones3P.weaponHand > 0,
						pfx + ": 3P weapon missing from hand after single draw");
					t.Check(stDrawn.graph3P.mode == 1, pfx + ": expected 1H mode=1 after single draw");
				}
			} });
			suite.push_back({ "34_left_hand_2h_loadouts", [](TestContext& t) {
				// A. Fist (R) + 2H Warhammer (L)
				{
					ResetPlayerClean();
					SetSettings(false, true, false);
					EquipItem(kIronWarhammer, kLeftHandSlot);
					SettleMs(300);
					DrawAndWait(true);
					SettleMs(350);

					auto st = CaptureState();
					t.Check(st.rightForm == 0, "Fist+2H(L): expected empty right hand");
					t.Check(st.leftForm == kIronWarhammer, "Fist+2H(L): expected Iron Warhammer in left hand");
					t.Check(st.graph3P.rt == 0 && st.graph1P.rt == 0, "Fist+2H(L): expected rt=0 in 3P/1P");
					t.Check(st.graph3P.lt == 4 && st.graph1P.lt == 4,
						"Fist+2H(L): expected lt=4 (1H mace remap) in 3P/1P, got 3P=" +
						std::to_string(st.graph3P.lt) + " 1P=" + std::to_string(st.graph1P.lt));
					t.Check(st.leftWeaponSpeedMult > 0.1f && st.leftWeaponSpeedMult < 0.99f,
						"Fist+2H(L): expected scaled leftWeaponSpeedMult < 0.99, got " +
						std::to_string(st.leftWeaponSpeedMult));
					t.CheckRenderedModels(st, "Fist+2H(L)");
					t.CheckCanSwing("Fist+2H(L) right fist", false);
					t.CheckCanSwingLeftButton("Fist+2H(L) left 2H");

					DrawAndWait(false);
					SettleMs(300);
					DrawAndWait(true);
					SettleMs(350);
					auto stRedraw = CaptureState();
					t.Check(stRedraw.graph3P.lt == 4 && stRedraw.graph1P.lt == 4,
						"Fist+2H(L) redraw: expected lt=4 in 3P/1P");
					t.CheckRenderedModels(stRedraw, "Fist+2H(L) redraw");

					UnequipItemAndWait(kIronWarhammer, kLeftHandSlot);
					SettleMs(300);
					auto stAfter = CaptureState();
					t.Check(stAfter.leftForm == 0, "Fist+2H(L) unequip: left hand still occupied");
					t.Check(stAfter.leftWeaponSpeedMult >= 0.99f || stAfter.leftWeaponSpeedMult == 0.0f,
						"Fist+2H(L) unequip: leftWeaponSpeedMult not restored");
				}

				// B. 1H Sword (R) + 2H Warhammer (L)
				{
					ResetPlayerClean();
					SetSettings(false, true, false);
					EquipItem(kIronSword, kRightHandSlot);
					SleepMs(200);
					EquipItem(kIronWarhammer, kLeftHandSlot);
					SettleMs(300);
					DrawAndWait(true);
					SettleMs(350);

					auto st = CaptureState();
					t.Check(st.rightForm == kIronSword && st.leftForm == kIronWarhammer,
						"1H+2H(L): expected Iron Sword (R) + Iron Warhammer (L)");
					t.Check(st.graph3P.rt == 1 && st.graph1P.rt == 1, "1H+2H(L): expected rt=1");
					t.Check(st.graph3P.lt == 4 && st.graph1P.lt == 4,
						"1H+2H(L): expected lt=4 in 3P/1P, got 3P=" +
						std::to_string(st.graph3P.lt) + " 1P=" + std::to_string(st.graph1P.lt));
					t.Check(st.leftWeaponSpeedMult > 0.1f && st.leftWeaponSpeedMult < 0.99f,
						"1H+2H(L): expected scaled leftWeaponSpeedMult < 0.99");
					t.CheckNoH2H(st, "1H+2H(L)");
					t.CheckRenderedModels(st, "1H+2H(L)");
					t.CheckCanSwing("1H+2H(L) right 1H", true);
					t.CheckCanSwingLeftButton("1H+2H(L) left 2H");
					t.CheckCanDualAttackButton("1H+2H(L) dual");
				}

				// C. Flames Spell (R) + 2H Warhammer (L)
				{
					ResetPlayerClean();
					SetSettings(false, true, false);
					EquipSpell(kFlamesSpell, kRightHandSlot);
					SleepMs(200);
					EquipItem(kIronWarhammer, kLeftHandSlot);
					SettleMs(300);
					DrawAndWait(true);
					SettleMs(350);

					auto st = CaptureState();
					t.Check(st.rightForm == kFlamesSpell && st.leftForm == kIronWarhammer,
						"Spell+2H(L): expected Flames (R) + Iron Warhammer (L)");
					t.Check(st.graph3P.rt == 9 && st.graph1P.rt == 9, "Spell+2H(L): expected rt=9");
					t.Check(st.graph3P.lt == 4 && st.graph1P.lt == 4,
						"Spell+2H(L): expected lt=4 in 3P/1P, got 3P=" +
						std::to_string(st.graph3P.lt) + " 1P=" + std::to_string(st.graph1P.lt));
					t.CheckRenderedModels(st, "Spell+2H(L)");
					t.CheckCanCastSpell("Spell+2H(L) right flames", false);
					t.CheckCanSwingLeftButton("Spell+2H(L) left 2H");
					// Verify unbound left-hand standing/directional power attack plays at scaled 2H speed (not hardcoded 1.0x)
					{
						for (int w = 0; w < 30; ++w) {
							bool idle = true;
							RunOnGameThread([&] {
								auto* p = RE::PlayerCharacter::GetSingleton();
								idle = !p || p->AsActorState()->GetAttackState() == RE::ATTACK_STATE_ENUM::kNone;
							});
							if (idle) break;
							SleepMs(50);
						}
						const auto mark = EventMark();
						auto sendLeft = [](float a_val, float a_held) {
							RunOnGameThread([a_val, a_held] {
								auto* pc = RE::PlayerControls::GetSingleton();
								auto* abh = pc ? pc->attackBlockHandler : nullptr;
								auto* ue = RE::UserEvents::GetSingleton();
								if (!abh || !ue) return;
								if (auto* ev = RE::ButtonEvent::Create(
										RE::INPUT_DEVICE::kMouse, ue->leftAttack, 1, a_val, a_held)) {
									if (abh->CanProcess(ev)) {
										abh->UpdateHeldStateActive(ev);
										abh->ProcessButton(ev, &pc->data);
									}
									delete ev;
								}
							});
						};
						sendLeft(1.0f, 0.0f);
						SleepMs(120);
						sendLeft(1.0f, 0.12f);
						SleepMs(150);
						sendLeft(1.0f, 0.27f);
						SleepMs(130);
						sendLeft(1.0f, 0.40f);
						SleepMs(60);
						sendLeft(0.0f, 0.46f);

						float sampledPowerClipSpeed = 0.0f;
						std::string sampledPowerClipName;
						bool sawPowerStop = false;
						const auto deadline = NowMs() + 4500;
						while (NowMs() < deadline) {
							SleepMs(30);
							RunOnGameThread([&] {
								auto* p = RE::PlayerCharacter::GetSingleton();
								if (!p) return;
								RE::BSTSmartPointer<RE::BSAnimationGraphManager> mgr;
								if (!p->GetAnimationGraphManager(mgr) || !mgr) return;
								const auto idx = mgr->GetRuntimeData().activeGraph;
								if (idx >= mgr->graphs.size() || !mgr->graphs[idx]) return;
								auto* bg = mgr->graphs[idx]->behaviorGraph;
								if (!bg || !bg->activeNodes) return;
								for (auto& ni : *bg->activeNodes) {
									auto* node = ni.nodeClone;
									if (!node) continue;
									auto* clip = skyrim_cast<RE::hkbClipGenerator*>(node);
									if (!clip || !clip->animationName.c_str()) continue;
									std::string an = clip->animationName.c_str();
									if (an.find("AttackPower") != std::string::npos ||
										an.find("BlockBashPower") != std::string::npos) {
										sampledPowerClipSpeed = clip->playbackSpeed;
										sampledPowerClipName = an;
									}
								}
							});
							auto evs = GetEventsSnapshot();
							for (std::size_t i = mark; i < evs.size(); ++i) {
								if (evs[i].tag == "PowerAttackStop" || evs[i].tag == "attackStop") {
									sawPowerStop = true;
								}
							}
							if (sawPowerStop && sampledPowerClipSpeed > 0.0f) break;
						}
						t.Check(sawPowerStop, "Spell+2H(L) left power attack: expected PowerAttackStop/attackStop");
						t.Check(sampledPowerClipSpeed > 0.0f && sampledPowerClipSpeed < 0.75f,
							"Spell+2H(L) left power attack: expected scaled 2H playbackSpeed < 0.75, got " +
							std::to_string(sampledPowerClipSpeed) + " on clip '" + sampledPowerClipName + "'");
					}
				}
			} });

			suite.push_back({ "35_dual_wield_2h_and_auto_grip", [](TestContext& t) {
				// A. Auto-grip 2H Warhammer (R) + 2H Greatsword (L)
				ResetPlayerClean();
				SetSettings(false, true, false);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SettleMs(250);
				DrawAndWait(true);
				SettleMs(250);

				auto st2H = CaptureState();
				t.Check(st2H.graph3P.rt == 6 && st2H.graph3P.mode == 0,
					"Dual2H setup: expected initial 2H grip (rt=6, mode=0)");

				EquipItemAndWait(kIronGreatsword, kLeftHandSlot);
				SettleMs(400);

				auto stDual = CaptureState();
				t.Check(stDual.rightForm == kIronWarhammer && stDual.leftForm == kIronGreatsword,
					"Dual2H: expected Warhammer (R) + Greatsword (L)");
				t.Check(stDual.graph3P.rt == 4 && stDual.graph1P.rt == 4,
					"Dual2H: expected right rt=4 in 3P/1P");
				t.Check(stDual.graph3P.lt == 1 && stDual.graph1P.lt == 1,
					"Dual2H: expected left lt=1 (1H sword remap) in 3P/1P, got 3P=" +
					std::to_string(stDual.graph3P.lt) + " 1P=" + std::to_string(stDual.graph1P.lt));
				t.Check(stDual.graph3P.mode == 1 && stDual.graph1P.mode == 1,
					"Dual2H: expected mode=1 in 3P/1P");
				t.Check(stDual.weaponSpeedMult > 0.1f && stDual.weaponSpeedMult < 0.99f,
					"Dual2H: expected right weaponSpeedMult < 0.99");
				t.Check(stDual.leftWeaponSpeedMult > 0.1f && stDual.leftWeaponSpeedMult < 0.99f,
					"Dual2H: expected leftWeaponSpeedMult < 0.99");
				t.CheckNoH2H(stDual, "Dual2H");
				t.CheckRenderedModels(stDual, "Dual2H");
				t.CheckCanSwing("Dual2H right warhammer", true);
				t.CheckCanSwingLeftButton("Dual2H left greatsword");
				t.CheckCanDualAttackButton("Dual2H dual attack");

				// B. Sheathe and back-draw with bSheathOnHip=false
				DrawAndWait(false);
				SettleMs(400);
				auto stSheathed = CaptureState();
				t.Check(stSheathed.bones3P.weaponBack > 0, "Dual2H sheathed: right Warhammer missing from WeaponBack");
				t.CheckRenderedModels(stSheathed, "Dual2H sheathed");

				const auto drawMark = EventMark();
				DrawAndWait(true);
				SettleMs(400);
				auto evs = GetEventsSnapshot();
				std::int32_t drawRt = -1;
				for (std::size_t i = drawMark; i < evs.size(); ++i) {
					if (evs[i].tag == "BeginWeaponDraw") {
						drawRt = evs[i].rt;
						break;
					}
				}
				auto stRedraw = CaptureState();
				if (stRedraw.modState.iedDrawAnimActive) {
					t.Check(drawRt >= 1 && drawRt <= 4,
						"Dual2H back-draw (IED active): expected 1H Weapon Styles BeginWeaponDraw rt=1..4, got " + std::to_string(drawRt));
				} else {
					t.Check(drawRt == 5 || drawRt == 6,
						"Dual2H back-draw: expected 2H back-draw BeginWeaponDraw rt=5/6, got " + std::to_string(drawRt));
				}
				t.Check(stRedraw.graph3P.rt == 4 && stRedraw.graph3P.lt == 1 && stRedraw.graph3P.mode == 1,
					"Dual2H redraw: expected rt=4, lt=1, mode=1");
				t.CheckNoH2H(stRedraw, "Dual2H redraw");
				t.CheckRenderedModels(stRedraw, "Dual2H redraw");
				t.CheckCanSwing("Dual2H redraw right", false);
				t.CheckCanSwingLeftButton("Dual2H redraw left");

				// C. Unequip left 2H -> auto-revert right 2H back to 2H grip
				UnequipItemAndWait(kIronGreatsword, kLeftHandSlot);
				SettleMs(600);
				auto stRev = CaptureState();
				t.Check(stRev.rightForm == kIronWarhammer && stRev.leftForm == kIronWarhammer,
					"Dual2H unequip left: expected Warhammer in 2H (both hands)");
				t.Check(stRev.graph3P.rt == 6 && stRev.graph3P.lt == 6 && stRev.graph3P.mode == 0,
					"Dual2H unequip left: expected auto-revert to 2H (rt=6, lt=6, mode=0)");
				t.CheckNoH2H(stRev, "Dual2H auto-revert");
				t.CheckRenderedModels(stRev, "Dual2H auto-revert");
				t.CheckCanSwing("Dual2H auto-revert 2H swing", false);
				t.CheckCanBlock("Dual2H auto-revert 2H block");

				// D. Unequip right 2H while dual-wielding -> Fist (R) + 2H (L)
				EquipItemAndWait(kIronGreatsword, kLeftHandSlot);
				SettleMs(400);
				UnequipItemAndWait(kIronWarhammer, kRightHandSlot);
				SettleMs(400);
				auto stFistLeft = CaptureState();
				t.Check(stFistLeft.rightForm == 0 && stFistLeft.leftForm == kIronGreatsword,
					"Dual2H unequip right: expected Fist (R) + Greatsword (L)");
				t.Check(stFistLeft.graph3P.rt == 0 && stFistLeft.graph3P.lt == 1,
					"Dual2H unequip right: expected rt=0, lt=1");
				t.CheckRenderedModels(stFistLeft, "Dual2H unequip right");
				t.CheckCanSwingLeftButton("Dual2H unequip right left swing");

				// E. Manual toggle (G) while dual-wielding -> unequips left 2H, reverts right 2H
				EquipItemAndWait(kIronWarhammer, kBothHandsSlot);
				SettleMs(400);
				auto stBeforeToggle = CaptureState();
				t.Check(stBeforeToggle.rightForm == kIronWarhammer && stBeforeToggle.leftForm == kIronGreatsword,
					"Dual2H re-equip right: expected Warhammer (R) + Greatsword (L)");
				ToggleGrip();
				SettleMs(1000);
				auto stToggled = CaptureState();
				t.Check(stToggled.rightForm == kIronWarhammer && stToggled.leftForm == kIronWarhammer,
					"Dual2H manual G toggle: expected left 2H unequipped and Warhammer in 2H");
				t.Check(stToggled.graph3P.rt == 6 && stToggled.graph3P.lt == 6 && stToggled.graph3P.mode == 0,
					"Dual2H manual G toggle: expected 2H grip (rt=6, lt=6, mode=0)");
				t.CheckCanSwing("Dual2H manual G toggle swing", false);
				t.CheckCanBlock("Dual2H manual G toggle block");
			} });

			suite.push_back({ "36_bound_2h_running_equip_left_2h", [](TestContext& t) {
				// Summon Bound Battleaxe (2H), run continuously, equip 2H Warhammer in left hand ->
				// auto-grip must switch to 1H locomotion promptly with no lingering 2H run clip.
				ResetPlayerClean();
				SetSettings(false, true, false);
				CastBoundSpell(kBoundBattleaxeSpell, false);
				SettleMs(300);

				auto stInit = CaptureState();
				t.Check(stInit.rightForm == kBoundBattleaxe && stInit.graph3P.mode == 0,
					"Bound2H+RunLH2H init: expected Bound Battleaxe in 2H mode");

				for (int cycle = 0; cycle < 2; ++cycle) {
					const std::string pfx = "Bound2H+RunLH2H cycle " + std::to_string(cycle + 1);
					SetMoveVec(0.0f, 1.0f, true);
					SleepMs(250);
					EquipItem(kIronWarhammer, kLeftHandSlot);
					SettleMs(600);
					auto stRun = CaptureState();
					SetMoveVec(0.0f, 0.0f, true);

					t.Check(stRun.rightForm == kBoundBattleaxe && stRun.leftForm == kIronWarhammer,
						pfx + ": expected Bound Battleaxe (R) + Iron Warhammer (L)");
					t.Check(stRun.graph3P.rt == 3 && stRun.graph3P.lt == 4 && stRun.graph3P.mode == 1,
						pfx + ": expected rt=3, lt=4, mode=1, got rt=" + std::to_string(stRun.graph3P.rt) +
						" lt=" + std::to_string(stRun.graph3P.lt) + " mode=" + std::to_string(stRun.graph3P.mode));
					t.Check(stRun.speed > 40.0f,
						pfx + ": expected running Speed>40, got " + std::to_string(stRun.speed));
					t.Check(!ClipsContainAny(stRun.graph3P.clips, { "2hm_", "2hw_", "2hc_" }),
						pfx + ": 2H locomotion/hold clip still active while running after equipping left-hand 2H");
					t.CheckNoH2H(stRun, pfx);
					t.CheckRenderedModels(stRun, pfx);

					t.CheckCanSwing(pfx + " right bound", true);
					t.CheckCanSwingLeftButton(pfx + " left warhammer");

					// Unequip left Warhammer while running -> auto-revert back to 2H
					SetMoveVec(0.0f, 1.0f, true);
					SleepMs(200);
					UnequipItem(kIronWarhammer, kLeftHandSlot);
					SettleMs(650);
					auto stRev = CaptureState();
					SetMoveVec(0.0f, 0.0f, true);
					t.Check(stRev.rightForm == kBoundBattleaxe && stRev.leftForm == kBoundBattleaxe && stRev.graph3P.mode == 0,
						pfx + " revert: expected Bound Battleaxe back in 2H mode");
					t.Check(!ClipsContainAny(stRev.graph3P.clips, { "1hm_walk", "1hm_run" }),
						pfx + " revert: 1H locomotion clip still active while running after auto-revert to 2H");
				}
			} });
			suite.push_back({ "37_lh2h_toggle_same_form_sheath", [](TestContext& t) {
				// A. Toggle OFF: allowLeftHand2H=false must not allow 2H in left hand.
				ResetPlayerClean();
				SetSettings(false, true, false, false);
				EquipItem(kIronWarhammer, kLeftHandSlot);
				SettleMs(300);
				DrawAndWait(true);
				SettleMs(300);
				auto stOff = CaptureState();
				t.Check(stOff.modState.leftTracked == 0 && stOff.graph3P.mode == 0,
					"LH2H toggle OFF: expected leftTracked=0 and 2H mode=0, got leftTracked=" +
					std::to_string(stOff.modState.leftTracked) + " mode=" + std::to_string(stOff.graph3P.mode));

				// B. Same-FormID dual-wield (2x Iron Warhammer): ensure 2 copies in inventory.
				ResetPlayerClean();
				SetSettings(false, true, false, true);
				RunOnGameThread([] {
					auto* player = RE::PlayerCharacter::GetSingleton();
					auto* wh = RE::TESForm::LookupByID<RE::TESBoundObject>(kIronWarhammer);
					if (player && wh) {
						auto counts = player->GetInventoryCounts([wh](RE::TESBoundObject& a_item) {
							return &a_item == wh;
						});
						auto it = counts.find(wh);
						const int have = it != counts.end() ? it->second : 0;
						if (have < 2) {
							player->AddObjectToContainer(wh, nullptr, 2 - have, nullptr);
						}
					}
				});
				SleepMs(150);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SettleMs(250);
				DrawAndWait(true);
				EquipItem(kIronWarhammer, kLeftHandSlot);
				SettleMs(450);
				auto stSame = CaptureState();
				t.Check(stSame.rightForm == kIronWarhammer && stSame.leftForm == kIronWarhammer &&
				        stSame.graph3P.mode == 1 && stSame.modState.leftTracked == kIronWarhammer,
					"Same-FormID dual 2H: expected 2x Iron Warhammer in 1H mode with leftTracked set");
				t.CheckRenderedModels(stSame, "Same-FormID dual 2H");
				t.CheckCanSwing("Same-FormID dual 2H right", true);
				t.CheckCanSwingLeftButton("Same-FormID dual 2H left");
				t.CheckCanDualAttackButton("Same-FormID dual 2H dual");

				// Unequip left copy -> must auto-revert right copy to 2H cleanly.
				UnequipItem(kIronWarhammer, kLeftHandSlot);
				SettleMs(550);
				auto stRev = CaptureState();
				t.Check(stRev.rightForm == kIronWarhammer && stRev.graph3P.mode == 0 && stRev.modState.leftTracked == 0,
					"Same-FormID dual 2H unequip left: expected right Warhammer reverted to 2H mode=0, leftTracked=0");
				t.CheckCanSwing("Same-FormID dual 2H revert swing", false);
				t.CheckCanBlock("Same-FormID dual 2H revert block");

				// Re-equip 2nd copy in left, then manual G toggle -> must revert to 2H cleanly.
				EquipItem(kIronWarhammer, kLeftHandSlot);
				SettleMs(450);
				ToggleGrip();
				SettleMs(550);
				auto stTog = CaptureState();
				t.Check(stTog.rightForm == kIronWarhammer && stTog.graph3P.mode == 0 && stTog.modState.leftTracked == 0,
					"Same-FormID dual 2H manual G: expected reverted to 2H mode=0, leftTracked=0");
				t.CheckCanSwing("Same-FormID dual 2H manual G swing", false);
				t.CheckCanBlock("Same-FormID dual 2H manual G block");

				// B2. Stacked 2x Iron Greatsword via InventoryMenu-style UnequipObject redirect
				//     (both L-then-R and R-then-L orders, plus hand-specific unequip while dual-wielding).
				ResetPlayerClean();
				SetSettings(false, true, false, true);
				RunOnGameThread([] {
					auto* player = RE::PlayerCharacter::GetSingleton();
					auto* gs = RE::TESForm::LookupByID<RE::TESBoundObject>(kIronGreatsword);
					if (player && gs) {
						auto counts = player->GetInventoryCounts([gs](RE::TESBoundObject& a_item) {
							return &a_item == gs;
						});
						auto it = counts.find(gs);
						const int have = it != counts.end() ? it->second : 0;
						if (have < 2) {
							player->AddObjectToContainer(gs, nullptr, 2 - have, nullptr);
						}
					}
				});
				SleepMs(150);
				auto simMenuClick = [](std::uint8_t a_hand) {
					RunOnGameThread([a_hand] {
						std::uint8_t h = a_hand;
						if (auto* msg = SKSE::GetMessagingInterface()) {
							msg->Dispatch(GripSwitchIPC::kSimMenuClick, &h, sizeof(h), GripSwitchIPC::kPluginName);
						}
					});
				};
				auto setInvMenu = [](bool a_open) {
					RunOnGameThread([a_open] {
						if (auto* q = RE::UIMessageQueue::GetSingleton()) {
							q->AddMessage(RE::InventoryMenu::MENU_NAME,
								a_open ? RE::UI_MESSAGE_TYPE::kShow : RE::UI_MESSAGE_TYPE::kHide, nullptr);
						}
					});
					SleepMs(200);
				};

				// L-then-R: equip 1st Iron Greatsword in Left Hand, open InventoryMenu, click Right (LMB)
				// which Skyrim emits as UnequipObject -> must redirect to EquipObject(RightHand).
				EquipItem(kIronGreatsword, kLeftHandSlot);
				SettleMs(250);
				DrawAndWait(true);
				setInvMenu(true);
				simMenuClick(0); // LMB -> Right Hand
				RunOnGameThread([] {
					auto* player = RE::PlayerCharacter::GetSingleton();
					auto* gs = RE::TESForm::LookupByID<RE::TESBoundObject>(kIronGreatsword);
					if (player && gs) {
						RE::ActorEquipManager::GetSingleton()->UnequipObject(
							player, gs, nullptr, 1, nullptr, false, false, false, false, nullptr);
					}
				});
				SleepMs(200);
				setInvMenu(false);
				SleepMs(250);
				for (int w = 0; w < 55; ++w) {
					auto stPoll = CaptureState();
					if (stPoll.graph3P.mode == 1 &&
					    !ClipsContainAny(stPoll.graph3P.clips, { "2hc_equip", "2hw_equip", "2hm_equip", "1hm_equip" })) {
						break;
					}
					SleepMs(50);
				}
				SleepMs(150);
				auto stStackLR = CaptureState();
				t.Check(stStackLR.rightForm == kIronGreatsword && stStackLR.leftForm == kIronGreatsword &&
				        stStackLR.graph3P.mode == 1 && stStackLR.modState.leftTracked == kIronGreatsword,
					"Stacked 2x Greatsword (L-then-R menu redirect): expected both hands Iron Greatsword in 1H mode");
				t.CheckRenderedModels(stStackLR, "Stacked 2x Greatsword L-then-R");
				t.CheckCanSwing("Stacked 2x Greatsword L-then-R right", true);
				t.CheckCanSwingLeftButton("Stacked 2x Greatsword L-then-R left");
				t.CheckCanDualAttackButton("Stacked 2x Greatsword L-then-R dual");

				// While dual-wielding 2x Iron Greatsword, LMB click in InventoryMenu unequips RIGHT only.
				setInvMenu(true);
				simMenuClick(0); // LMB -> unequip Right Hand only
				RunOnGameThread([] {
					auto* player = RE::PlayerCharacter::GetSingleton();
					auto* gs = RE::TESForm::LookupByID<RE::TESBoundObject>(kIronGreatsword);
					if (player && gs) {
						RE::ActorEquipManager::GetSingleton()->UnequipObject(
							player, gs, nullptr, 1, nullptr, false, false, false, false, nullptr);
					}
				});
				SleepMs(200);
				setInvMenu(false);
				SleepMs(400);
				auto stUneqR = CaptureState();
				t.Check(stUneqR.rightForm == 0 && stUneqR.leftForm == kIronGreatsword &&
				        stUneqR.modState.leftTracked == kIronGreatsword,
					"Stacked 2x Greatsword menu LMB unequip: expected Right empty and Left Greatsword kept");

				// R-then-L: equip 1st Iron Greatsword in Right Hand (2H mode), open InventoryMenu, click Left (RMB)
				// which Skyrim emits as UnequipObject -> must redirect to auto-grip + EquipObject(LeftHand).
				ResetPlayerClean();
				SetSettings(false, true, false, true);
				EquipItem(kIronGreatsword, kBothHandsSlot);
				SettleMs(250);
				DrawAndWait(true);
				setInvMenu(true);
				simMenuClick(1); // RMB -> Left Hand
				RunOnGameThread([] {
					auto* player = RE::PlayerCharacter::GetSingleton();
					auto* gs = RE::TESForm::LookupByID<RE::TESBoundObject>(kIronGreatsword);
					if (player && gs) {
						RE::ActorEquipManager::GetSingleton()->UnequipObject(
							player, gs, nullptr, 1, nullptr, false, false, false, false, nullptr);
					}
				});
				SleepMs(200);
				setInvMenu(false);
				SleepMs(450);
				auto stStackRL = CaptureState();
				t.Check(stStackRL.rightForm == kIronGreatsword && stStackRL.leftForm == kIronGreatsword &&
				        stStackRL.graph3P.mode == 1 && stStackRL.modState.leftTracked == kIronGreatsword,
					"Stacked 2x Greatsword (R-then-L menu redirect): expected both hands Iron Greatsword in 1H mode");
				t.CheckRenderedModels(stStackRL, "Stacked 2x Greatsword R-then-L");
				t.CheckCanSwing("Stacked 2x Greatsword R-then-L right", true);
				t.CheckCanSwingLeftButton("Stacked 2x Greatsword R-then-L left");
				t.CheckCanDualAttackButton("Stacked 2x Greatsword R-then-L dual");

				// C. Left-hand 2H sheathing & unsheathing with sheathOnHip=false and sheathOnHip=true.
				for (bool hip : { false, true }) {
					const std::string pfx = std::string("Dual2H sheath hip=") + (hip ? "1" : "0");
					ResetPlayerClean();
					SetSettings(false, true, hip, true);
					EquipItem(kIronWarhammer, kBothHandsSlot);
					SleepMs(200);
					DrawAndWait(true);
					EquipItem(kIronGreatsword, kLeftHandSlot);
					SettleMs(450);

					DrawAndWait(false);
					SettleMs(350);
					auto stSheathed = CaptureState();
					t.Check(stSheathed.weaponState == 0, pfx + ": expected sheathed ws=0");

					DrawAndWait(true);
					SettleMs(450);
					auto stDrawn = CaptureState();
					t.Check(stDrawn.weaponState == 3 && stDrawn.graph3P.mode == 1 &&
					        stDrawn.rightForm == kIronWarhammer && stDrawn.leftForm == kIronGreatsword &&
					        stDrawn.modState.leftTracked == kIronGreatsword,
						pfx + ": expected drawn dual-2H restored with mode=1 and leftTracked=Greatsword");
					t.CheckRenderedModels(stDrawn, pfx);
					t.CheckCanSwing(pfx + " right", true);
					t.CheckCanSwingLeftButton(pfx + " left");
				}
			} });
			suite.push_back({ "38_dual_spell_and_sheathed_auto_grip_revert", [](TestContext& t) {
				// A. Simultaneous dual-spell equip (same frame, 0ms gap like SkyUI Save Equip State)
				//    while holding a 2H weapon in 1H grip -> BOTH hands must equip their spells.
				ResetPlayerClean();
				SetSettings(false, true, false, true);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SleepMs(200);
				DrawAndWait(true);
				ToggleGrip();
				SettleMs(300);
				RunOnGameThread([] {
					auto* player = RE::PlayerCharacter::GetSingleton();
					auto* flames = RE::TESForm::LookupByID<RE::SpellItem>(kFlamesSpell);
					auto* heal = RE::TESForm::LookupByID<RE::SpellItem>(kHealingSpell);
					auto* leftSlot = RE::TESForm::LookupByID<RE::BGSEquipSlot>(kLeftHandSlot);
					auto* rightSlot = RE::TESForm::LookupByID<RE::BGSEquipSlot>(kRightHandSlot);
					if (player && flames && heal && leftSlot && rightSlot) {
						auto* mgr = RE::ActorEquipManager::GetSingleton();
						mgr->EquipSpell(player, flames, leftSlot);
						mgr->EquipSpell(player, heal, rightSlot);
					}
				});
				SleepMs(450);
				auto stDual = CaptureState();
				t.Check(stDual.leftForm == kFlamesSpell && stDual.rightForm == kHealingSpell &&
				        stDual.modState.tracked == 0 && stDual.graph3P.mode == 0,
					"Dual-spell same-frame equip from 1H grip: expected left=Flames, right=Healing, tracked=0");
				// B. Drawn 2H -> auto-grip left-hand spell -> unequip spell -> moving 2H attack:
				//    must fire weaponSwing exactly once (no double-hit) and keep 2H clips clean.
				ResetPlayerClean();
				SetSettings(false, true, false, true);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SleepMs(200);
				DrawAndWait(true);
				SettleMs(250);
				EquipSpell(kFlamesSpell, kLeftHandSlot);
				SettleMs(450);
				UnequipSpell(kFlamesSpell, kLeftHandSlot);
				for (int w = 0; w < 50; ++w) {
					SleepMs(50);
					auto stPoll = CaptureState();
					if (stPoll.modState.tracked == 0 && stPoll.graph3P.mode == 0) {
						break;
					}
				}
				SleepMs(150);
				{
					const auto evStart = GetEventsSnapshot().size();
					SetMoveVec(0.0f, 1.0f, true);
					SleepMs(200);
					t.CheckCanSwing("Drawn auto-grip spell revert moving swing", false);
					StopOrResumeLocomotion();
					auto stAfter = CaptureState();
					auto evs = GetEventsSnapshot();
					int swingCount = 0;
					for (std::size_t i = evStart; i < evs.size(); ++i) {
						if (evs[i].tag == "weaponSwing") {
							++swingCount;
						}
					}
					t.Check(swingCount == 1,
						"Drawn auto-grip spell revert moving attack: expected exactly 1 weaponSwing, got " +
						std::to_string(swingCount));
					t.Check(!ClipsContainAny(stAfter.graph3P.clips, { "1hm_" }),
						"Drawn auto-grip spell revert: 1H clip active after revert to 2H");
				}

				// C. Sheathed 2H -> equip spell in left hand -> unsheathe -> unequip spell -> moving attack:
				//    must not contaminate 2H state or double-fire weaponSwing / mix 1H+2H clips.
				ResetPlayerClean();
				SetSettings(false, true, false, true);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SleepMs(200);
				DrawAndWait(false);
				SettleMs(250);
				EquipSpell(kFlamesSpell, kLeftHandSlot);
				SettleMs(250);
				DrawAndWait(true);
				SettleMs(450);
				UnequipSpell(kFlamesSpell, kLeftHandSlot);
				for (int w = 0; w < 50; ++w) {
					SleepMs(50);
					auto stPoll = CaptureState();
					if (stPoll.modState.tracked == 0 && stPoll.graph3P.mode == 0) {
						break;
					}
				}
				SleepMs(150);
				auto stRev = CaptureState();
				t.Check(stRev.rightForm == kIronWarhammer && stRev.graph3P.mode == 0 && stRev.modState.tracked == 0,
					"Sheathed auto-grip spell revert: expected 2H mode=0, tracked=0");
				const auto evStart = GetEventsSnapshot().size();
				SetMoveVec(0.0f, 1.0f, true);
				SleepMs(200);
				t.CheckCanSwing("Sheathed auto-grip spell revert moving swing", false);
				StopOrResumeLocomotion();
				auto stAfter = CaptureState();
				auto evs = GetEventsSnapshot();
				int swingCount = 0;
				for (std::size_t i = evStart; i < evs.size(); ++i) {
					if (evs[i].tag == "weaponSwing") {
						++swingCount;
					}
				}
				t.Check(swingCount == 1,
					"Sheathed auto-grip spell revert moving attack: expected exactly 1 weaponSwing, got " +
					std::to_string(swingCount));
				t.Check(!ClipsContainAny(stAfter.graph3P.clips, { "1hm_" }),
					"Sheathed auto-grip spell revert: 1H clip active after revert to 2H");
			} });
			suite.push_back({ "39_same_form_dual_2h_all_paths", [](TestContext& t) {
				auto ensureTwo = [](RE::FormID a_id) {
					RunOnGameThread([a_id] {
						auto* player = RE::PlayerCharacter::GetSingleton();
						auto* obj = RE::TESForm::LookupByID<RE::TESBoundObject>(a_id);
						if (player && obj) {
							auto counts = player->GetInventoryCounts([obj](RE::TESBoundObject& a_item) {
								return &a_item == obj;
							});
							auto it = counts.find(obj);
							const int have = it != counts.end() ? it->second : 0;
							if (have < 2) {
								player->AddObjectToContainer(obj, nullptr, 2 - have, nullptr);
							}
						}
					});
					SleepMs(120);
				};
				auto simMenuClick = [](std::uint8_t a_hand) {
					RunOnGameThread([a_hand] {
						std::uint8_t h = a_hand;
						if (auto* msg = SKSE::GetMessagingInterface()) {
							msg->Dispatch(GripSwitchIPC::kSimMenuClick, &h, sizeof(h), GripSwitchIPC::kPluginName);
						}
					});
				};
				auto setInvMenu = [](bool a_open) {
					RunOnGameThread([a_open] {
						if (auto* q = RE::UIMessageQueue::GetSingleton()) {
							q->AddMessage(RE::InventoryMenu::MENU_NAME,
								a_open ? RE::UI_MESSAGE_TYPE::kShow : RE::UI_MESSAGE_TYPE::kHide, nullptr);
						}
					});
					SleepMs(180);
				};
				auto menuUnequipClick = [&](RE::FormID a_id, std::uint8_t a_hand) {
					setInvMenu(true);
					simMenuClick(a_hand);
					RunOnGameThread([a_id] {
						auto* player = RE::PlayerCharacter::GetSingleton();
						auto* obj = RE::TESForm::LookupByID<RE::TESBoundObject>(a_id);
						if (player && obj) {
							RE::ActorEquipManager::GetSingleton()->UnequipObject(
								player, obj, nullptr, 1, nullptr, false, false, false, false, nullptr);
						}
					});
					SleepMs(180);
					setInvMenu(false);
					SleepMs(250);
					for (int w = 0; w < 60; ++w) {
						auto stPoll = CaptureState();
						if (stPoll.weaponState == 0 ||
						    (stPoll.weaponState == 3 && stPoll.graph3P.mode == 1 &&
						     !ClipsContainAny(stPoll.graph3P.clips, { "2hc_equip", "2hw_equip", "2hm_equip", "1hm_equip" }))) {
							break;
						}
						SleepMs(50);
					}
					SleepMs(250);
				};
				auto checkDualAnimHealth = [&](const std::string& a_pfx, RE::FormID a_id) {
					auto st = CaptureState();
					t.Check(st.rightForm == a_id && st.leftForm == a_id,
						a_pfx + ": expected both hands equipped with same 2H form");
					t.Check(st.modState.tracked == a_id && st.modState.leftTracked == a_id,
						a_pfx + ": expected tracked==leftTracked==form");
					t.Check(st.graph3P.mode == 1,
						a_pfx + ": expected iGripSwitchMode==1");
					t.Check(st.graph3P.rt >= 1 && st.graph3P.rt <= 4 && st.graph3P.lt >= 1 && st.graph3P.lt <= 4,
						a_pfx + ": invalid 3P hand types rt=" + std::to_string(st.graph3P.rt) +
						" lt=" + std::to_string(st.graph3P.lt));
					t.Check(!st.graph3P.clips.empty(),
						a_pfx + ": T-POSE detected (3P active clips empty)");
					t.Check(!ClipsContainAny(st.graph3P.clips, { "2hm_", "2hw_" }),
						a_pfx + ": 2H clip active while dual-wielding same 2H");
					t.CheckRenderedModels(st, a_pfx);
				};

				ensureTwo(kIronGreatsword);
				ensureTwo(kIronWarhammer);

				for (const auto [weapId, weapName] : std::initializer_list<std::pair<RE::FormID, const char*>>{
						 { kIronGreatsword, "Greatsword" },
						 { kIronWarhammer, "Warhammer" } }) {
					for (bool startDrawn : { false, true }) {
						for (bool leftFirst : { false, true }) {
							const std::string pfx = std::string("2x") + weapName +
								(startDrawn ? " drawn " : " sheathed ") +
								(leftFirst ? "L->R" : "R->L");
							ResetPlayerClean();
							SetSettings(false, true, false, true);
							if (leftFirst) {
								EquipItem(weapId, kLeftHandSlot);
							} else {
								EquipItem(weapId, kBothHandsSlot);
							}
							SleepMs(250);
							if (startDrawn) {
								DrawAndWait(true);
							}
							// Click opposite hand in InventoryMenu (Skyrim emits UnequipObject on stack)
							menuUnequipClick(weapId, leftFirst ? 0 : 1);
							if (!startDrawn) {
								DrawAndWait(true);
								SettleMs(400);
							}
							checkDualAnimHealth(pfx + " [idle]", weapId);
							t.CheckCanSwing(pfx + " [R-swing]", true);
							t.CheckCanSwingLeftButton(pfx + " [L-swing]");
							t.CheckCanDualAttackButton(pfx + " [Dual-swing]");

							// Sheathe and re-draw with both same-FormID 2H equipped (must play 2H back-sheathe/back-draw!)
							t.CheckSheatheAndUnsheathe(pfx + " [sheathe-draw]", true, false, false);
							checkDualAnimHealth(pfx + " [post-sheathe-draw]", weapId);
						}
					}
				}
				// Equipping 2x identical 2H in InventoryMenu while already drawn (from fists or from dual spells):
				// closing menu must play 2H back-draw (rt=5, mode=0, 2hm_equip) rather than 1H hip-draw (1hm_equip).
				for (bool fromSpells : { false, true }) {
				for (bool leftFirst : { false, true }) {
					const std::string pfx = std::string("2xGreatsword menu-drawn ") +
						(fromSpells ? "from dual Flames " : "") + (leftFirst ? "L->R" : "R->L");
					ResetPlayerClean();
					SetSettings(false, true, false, true);
					if (fromSpells) {
						EquipSpell(kFlamesSpell, kLeftHandSlot);
						EquipSpell(kFlamesSpell, kRightHandSlot);
						SettleMs(300);
					}
					DrawAndWait(true);
					setInvMenu(true);
					SleepMs(80);
					if (leftFirst) {
						EquipItem(kIronGreatsword, kLeftHandSlot);
					} else {
						EquipItem(kIronGreatsword, kBothHandsSlot);
					}
					SleepMs(120);
					simMenuClick(leftFirst ? 0 : 1);
					RunOnGameThread([] {
						auto* player = RE::PlayerCharacter::GetSingleton();
						auto* obj = RE::TESForm::LookupByID<RE::TESBoundObject>(kIronGreatsword);
						if (player && obj) {
							RE::ActorEquipManager::GetSingleton()->UnequipObject(
								player, obj, nullptr, 1, nullptr, false, false, false, false, nullptr);
						}
					});
					SleepMs(120);
					const auto markDraw = EventMark();
					setInvMenu(false);
					const bool beganDraw = WaitForEvent("BeginWeaponDraw", 1800, markDraw);
					std::vector<std::string> midClips3P;
					std::vector<std::string> midClips1P;
					if (beganDraw) {
						SleepMs(80);
						auto stMid = CaptureState();
						midClips3P = std::move(stMid.graph3P.clips);
						midClips1P = std::move(stMid.graph1P.clips);
					}
					const bool drew = WaitForEvent("weaponDraw", 2500, markDraw);
					if (drew) {
						const auto postDraw = EventMark();
						WaitForEvent("attackStop", 2000, postDraw);
					}
					for (int w = 0; w < 60; ++w) {
						auto stPoll = CaptureState();
						if (stPoll.weaponState == 3 && stPoll.graph3P.mode == 1 &&
						    !ClipsContainAny(stPoll.graph3P.clips, { "2hc_equip", "2hw_equip", "2hm_equip", "1hm_equip" })) {
							break;
						}
						SleepMs(50);
					}
					SleepMs(250);
					auto evs = GetEventsSnapshot();
					std::int32_t drawRt = -1;
					std::int32_t drawMode = -1;
					for (std::size_t i = markDraw; i < evs.size(); ++i) {
						if (evs[i].tag == "BeginWeaponDraw") {
							drawRt = evs[i].rt;
							drawMode = evs[i].mode;
							break;
						}
					}
					auto stPost = CaptureState();
					t.Check(beganDraw, pfx + ": BeginWeaponDraw did not fire on menu close");
					const bool saw2HClip = ClipsContainAny(midClips3P, { "2hm_equip", "2hw_equip", "2hc_equip" });
					const bool saw1HClip = ClipsContainAny(midClips3P, { "1hm_equip" });
					if (stPost.modState.iedDrawAnimActive) {
						t.Check(drawRt >= 1 && drawRt <= 4,
							pfx + ": expected 1H Weapon Styles draw (rt=1..4) on menu close, got rt=" + std::to_string(drawRt));
						t.Check(!saw2HClip,
							pfx + ": unexpected vanilla 2H equip clip under IED integration on menu close");
					} else {
						t.Check(drawRt == 5 || drawRt == 6,
							pfx + ": expected 2H back-draw (rt=5/6) on menu close, got rt=" + std::to_string(drawRt));
						t.Check(drawMode == 0,
							pfx + ": expected iGripSwitchMode=0 at BeginWeaponDraw, got " + std::to_string(drawMode));
						t.Check(saw2HClip && !saw1HClip,
							pfx + ": expected 2H equip clip without 1hm_equip on menu close");
					}
					checkDualAnimHealth(pfx + " [post-menu-draw]", kIronGreatsword);
				}
				}
				// Spell & weapon replacement from same-FormID dual-wield 2H (R+L burst, L+R burst, R-only, L-only, 1H dagger, bow)
				{
					auto setupDualGS = [&]() {
						ResetPlayerClean();
						SetSettings(false, true, false, true);
						EquipItem(kIronGreatsword, kBothHandsSlot);
						SleepMs(200);
						DrawAndWait(true);
						menuUnequipClick(kIronGreatsword, 1);
						SleepMs(400);
					};

					// 1. Burst R+L Flames (SkyUI favorite group order A): both hands hold Flames, zero weapon models/entries left
					setupDualGS();
					EquipSpell(kFlamesSpell, kRightHandSlot);
					EquipSpell(kFlamesSpell, kLeftHandSlot);
					SettleMs(700);
					auto stBothRL = CaptureState();
					t.Check(stBothRL.rightForm == kFlamesSpell,
						"dual-same-2H -> R+L Flames: right hand should hold Flames");
					t.Check(stBothRL.leftForm == kFlamesSpell,
						"dual-same-2H -> R+L Flames: left hand should hold Flames");
					t.Check(stBothRL.rightEntryForm == 0 && stBothRL.leftEntryForm == 0,
						"dual-same-2H -> R+L Flames: middleHigh rightHand/leftHand entries must be null");
					t.Check(stBothRL.bones3P.weaponHand == 0 && stBothRL.bones1P.weaponHand == 0 &&
					        stBothRL.bones3P.shield == 0 && stBothRL.bones1P.shield == 0,
						"dual-same-2H -> R+L Flames: no weapon geometry may remain attached to hands");
					t.Check(stBothRL.modState.tracked == 0 && stBothRL.modState.leftTracked == 0,
						"dual-same-2H -> R+L Flames: tracked and leftTracked should both be 0");
					t.Check(stBothRL.graph3P.rt == 9 && stBothRL.graph3P.lt == 9,
						"dual-same-2H -> R+L Flames: 3P types should be 9/9");
					t.CheckRenderedModels(stBothRL, "dual-same-2H -> R+L Flames");

					// 2. Burst L+R Flames (SkyUI favorite group order B): both hands hold Flames, zero weapon models/entries left
					setupDualGS();
					EquipSpell(kFlamesSpell, kLeftHandSlot);
					EquipSpell(kFlamesSpell, kRightHandSlot);
					SettleMs(700);
					auto stBothLR = CaptureState();
					t.Check(stBothLR.rightForm == kFlamesSpell && stBothLR.leftForm == kFlamesSpell,
						"dual-same-2H -> L+R Flames: both hands should hold Flames");
					t.Check(stBothLR.rightEntryForm == 0 && stBothLR.leftEntryForm == 0,
						"dual-same-2H -> L+R Flames: middleHigh rightHand/leftHand entries must be null");
					t.Check(stBothLR.bones3P.weaponHand == 0 && stBothLR.bones1P.weaponHand == 0 &&
					        stBothLR.bones3P.shield == 0 && stBothLR.bones1P.shield == 0,
						"dual-same-2H -> L+R Flames: no weapon geometry may remain attached to hands");
					t.Check(stBothLR.modState.tracked == 0 && stBothLR.modState.leftTracked == 0,
						"dual-same-2H -> L+R Flames: tracked and leftTracked should both be 0");
					t.Check(stBothLR.graph3P.rt == 9 && stBothLR.graph3P.lt == 9,
						"dual-same-2H -> L+R Flames: 3P types should be 9/9");
					t.CheckRenderedModels(stBothLR, "dual-same-2H -> L+R Flames");

					// 3. Right-only Flames (MagicMenu): right holds Flames (no stuck weapon), left preserves Greatsword (lt=1)
					setupDualGS();
					EquipSpell(kFlamesSpell, kRightHandSlot);
					SettleMs(700);
					auto stRightOnly = CaptureState();
					t.Check(stRightOnly.rightForm == kFlamesSpell,
						"dual-same-2H -> R-only Flames: right hand should hold Flames");
					t.Check(stRightOnly.leftForm == kIronGreatsword,
						"dual-same-2H -> R-only Flames: left hand should preserve Iron Greatsword");
					t.Check(stRightOnly.rightEntryForm == 0 && stRightOnly.leftEntryForm == kIronGreatsword,
						"dual-same-2H -> R-only Flames: middleHigh rightHand must be null and leftHand must be Iron Greatsword");
					t.Check(stRightOnly.bones3P.weaponHand == 0 && stRightOnly.bones1P.weaponHand == 0 &&
					        stRightOnly.bones3P.shield > 0 && stRightOnly.bones1P.shield > 0,
						"dual-same-2H -> R-only Flames: right hand weapon detached and left Greatsword visible");
					t.Check(stRightOnly.modState.tracked == 0 && stRightOnly.modState.leftTracked == kIronGreatsword,
						"dual-same-2H -> R-only Flames: tracked=0 and leftTracked=IronGreatsword");
					t.Check(stRightOnly.graph3P.rt == 9 && stRightOnly.graph3P.lt == 1,
						"dual-same-2H -> R-only Flames: 3P types should be 9/1");
					t.CheckRenderedModels(stRightOnly, "dual-same-2H -> R-only Flames");

					// 4. Left-only Flames: right stays Iron Greatsword in 1H grip, left holds Flames
					setupDualGS();
					EquipSpell(kFlamesSpell, kLeftHandSlot);
					SettleMs(600);
					auto stLeftOnly = CaptureState();
					t.Check(stLeftOnly.rightForm == kIronGreatsword,
						"dual-same-2H -> L-only Flames: right hand should stay Iron Greatsword");
					t.Check(stLeftOnly.leftForm == kFlamesSpell,
						"dual-same-2H -> L-only Flames: left hand should hold Flames");
					t.Check(stLeftOnly.rightEntryForm == kIronGreatsword && stLeftOnly.leftEntryForm == 0,
						"dual-same-2H -> L-only Flames: middleHigh rightHand must be Iron Greatsword and leftHand null");
					t.Check(stLeftOnly.modState.tracked == kIronGreatsword && stLeftOnly.modState.leftTracked == 0,
						"dual-same-2H -> L-only Flames: tracked=IronGreatsword and leftTracked=0");
					t.Check(stLeftOnly.graph3P.rt == 1 && stLeftOnly.graph3P.lt == 9 && stLeftOnly.graph3P.mode == 1,
						"dual-same-2H -> L-only Flames: 3P types should be 1/9 mode=1");
					t.CheckRenderedModels(stLeftOnly, "dual-same-2H -> L-only Flames");

					// 5. 1H right weapon (Iron Dagger) replace: right holds Dagger, left preserves Iron Greatsword
					setupDualGS();
					EquipItem(kIronDagger, kRightHandSlot);
					SettleMs(600);
					auto stDagger = CaptureState();
					t.Check(stDagger.rightForm == kIronDagger && stDagger.leftForm == kIronGreatsword,
						"dual-same-2H -> R Iron Dagger: right=Dagger left=Iron Greatsword");
					t.Check(stDagger.rightEntryForm == kIronDagger && stDagger.leftEntryForm == kIronGreatsword,
						"dual-same-2H -> R Iron Dagger: middleHigh entries must match Dagger/Greatsword");
					t.Check(stDagger.modState.tracked == 0 && stDagger.modState.leftTracked == kIronGreatsword,
						"dual-same-2H -> R Iron Dagger: tracked=0 leftTracked=IronGreatsword");
					t.CheckRenderedModels(stDagger, "dual-same-2H -> R Iron Dagger");

					// 6. Bow replace: cleanly clears both hands and entries
					setupDualGS();
					EquipItem(kHuntingBow, kBothHandsSlot);
					SettleMs(600);
					auto stBow = CaptureState();
					t.Check(stBow.rightForm == kHuntingBow && stBow.rightEntryForm == kHuntingBow,
						"dual-same-2H -> Hunting Bow: right hand should hold Bow");
					t.Check(stBow.modState.tracked == 0 && stBow.modState.leftTracked == 0,
						"dual-same-2H -> Hunting Bow: tracked=0 leftTracked=0");

					// 7. Bow replace while running (direct and via paused InventoryMenu), from dual same-form 2H,
					// 2H-in-1H + left Iron Sword and plain 2H: no 2H melee locomotion may remain (vanilla 3P bow
					// running reuses 1HM_RunForward, so 1H clips are expected there), 1P must run the bow locomotion.
					for (const char* src : { "dual-same-2H", "2H(1H)+L Iron Sword", "plain 2H" }) {
						for (bool viaMenu : { false, true }) {
							const std::string bpfx = std::string(src) + " -> Hunting Bow running" + (viaMenu ? " (menu)" : "");
							if (src[0] == 'd') {
								setupDualGS();
							} else {
								ResetPlayerClean();
								SetSettings(false, true, false, true);
								EquipItemAndWait(kIronGreatsword, kBothHandsSlot);
								DrawAndWait(true);
								if (src[0] == '2') {
									EquipItem(kIronSword, kLeftHandSlot);
									SettleMs(500);
								}
							}
							SetMoveVec(0.0f, 1.0f, true);
							SleepMs(700);
							if (viaMenu) {
								setInvMenu(true);
								EquipItem(kHuntingBow, kBothHandsSlot);
								SleepMs(120);
								setInvMenu(false);
								SetMoveVec(0.0f, 1.0f, true);
							} else {
								EquipItem(kHuntingBow, kBothHandsSlot);
							}
							for (int w = 0; w < 50; ++w) {
								SleepMs(60);
								auto stPoll = CaptureState();
								if (stPoll.weaponState == 3 && !ClipsContainAny(stPoll.graph3P.clips, { "equip" })) {
									break;
								}
							}
							SleepMs(700);
							auto stBowRun = CaptureState();
							SetMoveVec(0.0f, 0.0f, true);
							t.Check(stBowRun.speed > 40.0f,
								bpfx + ": expected running Speed>40, got " + std::to_string(stBowRun.speed));
							t.Check(stBowRun.rightForm == kHuntingBow && stBowRun.graph3P.rt == 7 && stBowRun.graph3P.mode == 0,
								bpfx + ": expected Bow with rt=7 mode=0, got rt=" + std::to_string(stBowRun.graph3P.rt) +
								" mode=" + std::to_string(stBowRun.graph3P.mode));
							t.Check(stBowRun.modState.tracked == 0 && stBowRun.modState.leftTracked == 0,
								bpfx + ": tracked=0 leftTracked=0");
							t.Check(!ClipsContainAny(stBowRun.graph3P.clips, { "2hm_", "2hw_", "2hc_" }),
								bpfx + ": 2H locomotion clip still active while running with Bow (3P)");
							t.Check(!ClipsContainAny(stBowRun.graph1P.clips, { "2hm_", "2hw_", "2hc_" }) &&
							            ClipsContainAny(stBowRun.graph1P.clips, { "bow_1stp_run", "bow_1stp_walk" }),
								bpfx + ": 1P must run bow locomotion without 2H clips");
							t.CheckNoH2H(stBowRun, bpfx);
							t.CheckRenderedModels(stBowRun, bpfx);
						}
					}
				}
			} });
			suite.push_back({ "40_unsheathe_locomotion_no_tpose", [](TestContext& t) {
				struct PoseFrame {
					std::uint64_t tMs{ 0 };
					int           ws{ 0 };
					int           rt{ -1 }, re{ -1 }, lt{ -1 }, mode{ -1 }, iState{ -1 };
					float         handDist{ 0.0f };
					float         lStraight{ 0.0f }, rStraight{ 0.0f };
					float         lDz{ 0.0f }, rDz{ 0.0f };
					bool          anyUnbound{ false };
					bool          emptyClips{ false };
					std::string   clipsDetail;
					std::string   gsDetail;
				};
				auto samplePose = []() -> PoseFrame {
					return RunOnGameThread([]() -> PoseFrame {
						PoseFrame pf;
						auto* player = RE::PlayerCharacter::GetSingleton();
						if (!player) return pf;
						pf.ws = static_cast<int>(player->AsActorState()->GetWeaponState());
						RE::BSTSmartPointer<RE::BSAnimationGraphManager> mgr;
						if (player->GetAnimationGraphManager(mgr) && mgr && mgr->graphs.size() > 0 && mgr->graphs[0]) {
							auto* g = mgr->graphs[0].get();
							g->GetGraphVariableInt("iRightHandType", pf.rt);
							g->GetGraphVariableInt("iRightHandEquipped", pf.re);
							g->GetGraphVariableInt("iLeftHandType", pf.lt);
							g->GetGraphVariableInt("iGripSwitchMode", pf.mode);
							g->GetGraphVariableInt("iState", pf.iState);
							if (g->behaviorGraph && g->behaviorGraph->activeNodes) {
								int clipCount = 0;
								for (int i = 0; i < g->behaviorGraph->activeNodes->size(); ++i) {
									auto& ni = (*g->behaviorGraph->activeNodes)[i];
									auto* node = ni.nodeClone ? ni.nodeClone : ni.nodeTemplate;
									if (!node) continue;
									if (auto* clip = skyrim_cast<RE::hkbClipGenerator*>(node)) {
										++clipCount;
										const bool unbound = (!clip->binding || clip->userData == 8);
										if (unbound) pf.anyUnbound = true;
										if (!pf.clipsDetail.empty()) pf.clipsDetail += ", ";
										const char* nm = clip->animationName.c_str() ? clip->animationName.c_str() : "";
										pf.clipsDetail += std::string(nm) +
											"[ud=" + std::to_string(clip->userData) +
											",b=" + (clip->binding ? "1" : "0") +
											",t=" + std::to_string(static_cast<int>(clip->localTime * 1000)) + "]";
									} else if (auto* sm = skyrim_cast<RE::hkbStateMachine*>(node)) {
										if (sm->isActive && sm->name.c_str() && std::strstr(sm->name.c_str(), "GS_")) {
											if (!pf.gsDetail.empty()) pf.gsDetail += ", ";
											pf.gsDetail += std::string(sm->name.c_str()) + "=" + std::to_string(sm->currentStateID);
										}
									}
								}
								pf.emptyClips = (clipCount == 0);
							}
						}
						if (auto* root = player->Get3D(false)) {
							auto getPos = [&](const char* nm, RE::NiPoint3& out) -> bool {
								if (auto* o = root->GetObjectByName(nm)) {
									out = o->world.translate;
									return true;
								}
								return false;
							};
							RE::NiPoint3 lu, lf, lh, ru, rf, rh;
							if (getPos("NPC L UpperArm [LUar]", lu) && getPos("NPC L Forearm [Llar]", lf) &&
							    getPos("NPC L Hand [LHnd]", lh) && getPos("NPC R UpperArm [RUar]", ru) &&
							    getPos("NPC R Forearm [Rlar]", rf) && getPos("NPC R Hand [RHnd]", rh)) {
								pf.handDist = (lh - rh).Length();
								pf.lDz = lh.z - lu.z;
								pf.rDz = rh.z - ru.z;
								auto dotNorm = [](RE::NiPoint3 a, RE::NiPoint3 b) -> float {
									const float la = a.Length(), lb = b.Length();
									if (la < 1e-4f || lb < 1e-4f) return 0.0f;
									return (a.x * b.x + a.y * b.y + a.z * b.z) / (la * lb);
								};
								pf.lStraight = dotNorm(lf - lu, lh - lf);
								pf.rStraight = dotNorm(rf - ru, rh - rf);
							}
						}
						return pf;
					});
				};

				auto ensureTwo = [](RE::FormID a_id) {
					RunOnGameThread([a_id] {
						auto* player = RE::PlayerCharacter::GetSingleton();
						auto* obj = RE::TESForm::LookupByID<RE::TESBoundObject>(a_id);
						if (player && obj) {
							auto counts = player->GetInventoryCounts([obj](RE::TESBoundObject& a_item) { return &a_item == obj; });
							const int have = counts.contains(obj) ? counts[obj] : 0;
							if (have < 2) player->AddObjectToContainer(obj, nullptr, 2 - have, nullptr);
						}
					});
					SleepMs(100);
				};
				auto simMenuClick = [](std::uint8_t a_hand) {
					RunOnGameThread([a_hand] {
						std::uint8_t h = a_hand;
						if (auto* msg = SKSE::GetMessagingInterface()) {
							msg->Dispatch(GripSwitchIPC::kSimMenuClick, &h, sizeof(h), GripSwitchIPC::kPluginName);
						}
					});
				};
				auto setInvMenu = [](bool a_open) {
					RunOnGameThread([a_open] {
						if (auto* q = RE::UIMessageQueue::GetSingleton()) {
							q->AddMessage(RE::InventoryMenu::MENU_NAME,
								a_open ? RE::UI_MESSAGE_TYPE::kShow : RE::UI_MESSAGE_TYPE::kHide, nullptr);
						}
					});
					SleepMs(150);
				};
				auto equipSecondSame = [&](RE::FormID a_id) {
					setInvMenu(true);
					simMenuClick(1);
					RunOnGameThread([a_id] {
						auto* player = RE::PlayerCharacter::GetSingleton();
						auto* obj = RE::TESForm::LookupByID<RE::TESBoundObject>(a_id);
						if (player && obj) {
							RE::ActorEquipManager::GetSingleton()->UnequipObject(
								player, obj, nullptr, 1, nullptr, false, false, false, false, nullptr);
						}
					});
					SleepMs(150);
					setInvMenu(false);
					SleepMs(400);
				};

				auto probeRunningUnsheathe = [&](const std::string& a_label, bool a_expectBackDraw = true) {
					DrawAndWait(false);
					SettleMs(300);
					SetMoveVec(0.0f, 1.0f, true);
					SleepMs(250);
					const bool iedActive = CaptureState().modState.iedDrawAnimActive;
					const auto t0 = NowMs();
					DrawWeapon(true);
					int tposeFrames = 0;
					int emptyClipFrames = 0;
					int unboundFrames = 0;
					int hipEquipCutInFrames = 0;
					int runningIdleFreezeFrames = 0;
					float maxHandDist = 0.0f;
					for (int i = 0; i < 88; ++i) {  // 88 * 25ms = 2200ms
						SleepMs(25);
						auto pf = samplePose();
						pf.tMs = NowMs() - t0;
						if (pf.handDist > maxHandDist) maxHandDist = pf.handDist;
						const bool isTPose = pf.handDist > 90.0f && pf.lStraight > 0.85f && pf.rStraight > 0.85f &&
						                     std::fabs(pf.lDz) < 25.0f && std::fabs(pf.rDz) < 25.0f;
						const auto lowerClips = ToLower(pf.clipsDetail);
						const bool hipEquipCutIn = a_expectBackDraw && !iedActive &&
							(lowerClips.find("1hm_equip") != std::string::npos ||
							 lowerClips.find("mac_equip") != std::string::npos ||
							 lowerClips.find("axe_equip") != std::string::npos ||
							 lowerClips.find("dag_equip") != std::string::npos);
						const bool runningIdleFreeze = (pf.tMs > 1200) &&
							(lowerClips.find("dw1hm1hmidle") != std::string::npos ||
							 (pf.lStraight > 0.90f && pf.rStraight > 0.90f && pf.lDz < -34.0f && pf.rDz < -34.0f));
						if (isTPose) ++tposeFrames;
						if (pf.emptyClips) ++emptyClipFrames;
						if (pf.anyUnbound) ++unboundFrames;
						if (hipEquipCutIn) ++hipEquipCutInFrames;
						if (runningIdleFreeze) ++runningIdleFreezeFrames;
						if (isTPose || pf.emptyClips || pf.anyUnbound || hipEquipCutIn || runningIdleFreeze || (i % 4 == 0)) {
							SKSE::log::info("[TPOSE-PROBE] {} +{}ms ws={} rt={} re={} lt={} m={} iSt={} dist={:.1f} str=({:.2f},{:.2f}) dz=({:.1f},{:.1f}) tpose={} unb={} cut={} idle={} gs=[{}] clips=[{}]",
								a_label, pf.tMs, pf.ws, pf.rt, pf.re, pf.lt, pf.mode, pf.iState,
								pf.handDist, pf.lStraight, pf.rStraight, pf.lDz, pf.rDz,
								isTPose ? 1 : 0, pf.anyUnbound ? 1 : 0, hipEquipCutIn ? 1 : 0, runningIdleFreeze ? 1 : 0,
								pf.gsDetail, pf.clipsDetail);
						}
					}
					auto stEnd = CaptureState();
					SetMoveVec(0.0f, 0.0f, true);
					SleepMs(200);
					SKSE::log::info("[TPOSE-SUMMARY] {}: maxDist={:.1f} tpose={} empty={} unb={} hipCutIn={} idleFreeze={} endClips={}",
						a_label, maxHandDist, tposeFrames, emptyClipFrames, unboundFrames,
						hipEquipCutInFrames, runningIdleFreezeFrames, stEnd.graph3P.clips.size());
					t.Check(tposeFrames == 0,
						a_label + ": T-pose detected during running unsheathe (" + std::to_string(tposeFrames) + " frames)");
					t.Check(emptyClipFrames == 0,
						a_label + ": empty active clips during running unsheathe (" + std::to_string(emptyClipFrames) + " frames)");
					t.Check(hipEquipCutInFrames == 0,
						a_label + ": 1H hip-equip clip cut in during 2H back-draw (" + std::to_string(hipEquipCutInFrames) + " frames)");
					t.Check(runningIdleFreezeFrames == 0,
						a_label + ": standing idle / straight-arm A-pose freeze during running unsheathe (" + std::to_string(runningIdleFreezeFrames) + " frames)");
				};

				ensureTwo(kIronGreatsword);
				ensureTwo(kIronWarhammer);

				// 1. Baseline: vanilla 2H Iron Greatsword
				ResetPlayerClean();
				SetSettings(false, true, false, true);
				EquipItemAndWait(kIronGreatsword, kBothHandsSlot);
				DrawAndWait(true);
				SleepMs(200);
				probeRunningUnsheathe("baseline_2H_GS");

				// 2. 1x Iron Greatsword (1H) + Iron Dagger
				ResetPlayerClean();
				SetSettings(false, true, false, true);
				EquipItemAndWait(kIronGreatsword, kBothHandsSlot);
				DrawAndWait(true);
				SleepMs(200);
				EquipItemAndWait(kIronDagger, kLeftHandSlot);
				SettleMs(300);
				probeRunningUnsheathe("1H_GS_plus_Dagger");

				// 3. 2x Iron Greatsword (sheathed deferred auto-grip + 2 cycles running unsheathe)
				ResetPlayerClean();
				SetSettings(false, true, false, true);
				EquipItemAndWait(kIronGreatsword, kBothHandsSlot);
				SleepMs(150);
				equipSecondSame(kIronGreatsword);
				probeRunningUnsheathe("2xGS_deferred_draw");
				probeRunningUnsheathe("2xGS_cycle1");
				probeRunningUnsheathe("2xGS_cycle2");

				// 4. 2x Iron Warhammer
				ResetPlayerClean();
				SetSettings(false, true, false, true);
				EquipItemAndWait(kIronWarhammer, kBothHandsSlot);
				DrawAndWait(true);
				SleepMs(200);
				equipSecondSame(kIronWarhammer);
				probeRunningUnsheathe("2xWH_cycle1");
			} });

			// 41. IED/SDS/OAR-IEDCE detection & live integration toggle
			suite.push_back({ "41_ied_detection_and_toggle", [](TestContext& t) {
				SetSettings(true, true, false, true, true);
				auto stOn = CaptureState();
				t.Check(stOn.modState.iedDetected, "expected IED detected");
				t.Check(stOn.modState.sdsDetected, "expected SimpleDualSheath detected");
				t.Check(stOn.modState.sds2HLeftEnabled, "expected SimpleDualSheath [2HSword]/[2HAxe] Flags=Player enabled");
				t.Check(stOn.modState.oarIedceHooked, "expected OAR-IEDConditionExtensions hooked");
				t.Check(stOn.modState.iedDrawAnimActive, "expected iedDrawAnimActive=true when bIedIntegration=true");

				SetSettings(true, true, false, true, false);
				auto stOff = CaptureState();
				t.Check(!stOff.modState.iedDrawAnimActive, "expected iedDrawAnimActive=false when bIedIntegration=false");
				// Standalone fallback: 1H grip with sheathOnHip=false must still play 2H back-draw when integration is off
				EquipItemAndWait(kIronWarhammer, kBothHandsSlot);
				DrawAndWait(true);
				ToggleGrip();
				SettleMs(300);
				t.CheckSheatheAndUnsheathe("standalone_fallback", true, false, false);
				SetSettings(true, true, false, true, true);
			} });

			// 42. Equipped right & left 2H back/hip node placement + live sheathOnHip menu toggle
			suite.push_back({ "42_ied_left_and_dual_2h_back_hip_nodes", [](TestContext& t) {
				SetSettings(true, true, false, true, true);

				// Dual 2H (different forms: Greatsword R + Warhammer L) while sheathed -> back nodes
				EquipItemAndWait(kIronGreatsword, kBothHandsSlot);
				SettleMs(200);
				EquipItemAndWait(kIronWarhammer, kLeftHandSlot);
				SettleMs(400);
				auto stBack = CaptureState();
				t.Check(stBack.weaponState == 0, "expected sheathed after dual 2H equip");
				t.Check(stBack.modState.tracked == kIronGreatsword, "expected right 2H tracked immediately on sheathed auto-grip");
				t.Check(stBack.modState.leftTracked == kIronWarhammer, "expected left 2H tracked");
				t.Check(stBack.bones3P.weaponBack >= 1, "expected right 2H on WeaponBack (sheathOnHip=false)");
				t.Check(stBack.bones3P.weaponBackAxeMaceLeft >= 1 || stBack.bones3P.weaponBackLeft >= 1,
					"expected left 2H on WeaponBackAxeMaceLeft/WeaponBackLeft (sheathOnHip=false)");
				t.Check(stBack.bones3P.weaponSword == 0 && stBack.bones3P.weaponMace == 0 && stBack.bones3P.weaponAxe == 0,
					"expected no right hip weapon when sheathOnHip=false");
				t.Check(stBack.bones3P.weaponSwordLeft == 0 && stBack.bones3P.weaponMaceLeft == 0 && stBack.bones3P.weaponAxeLeft == 0,
					"expected no left hip weapon when sheathOnHip=false");

				// Under IED integration, sheathOnHip is disabled to avoid fighting IED Gear Nodes:
				// toggling sheathOnHip=true must keep both weapons on back nodes.
				ToggleSheathOnHipLive(true);
				SettleMs(300);
				auto stIedStayBack = CaptureState();
				t.Check(stIedStayBack.bones3P.weaponBack >= 1, "expected right 2H to stay on WeaponBack while IED integration is active");
				t.Check(stIedStayBack.bones3P.weaponBackAxeMaceLeft >= 1 || stIedStayBack.bones3P.weaponBackLeft >= 1,
					"expected left 2H to stay on left back node while IED integration is active");
				t.Check(stIedStayBack.bones3P.weaponSword == 0 && stIedStayBack.bones3P.weaponMaceLeft == 0,
					"expected hip nodes empty while IED integration is active");

				// Disable IED integration (standalone mode) -> live hip toggle moves both hands to hip
				SetSettings(true, true, false, true, false);
				ToggleSheathOnHipLive(true);
				SettleMs(300);
				auto stHip = CaptureState();
				t.Check(stHip.bones3P.weaponSword >= 1, "expected right greatsword moved to WeaponSword on standalone live hip toggle");
				t.Check(stHip.bones3P.weaponMaceLeft >= 1, "expected left warhammer moved to WeaponMaceLeft on standalone live hip toggle");
				t.Check(stHip.bones3P.weaponBack == 0, "expected WeaponBack empty after standalone live hip toggle");
				t.Check(stHip.bones3P.weaponBackAxeMaceLeft == 0 && stHip.bones3P.weaponBackLeft == 0,
					"expected left back nodes empty after standalone live hip toggle");

				// Draw from hip -> both weapons must be in hands (WEAPON + SHIELD)
				DrawAndWait(true);
				SettleMs(300);
				auto stHipDrawn = CaptureState();
				t.Check(stHipDrawn.bones3P.weaponHand >= 1, "expected right 2H in WEAPON hand after hip draw");
				t.Check(stHipDrawn.bones3P.shield >= 1, "expected left 2H in SHIELD hand after hip draw");
				t.Check(stHipDrawn.bones3P.weaponSword == 0 && stHipDrawn.bones3P.weaponMaceLeft == 0,
					"expected hip nodes empty while drawn");

				// Sheathe back to hip, then live toggle true -> false: both return to back
				DrawAndWait(false);
				SettleMs(400);
				ToggleSheathOnHipLive(false);
				SettleMs(300);
				auto stBack2 = CaptureState();
				t.Check(stBack2.bones3P.weaponBack >= 1, "expected right greatsword returned to WeaponBack on live back toggle");
				t.Check(stBack2.bones3P.weaponBackAxeMaceLeft >= 1 || stBack2.bones3P.weaponBackLeft >= 1,
					"expected left warhammer returned to left back node on live back toggle");
				t.Check(stBack2.bones3P.weaponSword == 0 && stBack2.bones3P.weaponMaceLeft == 0,
					"expected hip nodes empty after live back toggle");
			} });

			// 43. Initial unsheathe vs subsequent unsheathe (no mid-draw stutter / no 2H clip bleed)
			suite.push_back({ "43_ied_initial_vs_subsequent_unsheathe", [](TestContext& t) {
				SetSettings(false, true, false, true, true);

				// Equip 2H R + 2H L while sheathed -> check state BEFORE initial draw
				EquipItemAndWait(kIronGreatsword, kBothHandsSlot);
				SettleMs(200);
				EquipItemAndWait(kIronWarhammer, kLeftHandSlot);
				SettleMs(300);
				auto stPre = CaptureState();
				t.Check(stPre.graph3P.mode == 1, "expected iGripSwitchMode==1 BEFORE initial unsheathe (no mid-draw flip)");
				t.Check(stPre.graph3P.rt == 1 || stPre.graph3P.rt == 3 || stPre.graph3P.rt == 4,
					"expected iRightHandType==1H BEFORE initial unsheathe, got " + std::to_string(stPre.graph3P.rt));

				// Initial unsheathe
				const auto mark1 = EventMark();
				DrawAndWait(true);
				SettleMs(300);
				auto stDraw1 = CaptureState();
				int draws1 = 0;
				{
					std::lock_guard lock(g_eventMutex);
					for (std::size_t i = mark1; i < g_events.size(); ++i) {
						if (g_events[i].tag == "BeginWeaponDraw") ++draws1;
					}
				}
				t.Check(draws1 == 1, "initial unsheathe: expected 1 BeginWeaponDraw, got " + std::to_string(draws1));
				t.Check(stDraw1.graph3P.mode == 1, "initial unsheathe: expected mode==1");
				t.Check(!ClipsContainAny(stDraw1.graph3P.clips, { "2hm_", "2hw_", "2hc_" }),
					"initial unsheathe: unexpected 2H clip active after draw");

				// Sheathe & 2nd unsheathe
				t.CheckSheatheAndUnsheathe("subsequent_unsheathe_dual_2h", true, false, false);
			} });

			// 44. Favorited 2H weapons in IED must not overlap on the same back or hip side
			suite.push_back({ "44_ied_favorited_2h_no_overlap", [](TestContext& t) {
				struct IedSlotCounts {
					int backRight{ 0 };
					int backLeft{ 0 };
					int hipLeft{ 0 };
					int hipRight{ 0 };
				};
				auto CountIedDisplays = []() -> IedSlotCounts {
					IedSlotCounts c{};
					RunOnGameThread([&c] {
						auto* player = RE::PlayerCharacter::GetSingleton();
						auto* root = player ? player->Get3D(false) : nullptr;
						if (!root) return;
						auto countObj = [&](const char* name) { return CountNodeChildren(root, name); };
						c.backRight = countObj("WeaponBack") + countObj("OBJECT R WeaponBack") +
						              countObj("WeaponBackAxeMace") + countObj("OBJECT R WeaponBackAxeMace");
						c.backLeft  = countObj("WeaponBackLeft") + countObj("OBJECT R WeaponBackLeft") +
						              countObj("WeaponBackAxeMaceLeft") + countObj("OBJECT R WeaponBackAxeMaceLeft");
						c.hipLeft   = countObj("WeaponSword") + countObj("OBJECT R WeaponSword") +
						              countObj("WeaponAxeLeft") + countObj("OBJECT R WeaponAxeLeft") +
						              countObj("WeaponMaceLeft") + countObj("OBJECT R WeaponMaceLeft");
						c.hipRight  = countObj("WeaponSwordLeft") + countObj("OBJECT R WeaponSwordLeft") +
						              countObj("WeaponAxe") + countObj("OBJECT R WeaponAxe") +
						              countObj("WeaponMace") + countObj("OBJECT R WeaponMace");
					});
					return c;
				};
				auto CheckNoSideOverlap = [&](const char* phase, const IedSlotCounts& c) {
					t.Check(c.backRight <= 1, std::string(phase) + ": right back has >1 weapon (" + std::to_string(c.backRight) + ")");
					t.Check(c.backLeft <= 1,  std::string(phase) + ": left back has >1 weapon (" + std::to_string(c.backLeft) + ")");
					t.Check(c.hipLeft <= 1,   std::string(phase) + ": left hip has >1 weapon (" + std::to_string(c.hipLeft) + ")");
					t.Check(c.hipRight <= 1,  std::string(phase) + ": right hip has >1 weapon (" + std::to_string(c.hipRight) + ")");
				};

				// Ensure isolated 1x inventory count (tests 39/40 add a second copy for dual-wielding same FormID)
				RunOnGameThread([] {
					auto* player = RE::PlayerCharacter::GetSingleton();
					if (!player) return;
					for (RE::FormID id : { kIronGreatsword, kIronWarhammer }) {
						if (auto* obj = RE::TESForm::LookupByID<RE::TESBoundObject>(id)) {
							auto counts = player->GetInventoryCounts([obj](RE::TESBoundObject& it) { return &it == obj; });
							const int have = counts.contains(obj) ? counts[obj] : 0;
							if (have > 1) {
								player->RemoveItem(obj, have - 1, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
							}
						}
					}
				});
				SleepMs(150);
				SetSettings(true, true, false, true, true);
				SetItemFavorite(kIronGreatsword, true);
				SetItemFavorite(kIronWarhammer, true);

				// Neither equipped: both displayed by IED as favorites -> must be on opposite sides
				ResetPlayerClean();
				SleepMs(800);
				CheckNoSideOverlap("neither_equipped", CountIedDisplays());

				// Equip Warhammer in right hand (Greatsword still favorited): must not overlap on either side
				EquipItemAndWait(kIronWarhammer, kBothHandsSlot);
				SleepMs(600);
				CheckNoSideOverlap("warhammer_equipped", CountIedDisplays());

				// Equip Greatsword in right hand (Warhammer still favorited): must not overlap on either side
				EquipItemAndWait(kIronGreatsword, kBothHandsSlot);
				SleepMs(600);
				CheckNoSideOverlap("greatsword_equipped", CountIedDisplays());

				SetItemFavorite(kIronGreatsword, false);
				SetItemFavorite(kIronWarhammer, false);
			} });

			return suite;
		}

		void WriteResultsJson(const std::vector<TestResult>& a_results, bool a_complete, bool a_stoppedEarly = false)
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
			out << "  \"stopped_early\": " << (a_stoppedEarly ? "true" : "false") << ",\n";
			out << "  \"save\": \"" << JsonEscape(g_cfg.saveName) << "\",\n";
			out << "  \"passed\": " << passed << ",\n";
			out << "  \"failed\": " << failed << ",\n";
			{
				std::vector<std::pair<std::uint32_t, WaitSite>> sites;
				{
					std::lock_guard lock(g_waitMutex);
					sites.assign(g_waitSites.begin(), g_waitSites.end());
				}
				std::ranges::sort(sites, [](const auto& a, const auto& b) { return a.second.ms > b.second.ms; });
				if (sites.size() > 25) {
					sites.resize(25);
				}
				out << "  \"wait_hotspots\": [\n";
				for (std::size_t i = 0; i < sites.size(); ++i) {
					const auto& [line, site] = sites[i];
					out << "    {\"line\": " << line << ", \"ms\": " << site.ms << ", \"calls\": " << site.calls
					    << ", \"capped\": " << site.capped << "}" << (i + 1 < sites.size() ? "," : "") << "\n";
				}
				out << "  ],\n";
			}
			out << "  \"tests\": [\n";
			for (std::size_t i = 0; i < a_results.size(); ++i) {
				const auto& r = a_results[i];
				out << "    {\n";
				out << "      \"name\": \"" << JsonEscape(r.name) << "\",\n";
				out << "      \"passed\": " << (r.passed ? "true" : "false") << ",\n";
				out << "      \"duration_ms\": " << r.durationMs << ",\n";
				out << "      \"wait_ms\": " << r.waitMs << ",\n";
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
					    << ", \"bound_inv\": " << s.boundInventoryCount
					    << ", \"rt3\": " << s.graph3P.rt << ", \"re3\": " << s.graph3P.re << ", \"lt3\": " << s.graph3P.lt
					    << ", \"mode3\": " << s.graph3P.mode << ", \"iState3\": " << s.graph3P.iState
					    << ", \"rt1\": " << s.graph1P.rt << ", \"re1\": " << s.graph1P.re << ", \"lt1\": " << s.graph1P.lt
					    << ", \"mode1\": " << s.graph1P.mode
					    << ", \"bones3\": {\"hand\":" << s.bones3P.weaponHand << ",\"back\":" << s.bones3P.weaponBack
					    << ",\"backL\":" << s.bones3P.weaponBackLeft << ",\"backAxeL\":" << s.bones3P.weaponBackAxeMaceLeft
					    << ",\"mace\":" << s.bones3P.weaponMace << ",\"axe\":" << s.bones3P.weaponAxe
					    << ",\"sword\":" << s.bones3P.weaponSword << ",\"swordL\":" << s.bones3P.weaponSwordLeft
					    << ",\"axeL\":" << s.bones3P.weaponAxeLeft << ",\"maceL\":" << s.bones3P.weaponMaceLeft
					    << ",\"shield\":" << s.bones3P.shield << ",\"torch\":" << s.bones3P.torch << "}"
					    << ", \"bones1\": {\"hand\":" << s.bones1P.weaponHand << ",\"shield\":" << s.bones1P.shield
					    << ",\"torch\":" << s.bones1P.torch << "},\n";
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

			TeleportToTestArena();
			EnsureInventory();
			auto baseSuite = BuildTestSuite();
			struct RunEntry {
				std::string name;
				TestFn      fn;
				bool        locomotion;
				bool        firstPerson;
			};
			std::vector<RunEntry> runnable;
			for (const auto& tc : baseSuite) {
				runnable.push_back({ tc.name, tc.fn, false, false });
			}
			for (const auto& tc : baseSuite) {
				runnable.push_back({ tc.name + "_1p", tc.fn, false, true });
			}
			for (const auto& tc : baseSuite) {
				if (tc.name == "15_movement_walk_run_erratic" ||
					tc.name == "24_locomotion_transitions_static_and_bound" ||
					tc.name == "32_locomotion_torch_equip_and_re_equip_2h" ||
					tc.name == "36_bound_2h_running_equip_left_2h" ||
					tc.name == "40_unsheathe_locomotion_no_tpose") {
					continue;
				}
				runnable.push_back({ tc.name + "_moving", tc.fn, true, false });
			}

			static constexpr std::string_view kSmokeTests[] = {
				"01_control_2h_warhammer",
				"03_manual_warhammer_hip",
				"04_manual_warhammer_back",
				"07_auto_grip_torch",
				"09_auto_grip_spell",
				"11_bound_2h_manual_and_spell",
				"23_bound_2h_torch_and_spell_sheathe_dispel",
				"24_locomotion_transitions_static_and_bound",
				"35_dual_wield_2h_and_auto_grip",
				"40_unsheathe_locomotion_no_tpose",
			};
			const auto filters = SplitCsv(ToLower(g_cfg.filter));
			auto selected = [&](const RunEntry& a_entry) {
				if (!g_cfg.tests.empty()) {
					return std::ranges::find(g_cfg.tests, a_entry.name) != g_cfg.tests.end();
				}
				if (g_cfg.tier == "smoke" && (a_entry.locomotion || a_entry.firstPerson ||
												 std::ranges::find(kSmokeTests, a_entry.name) == std::ranges::end(kSmokeTests))) {
					return false;
				}
				const auto lowerName = ToLower(a_entry.name);
				return filters.empty() || std::ranges::any_of(filters, [&](const std::string& f) {
					return lowerName.find(f) != std::string::npos;
				});
			};

			std::vector<TestResult> results;
			bool                    stoppedEarly = false;
			for (auto& tc : runnable) {
				if (!selected(tc)) {
					continue;
				}
				g_locomotionMode.store(tc.locomotion, std::memory_order_release);
				g_firstPersonMode.store(tc.firstPerson, std::memory_order_release);
				SKSE::log::info("[TEST START] {}", tc.name);
				ResetPlayerClean();
				{
					std::scoped_lock lk(g_extraInvMutex);
					g_extraInvError.clear();
				}
				TestContext ctx;
				ctx.result.name = tc.name;
				g_testWaitMs.store(0, std::memory_order_relaxed);
				const auto t0 = NowMs();
				try {
					tc.fn(ctx);
				} catch (const std::exception& e) {
					ctx.Check(false, std::string("exception: ") + e.what());
				}
				{
					std::string invErr;
					{
						std::scoped_lock lk(g_extraInvMutex);
						invErr = g_extraInvError;
					}
					if (!invErr.empty()) {
						ctx.Check(false, "ExtraDataList invariant violated: " + invErr);
					}
				}
				ctx.result.durationMs = NowMs() - t0;
				ctx.result.waitMs = g_testWaitMs.load(std::memory_order_relaxed);
				SKSE::log::info("[TEST {}] {} ({} ms, waited {} ms)", ctx.result.passed ? "PASS" : "FAIL", tc.name,
					ctx.result.durationMs, ctx.result.waitMs);
				const bool failed = !ctx.result.passed;
				results.push_back(std::move(ctx.result));
				WriteResultsJson(results, false);
				if (failed && g_cfg.failFast) {
					stoppedEarly = true;
					SKSE::log::info("fail-fast: stopping after {}", tc.name);
					break;
				}
			}

			g_locomotionMode.store(false, std::memory_order_release);
			g_firstPersonMode.store(false, std::memory_order_release);
			ResetPlayerClean();
			WriteResultsJson(results, true, stoppedEarly);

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
				InstallMoveHook();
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
	SKSE::log::info("GripSwitchTests armed: save='{}' tier={} filter='{}' tests={} fail_fast={} results='{}'",
		GripSwitchTests::g_cfg.saveName,
		GripSwitchTests::g_cfg.tier,
		GripSwitchTests::g_cfg.filter,
		GripSwitchTests::g_cfg.tests.size(),
		GripSwitchTests::g_cfg.failFast,
		GripSwitchTests::g_cfg.resultsPath);
	if (auto* msg = SKSE::GetMessagingInterface()) {
		msg->RegisterListener(GripSwitchTests::MessageHandler);
	}
	return true;
}
