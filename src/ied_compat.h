#pragma once

#include <SimpleIni.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>

#include <Windows.h>

namespace GripSwitch::IedCompat
{
	class PluginInterfaceBase
	{
	public:
		virtual std::uint32_t GetPluginVersion() const = 0;
		virtual const char*   GetPluginName() const = 0;
		virtual std::uint32_t GetInterfaceVersion() const = 0;
		virtual const char*   GetInterfaceName() const = 0;
		virtual std::uint64_t GetUniqueID() const = 0;
	};

	class PluginInterfaceIED : public PluginInterfaceBase
	{
	public:
		static constexpr std::uint64_t UNIQUE_ID = 0xBD869D3E87EF7D51ULL;
		static constexpr const char*   PLUGIN_DLL = "ImmersiveEquipmentDisplays.dll";

		enum class WeaponPlacementID : std::uint8_t
		{
			None = 0,
			Default = 1,
			OnBack = 2,
			OnBackHip = 3,
			Ankle = 4,
			AtHip = 5,
			Frostfall = 6,
			BowShoulder = 7,
			Reverse = 8,
			Hand = 9,
		};

		virtual WeaponPlacementID GetPlacementHintForGearNode(RE::TESObjectREFR* a_actor, std::uint32_t a_id) const = 0;
		virtual WeaponPlacementID GetPlacementHintForEquippedWeapon(RE::TESObjectREFR* a_refr, bool a_leftHand) const = 0;
		virtual RE::BSString      GetGearNodeParentName(RE::TESObjectREFR* a_refr, std::uint32_t a_id) const = 0;
		virtual std::int32_t      GetPluginOption(std::uint32_t a_key) const = 0;
	};

	class PluginInterfaceSDS : public PluginInterfaceBase
	{
	public:
		static constexpr std::uint64_t UNIQUE_ID = 0x3180B30EFCC0DB62ULL;
		static constexpr const char*   PLUGIN_DLL = "SimpleDualSheath.dll";

		virtual bool GetShieldOnBackEnabled(RE::Actor* a_actor) const = 0;
		virtual void RegisterForPlayerShieldOnBackEvent(void* a_sink) = 0;
		virtual bool IsWeaponNodeSharingDisabled() const = 0;
	};

	struct GripQuery
	{
		bool (*isEnabled)(){ nullptr };
		bool (*isSheathOnHip)(){ nullptr };
		bool (*isRightTracked)(){ nullptr };
		bool (*isLeftTracked)(){ nullptr };
		bool (*isRightOar1H)(){ nullptr };
		bool (*isLeftOar1H)(){ nullptr };
		RE::BGSEquipSlot* (*getRightSlot)(){ nullptr };
		RE::BGSEquipSlot* (*getLeftSlot)(){ nullptr };
	};

	namespace detail
	{
		using CustomCondEvalImplFn = bool (*)(const void*, RE::TESObjectREFR*, RE::hkbClipGenerator*);

		inline GripQuery           g_query{};
		inline PluginInterfaceIED* g_iedApi{ nullptr };
		inline PluginInterfaceSDS* g_sdsApi{ nullptr };
		inline bool                g_sdsLoaded{ false };
		inline bool                g_sds2HSwordEnabled{ false };
		inline bool                g_sds2HAxeEnabled{ false };
		inline bool                g_hookedEquipSlot{ false };
		inline bool                g_hookedPlacement{ false };
		inline CustomCondEvalImplFn g_origHasEquipSlot{ nullptr };
		inline CustomCondEvalImplFn g_origNodePlacement{ nullptr };

		template <class T>
		T* QueryPluginInterface(const char* a_dll)
		{
			const auto mod = ::GetModuleHandleA(a_dll);
			if (!mod) {
				return nullptr;
			}
			using GetFn = T* (*)();
			const auto fn = reinterpret_cast<GetFn>(::GetProcAddress(mod, "SKMP_GetPluginInterface"));
			if (!fn) {
				return nullptr;
			}
			auto* intfc = fn();
			if (!intfc || intfc->GetUniqueID() != T::UNIQUE_ID) {
				return nullptr;
			}
			return intfc;
		}

		inline std::uintptr_t FindBytesInSection(
			std::uintptr_t a_base,
			const IMAGE_SECTION_HEADER* a_secs,
			WORD a_secCount,
			const char* a_secName,
			const void* a_needle,
			std::size_t a_len)
		{
			for (WORD i = 0; i < a_secCount; ++i) {
				if (std::strncmp(reinterpret_cast<const char*>(a_secs[i].Name), a_secName, 8) != 0) {
					continue;
				}
				const auto* start = reinterpret_cast<const std::uint8_t*>(a_base + a_secs[i].VirtualAddress);
				const auto size = static_cast<std::size_t>(a_secs[i].Misc.VirtualSize);
				if (size < a_len) {
					continue;
				}
				for (std::size_t off = 0; off + a_len <= size; ++off) {
					if (std::memcmp(start + off, a_needle, a_len) == 0) {
						return reinterpret_cast<std::uintptr_t>(start + off);
					}
				}
			}
			return 0;
		}

		inline bool HookVtableSlotByRtti(
			HMODULE a_mod,
			const char* a_rttiName,
			std::size_t a_rttiNameSize,
			std::size_t a_vfuncSlot,
			void* a_detour,
			CustomCondEvalImplFn& a_origOut)
		{
			const auto base = reinterpret_cast<std::uintptr_t>(a_mod);
			const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
			if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
			const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
			if (nt->Signature != IMAGE_NT_SIGNATURE) return false;

			const auto* secs = IMAGE_FIRST_SECTION(nt);
			const auto secCount = nt->FileHeader.NumberOfSections;

			const auto nameAddr = FindBytesInSection(base, secs, secCount, ".data", a_rttiName, a_rttiNameSize);
			if (!nameAddr) {
				return false;
			}
			const auto tdRva = static_cast<std::uint32_t>((nameAddr - 16) - base);
			const std::uint32_t colPat[4] = { 1u, 0u, 0u, tdRva };
			const auto colAddr = FindBytesInSection(base, secs, secCount, ".rdata", colPat, sizeof(colPat));
			if (!colAddr) {
				return false;
			}
			const auto vtMeta = FindBytesInSection(base, secs, secCount, ".rdata", &colAddr, sizeof(colAddr));
			if (!vtMeta) {
				return false;
			}
			auto* slotPtr = reinterpret_cast<std::uintptr_t*>(
				vtMeta + sizeof(std::uintptr_t) + a_vfuncSlot * sizeof(std::uintptr_t));
			DWORD oldProt = 0;
			if (!::VirtualProtect(slotPtr, sizeof(std::uintptr_t), PAGE_READWRITE, &oldProt)) {
				return false;
			}
			a_origOut = reinterpret_cast<CustomCondEvalImplFn>(*slotPtr);
			*slotPtr = reinterpret_cast<std::uintptr_t>(a_detour);
			::VirtualProtect(slotPtr, sizeof(std::uintptr_t), oldProt, &oldProt);
			return true;
		}

		inline bool HasFlagToken(const char* a_flags, const char* a_token)
		{
			if (!a_flags || !*a_flags || !a_token || !*a_token) {
				return false;
			}
			const std::size_t tokLen = std::strlen(a_token);
			const char* p = a_flags;
			while (*p) {
				while (*p == ' ' || *p == '\t' || *p == '|') {
					++p;
				}
				const char* start = p;
				while (*p && *p != '|') {
					++p;
				}
				const char* end = p;
				while (end > start && (end[-1] == ' ' || end[-1] == '\t')) {
					--end;
				}
				if (static_cast<std::size_t>(end - start) == tokLen &&
					_strnicmp(start, a_token, tokLen) == 0) {
					return true;
				}
			}
			return false;
		}

		inline bool OnIedHasEquipmentSlotEvaluateImpl(
			const void* a_self,
			RE::TESObjectREFR* a_refr,
			RE::hkbClipGenerator* a_clip)
		{
			if (g_query.isEnabled && g_query.isEnabled() && a_self && a_refr) {
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (player && a_refr == player) {
					auto* vtbl = *reinterpret_cast<const std::uintptr_t* const*>(a_self);
					using GetNumFn = std::uint32_t (*)(const void*);
					using GetCompFn = void* (*)(const void*, std::uint32_t);
					if (reinterpret_cast<GetNumFn>(vtbl[19])(a_self) >= 2) {
						auto* boolComp = reinterpret_cast<GetCompFn>(vtbl[20])(a_self, 0);
						auto* formComp = reinterpret_cast<GetCompFn>(vtbl[20])(a_self, 1);
						if (boolComp && formComp) {
							auto* boolVtbl = *reinterpret_cast<const std::uintptr_t* const*>(boolComp);
							using GetBoolFn = bool (*)(const void*);
							const bool isLeft = reinterpret_cast<GetBoolFn>(boolVtbl[11])(boolComp);
							const bool tracked = isLeft
								? (g_query.isLeftTracked && g_query.isLeftTracked())
								: (g_query.isRightTracked && g_query.isRightTracked());
							if (tracked) {
								auto* formVtbl = *reinterpret_cast<const std::uintptr_t* const*>(formComp);
								using GetFormFn = RE::TESForm* (*)(const void*);
								auto* matchForm = reinterpret_cast<GetFormFn>(formVtbl[11])(formComp);
								auto* expectedSlot = isLeft
									? (g_query.getLeftSlot ? g_query.getLeftSlot() : nullptr)
									: (g_query.getRightSlot ? g_query.getRightSlot() : nullptr);
								return matchForm && expectedSlot && matchForm == expectedSlot;
							}
						}
					}
				}
			}
			return g_origHasEquipSlot(a_self, a_refr, a_clip);
		}

		inline bool OnIedNodeEquippedPlacementEvaluateImpl(
			const void* a_self,
			RE::TESObjectREFR* a_refr,
			RE::hkbClipGenerator* a_clip)
		{
			if (g_query.isEnabled && g_query.isEnabled() && g_iedApi && a_self && a_refr) {
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (player && a_refr == player) {
					auto* vtbl = *reinterpret_cast<const std::uintptr_t* const*>(a_self);
					using GetNumFn = std::uint32_t (*)(const void*);
					using GetCompFn = void* (*)(const void*, std::uint32_t);
					if (reinterpret_cast<GetNumFn>(vtbl[19])(a_self) >= 3) {
						auto* boolComp = reinterpret_cast<GetCompFn>(vtbl[20])(a_self, 0);
						auto* cmpComp = reinterpret_cast<GetCompFn>(vtbl[20])(a_self, 1);
						auto* numComp = reinterpret_cast<GetCompFn>(vtbl[20])(a_self, 2);
						if (boolComp && cmpComp && numComp) {
							auto* boolVtbl = *reinterpret_cast<const std::uintptr_t* const*>(boolComp);
							using GetBoolFn = bool (*)(const void*);
							const bool isLeft = reinterpret_cast<GetBoolFn>(boolVtbl[11])(boolComp);
							const bool active = isLeft
								? (g_query.isLeftOar1H && g_query.isLeftOar1H())
								: (g_query.isRightOar1H && g_query.isRightOar1H());
							if (active) {
								using Placement = PluginInterfaceIED::WeaponPlacementID;
								Placement effective = Placement::Default;
								if (g_query.isSheathOnHip && g_query.isSheathOnHip()) {
									// Hip-sheathed gripped 2H weapon maps to 1H Default (hip) for Weapon Styles.
									effective = Placement::Default;
								} else {
									const auto raw = g_iedApi->GetPlacementHintForEquippedWeapon(a_refr, isLeft);
									if (raw == Placement::AtHip) {
										// User placed this hand's 2H weapon at the hip in IED -> 1H Default (hip) for Weapon Styles.
										effective = Placement::Default;
									} else if (raw == Placement::Default || raw == Placement::None) {
										// Back-sheathed gripped 2H weapon maps to 1H OnBack for Weapon Styles.
										effective = Placement::OnBack;
									} else {
										effective = raw;
									}
								}
								auto* numVtbl = *reinterpret_cast<const std::uintptr_t* const*>(numComp);
								using GetNumValFn = float (*)(const void*, RE::TESObjectREFR*);
								const auto target = static_cast<Placement>(
									reinterpret_cast<GetNumValFn>(numVtbl[11])(numComp, a_refr));
								auto* cmpVtbl = *reinterpret_cast<const std::uintptr_t* const*>(cmpComp);
								using GetCmpFn = bool (*)(const void*, float, float);
								return reinterpret_cast<GetCmpFn>(cmpVtbl[11])(
									cmpComp,
									static_cast<float>(effective),
									static_cast<float>(target));
							}
						}
					}
				}
			}
			return g_origNodePlacement(a_self, a_refr, a_clip);
		}
	}

	inline void Init(const GripQuery& a_query)
	{
		detail::g_query = a_query;

		detail::g_iedApi = detail::QueryPluginInterface<PluginInterfaceIED>(PluginInterfaceIED::PLUGIN_DLL);
		if (detail::g_iedApi) {
			SKSE::log::info("IED detected: {} v0x{:X} (interface v{})",
				detail::g_iedApi->GetPluginName(),
				detail::g_iedApi->GetPluginVersion(),
				detail::g_iedApi->GetInterfaceVersion());
		}

		detail::g_sdsLoaded = ::GetModuleHandleA(PluginInterfaceSDS::PLUGIN_DLL) != nullptr;
		detail::g_sdsApi = detail::QueryPluginInterface<PluginInterfaceSDS>(PluginInterfaceSDS::PLUGIN_DLL);
		if (detail::g_sdsLoaded) {
			CSimpleIniA sdsIni;
			sdsIni.SetUnicode();
			if (sdsIni.LoadFile("Data/SKSE/Plugins/SimpleDualSheath.ini") >= 0) {
				const char* f2hs = sdsIni.GetValue("2HSword", "Flags", "");
				const char* f2ha = sdsIni.GetValue("2HAxe", "Flags", "");
				detail::g_sds2HSwordEnabled = detail::HasFlagToken(f2hs, "Player");
				detail::g_sds2HAxeEnabled = detail::HasFlagToken(f2ha, "Player");
				SKSE::log::info("SimpleDualSheath detected (2HSword={}, 2HAxe={}, nodes='{}'/'{}')",
					detail::g_sds2HSwordEnabled,
					detail::g_sds2HAxeEnabled,
					sdsIni.GetValue("2HSword", "SheathNode", ""),
					sdsIni.GetValue("2HAxe", "SheathNode", ""));
				if (!detail::g_sds2HSwordEnabled || !detail::g_sds2HAxeEnabled) {
					SKSE::log::warn(
						"SimpleDualSheath.ini: add 'Flags=Player' under [2HSword] and [2HAxe] "
						"(with SheathNode=WeaponBackLeft / WeaponBackAxeMaceLeft) to display sheathed left-hand 2H weapons");
				}
			} else {
				SKSE::log::info("SimpleDualSheath detected (SimpleDualSheath.ini not found)");
			}
		}

		if (auto* iedceMod = ::GetModuleHandleA("OpenAnimationReplacer-IEDConditionExtensions.dll")) {
			constexpr char kEquipSlotRtti[] = ".?AVIEDHasEquipmentSlot@Conditions@@";
			constexpr char kPlacementRtti[] = ".?AVIEDNodeEquippedPlacementCondition@Conditions@@";
			detail::g_hookedEquipSlot = detail::HookVtableSlotByRtti(
				iedceMod, kEquipSlotRtti, sizeof(kEquipSlotRtti), 26,
				reinterpret_cast<void*>(&detail::OnIedHasEquipmentSlotEvaluateImpl),
				detail::g_origHasEquipSlot);
			detail::g_hookedPlacement = detail::HookVtableSlotByRtti(
				iedceMod, kPlacementRtti, sizeof(kPlacementRtti), 26,
				reinterpret_cast<void*>(&detail::OnIedNodeEquippedPlacementEvaluateImpl),
				detail::g_origNodePlacement);
			if (detail::g_hookedEquipSlot && detail::g_hookedPlacement) {
				SKSE::log::info(
					"hooked OpenAnimationReplacer-IEDConditionExtensions "
					"(IEDHasEquipmentSlot + IEDNodeEquippedPlacementCondition, player-only)");
			} else {
				SKSE::log::warn(
					"OAR-IEDConditionExtensions loaded, partial hook (equipSlot={}, placement={})",
					detail::g_hookedEquipSlot, detail::g_hookedPlacement);
			}
		}
	}

	inline bool HasIED() noexcept { return detail::g_iedApi != nullptr; }
	inline bool HasSDS() noexcept { return detail::g_sdsLoaded; }
	inline bool HasSds2HLeftEnabled() noexcept { return detail::g_sds2HSwordEnabled && detail::g_sds2HAxeEnabled; }
	inline bool HasOarIedce() noexcept { return detail::g_hookedEquipSlot && detail::g_hookedPlacement; }

	inline bool IsDrawAnimIntegrationActive() noexcept
	{
		return HasIED() && HasOarIedce() && detail::g_query.isEnabled && detail::g_query.isEnabled();
	}

	inline PluginInterfaceIED::WeaponPlacementID GetWeaponPlacement(
		RE::Actor* a_actor,
		RE::TESObjectWEAP* a_weap,
		bool a_isLeft = false) noexcept
	{
		using Placement = PluginInterfaceIED::WeaponPlacementID;
		if (!detail::g_iedApi || !a_actor || !a_weap) {
			return Placement::None;
		}
		if (a_actor->GetEquippedObject(a_isLeft) == a_weap) {
			const auto raw = detail::g_iedApi->GetPlacementHintForEquippedWeapon(a_actor, a_isLeft);
			if (raw != Placement::None) {
				return raw;
			}
		}
		// Fallback to the weapon's 2H gear node (e.g. during equip before slot commit).
		// GearNodeID: 5=kTwoHanded, 6=kTwoHandedAxeMace, 17=kTwoHandedLeft, 18=kTwoHandedAxeMaceLeft.
		const std::uint32_t primaryNode = a_isLeft
			? (a_weap->IsTwoHandedSword() ? 17u : 18u)
			: (a_weap->IsTwoHandedSword() ? 5u : 6u);
		const auto hint = detail::g_iedApi->GetPlacementHintForGearNode(a_actor, primaryNode);
		if (hint != Placement::None) {
			return hint;
		}
		if (!a_weap->IsTwoHandedSword()) {
			return detail::g_iedApi->GetPlacementHintForGearNode(a_actor, a_isLeft ? 17u : 5u);
		}
		return Placement::None;
	}

	inline bool IsWeaponAtHip(RE::Actor* a_actor, RE::TESObjectWEAP* a_weap, bool a_isLeft = false) noexcept
	{
		return GetWeaponPlacement(a_actor, a_weap, a_isLeft) == PluginInterfaceIED::WeaponPlacementID::AtHip;
	}

	inline std::string StatusSummary()
	{
		std::string s;
		auto append = [&](const char* a_name) {
			if (!s.empty()) s += " + ";
			s += a_name;
		};
		if (HasIED()) append("IED");
		if (HasSDS()) append(HasSds2HLeftEnabled() ? "SDS(2H-L)" : "SDS");
		if (HasOarIedce()) append("OAR-IEDCE");
		return s.empty() ? std::string("None detected") : s;
	}
}
