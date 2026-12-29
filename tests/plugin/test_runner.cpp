#include "PCH.h"
#include "test_ipc.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <fstream>
#include <functional>
#include <future>
#include <iomanip>
#include <map>
#include <mutex>
#include <source_location>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <filesystem>
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "d3d11.lib")
#include <d3d11.h>
#include <dxgi.h>

#include <windows.h>

namespace GripSwitchTests
{
	namespace
	{
		// Vanilla Skyrim.esm FormIDs (zero mod dependencies)
		constexpr RE::FormID kRightHandSlot = 0x00013F42;
		constexpr RE::FormID kLeftHandSlot = 0x00013F43;
		constexpr RE::FormID kBothHandsSlot = 0x00013F45;

		constexpr RE::FormID kIronWarhammer = 0x00013981;  // kTwoHandAxe (type 6)
		constexpr RE::FormID kIronGreatsword = 0x0001359D; // kTwoHandSword (type 5)
		constexpr RE::FormID kIronBattleaxe = 0x00013980;  // kTwoHandAxe (type 6, battleaxe)
		constexpr RE::FormID kIronDagger = 0x0001397E;     // kOneHandDagger (type 2)
		constexpr RE::FormID kIronSword = 0x00012EB7;      // kOneHandSword (type 1)
		constexpr RE::FormID kHuntingBow = 0x00013985;     // kBow
		constexpr RE::FormID kIronShield = 0x00012EB6;     // Shield
		constexpr RE::FormID kTorch = 0x0001D4EC;          // Torch
		constexpr RE::FormID kFlamesSpell = 0x00012FCD;    // Flames
		constexpr RE::FormID kHealingSpell = 0x00012FCC;   // Healing
		constexpr RE::FormID kBoundBattleaxeSpell = 0x000211EC;
		constexpr RE::FormID kBoundBattleaxe = 0x00058F5E;

		struct RunConfig
		{
			bool                     enabled{ false };
			std::string              saveName;
			std::string              filter;
			std::string              tier{ "full" };
			std::vector<std::string> tests;  // exact run names (--rerun-failed); overrides filter and tier
			bool                     failFast{ false };
			std::string              resultsPath;
			bool                     exitAfter{ true };
			std::string              screenshotsDir;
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
			constexpr auto envName = L"GRIPSWITCH_TEST_CFG";
			const auto size = ::GetEnvironmentVariableW(envName, nullptr, 0);
			if (size == 0) {
				return false;
			}
			std::wstring configPath(size, L'\0');
			const auto length = ::GetEnvironmentVariableW(envName, configPath.data(), size);
			if (length == 0 || length >= size) {
				return false;
			}
			configPath.resize(length);
			std::ifstream f{ std::filesystem::path(configPath) };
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
				} else if (key == "screenshots_dir") {
					g_cfg.screenshotsDir = val;
				}
			}
			return std::filesystem::path(g_cfg.resultsPath).is_absolute();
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
		HWND FindSkyrimWindow()
		{
			struct FindCtx { DWORD pid; HWND best; LONG bestArea; };
			FindCtx ctx{ ::GetCurrentProcessId(), nullptr, 0 };
			::EnumWindows([](HWND a_hwnd, LPARAM a_lp) -> BOOL {
				auto* c = reinterpret_cast<FindCtx*>(a_lp);
				DWORD pid = 0;
				::GetWindowThreadProcessId(a_hwnd, &pid);
				if (pid != c->pid || !::IsWindowVisible(a_hwnd)) {
					return TRUE;
				}
				RECT rc{};
				if (::GetClientRect(a_hwnd, &rc)) {
					const LONG w = rc.right - rc.left;
					const LONG h = rc.bottom - rc.top;
					if (w >= 320 && h >= 200 && (w * h) > c->bestArea) {
						c->best = a_hwnd;
						c->bestArea = w * h;
					}
				}
				return TRUE;
			}, reinterpret_cast<LPARAM>(&ctx));
			return ctx.best;
		}

		bool SaveD3D11BackbufferBmp(const std::string& a_path)
		{
			auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
			if (!renderer) return false;
			const auto& rt = renderer->GetRuntimeData();
			auto* device = reinterpret_cast<ID3D11Device*>(rt.forwarder);
			auto* context = reinterpret_cast<ID3D11DeviceContext*>(rt.context);
			auto* swapChain = reinterpret_cast<IDXGISwapChain*>(rt.renderWindows[0].swapChain);
			if (!device || !context || !swapChain) return false;

			ID3D11Texture2D* backBuf = nullptr;
			if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuf))) || !backBuf) {
				return false;
			}

			D3D11_TEXTURE2D_DESC desc{};
			backBuf->GetDesc(&desc);
			D3D11_TEXTURE2D_DESC stagingDesc = desc;
			stagingDesc.Usage = D3D11_USAGE_STAGING;
			stagingDesc.BindFlags = 0;
			stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			stagingDesc.MiscFlags = 0;
			stagingDesc.SampleDesc.Count = 1;
			stagingDesc.SampleDesc.Quality = 0;

			ID3D11Texture2D* staging = nullptr;
			HRESULT hr = device->CreateTexture2D(&stagingDesc, nullptr, &staging);
			if (FAILED(hr) || !staging) {
				backBuf->Release();
				return false;
			}

			renderer->Lock();
			context->CopyResource(staging, backBuf);
			D3D11_MAPPED_SUBRESOURCE mapped{};
			hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped);
			bool saved = false;
			if (SUCCEEDED(hr) && mapped.pData) {
				const int w = static_cast<int>(desc.Width);
				const int h = static_cast<int>(desc.Height);
				const DWORD stride = ((static_cast<DWORD>(w) * 3u + 3u) & ~3u);
				const DWORD imgSize = stride * static_cast<DWORD>(h);
				std::vector<std::uint8_t> bgr(imgSize, 0);
				const bool isBgra = (desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM || desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
				                     desc.Format == DXGI_FORMAT_B8G8R8X8_UNORM || desc.Format == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB);
				const auto* srcBase = static_cast<const std::uint8_t*>(mapped.pData);
				for (int y = 0; y < h; ++y) {
					const auto* srcRow = srcBase + static_cast<std::size_t>(h - 1 - y) * mapped.RowPitch;
					auto* dstRow = bgr.data() + static_cast<std::size_t>(y) * stride;
					if (isBgra) {
						for (int x = 0; x < w; ++x) {
							dstRow[x * 3 + 0] = srcRow[x * 4 + 0];
							dstRow[x * 3 + 1] = srcRow[x * 4 + 1];
							dstRow[x * 3 + 2] = srcRow[x * 4 + 2];
						}
					} else {
						for (int x = 0; x < w; ++x) {
							dstRow[x * 3 + 0] = srcRow[x * 4 + 2];
							dstRow[x * 3 + 1] = srcRow[x * 4 + 1];
							dstRow[x * 3 + 2] = srcRow[x * 4 + 0];
						}
					}
				}
				context->Unmap(staging, 0);
				renderer->Unlock();

				std::error_code ec;
				std::filesystem::create_directories(std::filesystem::path(a_path).parent_path(), ec);
				std::ofstream f(a_path, std::ios::binary | std::ios::trunc);
				if (f.is_open()) {
					BITMAPFILEHEADER bfh{};
					bfh.bfType = 0x4D42;
					bfh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
					bfh.bfSize = bfh.bfOffBits + imgSize;
					BITMAPINFOHEADER bih{};
					bih.biSize = sizeof(BITMAPINFOHEADER);
					bih.biWidth = w;
					bih.biHeight = h;
					bih.biPlanes = 1;
					bih.biBitCount = 24;
					bih.biCompression = BI_RGB;
					bih.biSizeImage = imgSize;
					f.write(reinterpret_cast<const char*>(&bfh), sizeof(bfh));
					f.write(reinterpret_cast<const char*>(&bih), sizeof(bih));
					f.write(reinterpret_cast<const char*>(bgr.data()), imgSize);
					saved = f.good();
				}
			} else {
				renderer->Unlock();
			}

			staging->Release();
			backBuf->Release();
			return saved;
		}

		bool SaveWindowBmp(HWND a_hwnd, const std::string& a_path)
		{
			if (SaveD3D11BackbufferBmp(a_path)) {
				return true;
			}
			if (!a_hwnd) return false;
			RECT rc{};
			if (!::GetClientRect(a_hwnd, &rc)) return false;
			const int w = rc.right - rc.left;
			const int h = rc.bottom - rc.top;
			if (w <= 0 || h <= 0) return false;

			HDC screenDC = ::GetDC(nullptr);
			HDC memDC = ::CreateCompatibleDC(screenDC);
			BITMAPINFO bmi{};
			bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
			bmi.bmiHeader.biWidth = w;
			bmi.bmiHeader.biHeight = h;
			bmi.bmiHeader.biPlanes = 1;
			bmi.bmiHeader.biBitCount = 24;
			bmi.bmiHeader.biCompression = BI_RGB;

			void* bits = nullptr;
			HBITMAP hbm = ::CreateDIBSection(memDC, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
			if (!hbm || !bits) {
				if (hbm) ::DeleteObject(hbm);
				::DeleteDC(memDC);
				::ReleaseDC(nullptr, screenDC);
				return false;
			}
			HGDIOBJ oldObj = ::SelectObject(memDC, hbm);

			const DWORD stride = ((static_cast<DWORD>(w) * 3u + 3u) & ~3u);
			const DWORD imgSize = stride * static_cast<DWORD>(h);

			// PW_CLIENTONLY (0x1) | PW_RENDERFULLCONTENT (0x2) captures D3D11 DWM content reliably
			BOOL ok = ::PrintWindow(a_hwnd, memDC, 0x00000001u | 0x00000002u);
			bool nonBlack = false;
			if (ok) {
				const auto* px = static_cast<const std::uint8_t*>(bits);
				for (DWORD i = 0; i < imgSize; i += 97) {
					if (px[i] != 0) { nonBlack = true; break; }
				}
			}
			if (!ok || !nonBlack) {
				POINT pt{ 0, 0 };
				::ClientToScreen(a_hwnd, &pt);
				ok = ::BitBlt(memDC, 0, 0, w, h, screenDC, pt.x, pt.y, SRCCOPY);
			}

			bool saved = false;
			if (ok) {
				std::error_code ec;
				std::filesystem::create_directories(std::filesystem::path(a_path).parent_path(), ec);
				std::ofstream f(a_path, std::ios::binary | std::ios::trunc);
				if (f.is_open()) {
					BITMAPFILEHEADER bfh{};
					bfh.bfType = 0x4D42; // "BM"
					bfh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
					bfh.bfSize = bfh.bfOffBits + imgSize;
					bmi.bmiHeader.biSizeImage = imgSize;
					f.write(reinterpret_cast<const char*>(&bfh), sizeof(bfh));
					f.write(reinterpret_cast<const char*>(&bmi.bmiHeader), sizeof(bmi.bmiHeader));
					f.write(static_cast<const char*>(bits), imgSize);
					saved = f.good();
				}
			}

			::SelectObject(memDC, oldObj);
			::DeleteObject(hbm);
			::DeleteDC(memDC);
			::ReleaseDC(nullptr, screenDC);
			return saved;
		}

		void SetOrbitCamera(float a_yawRad, float a_pitchRad, float a_zoom)
		{
			RunOnGameThread([=] {
				if (auto* p = RE::PlayerCharacter::GetSingleton()) {
					p->SetAngle({ 0.0f, 0.0f, 0.0f });
				}
				if (auto* cam = RE::PlayerCamera::GetSingleton()) {
					cam->ForceThirdPerson();
					if (cam->currentState && cam->currentState->id == RE::CameraState::kThirdPerson) {
						auto* tps = static_cast<RE::ThirdPersonState*>(cam->currentState.get());
						tps->toggleAnimCam = true;
						tps->freeRotationEnabled = true;
						tps->freeRotation = { a_yawRad, a_pitchRad };
						tps->targetZoomOffset = a_zoom;
						tps->currentZoomOffset = a_zoom;
						tps->posOffsetExpected = { 0.0f, 0.0f, 0.0f };
						tps->posOffsetActual = { 0.0f, 0.0f, 0.0f };
					}
				}
			});
		}

		void ResetOrbitCamera()
		{
			RunOnGameThread([] {
				if (auto* cam = RE::PlayerCamera::GetSingleton()) {
					if (cam->currentState && cam->currentState->id == RE::CameraState::kThirdPerson) {
						auto* tps = static_cast<RE::ThirdPersonState*>(cam->currentState.get());
						tps->toggleAnimCam = false;
						tps->freeRotationEnabled = false;
						tps->freeRotation = { 0.0f, 0.0f };
					}
				}
			});
		}

		void CaptureCaseViews(const std::string& a_caseLabel)
		{
			if (g_cfg.screenshotsDir.empty()) return;
			bool is1P = false;
			RunOnGameThread([&is1P] {
				if (auto* cam = RE::PlayerCamera::GetSingleton()) {
					is1P = cam->IsInFirstPerson();
				}
			});
			if (is1P) return;
			HWND hwnd = FindSkyrimWindow();
			if (!hwnd) {
				SKSE::log::warn("CaptureCaseViews[{}]: Skyrim window not found", a_caseLabel);
				return;
			}
			// 0.0 = straight behind, +1.65 = right side / 3-4, -1.65 = left side / 3-4
			struct ViewSpec { const char* suffix; float yaw; float pitch; float zoom; };
			static constexpr ViewSpec kViews[] = {
				{ "back",   0.00f, 0.08f, 0.32f },
				{ "rside",  1.65f, 0.08f, 0.32f },
				{ "lside", -1.65f, 0.08f, 0.32f },
			};
			for (const auto& v : kViews) {
				SetOrbitCamera(v.yaw, v.pitch, v.zoom);
				std::this_thread::sleep_for(std::chrono::milliseconds(160));
				const std::string outPath = g_cfg.screenshotsDir + "/" + a_caseLabel + "_" + v.suffix + ".bmp";
				if (!SaveWindowBmp(hwnd, outPath)) {
					SKSE::log::warn("CaptureCaseViews[{}]: failed saving {}", a_caseLabel, outPath);
				}
			}
			ResetOrbitCamera();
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

		std::int32_t SheatheRightHandType(std::size_t a_mark)
		{
			std::lock_guard lock(g_eventMutex);
			std::int32_t completionRt = -1;
			for (auto i = a_mark; i < g_events.size(); ++i) {
				const auto& event = g_events[i];
				if (event.tag == "BeginWeaponSheathe") return event.rt;
				// Some replacement clips emit the completion event without the begin marker.
				if (event.tag == "WeaponSheathe" && completionRt < 0) completionRt = event.rt;
			}
			return completionRt;
		}

		struct GraphSnapshot
		{
			std::int32_t             rt{ -1 };
			std::int32_t             re{ -1 };
			std::int32_t             lt{ -1 };
			std::int32_t             le{ -1 };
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

		bool HasOneHandWarhammerType(const StateSnapshot& a_state, bool a_left)
		{
			const auto type3P = a_left ? a_state.graph3P.lt : a_state.graph3P.rt;
			const auto type1P = a_left ? a_state.graph1P.lt : a_state.graph1P.rt;
			// IED hip cross-draw can use the sword graph instead of the standalone mace graph.
			return type3P == type1P && (type3P == 4 || (type3P == 1 && a_state.modState.iedDrawAnimActive));
		}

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
			a_graph->GetGraphVariableInt("iLeftHandEquipped", gs.le);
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
				k << '|' << g->rt << ',' << g->re << ',' << g->lt << ',' << g->le << ',' << g->mode << ',' << g->iState;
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
					kIronWarhammer, kIronBattleaxe, kIronGreatsword, kIronDagger, kIronSword, kHuntingBow, kIronShield, kTorch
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
				const RE::FormID spells[] = { kFlamesSpell, kHealingSpell, kBoundBattleaxeSpell };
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
				const auto sheatheRt = SheatheRightHandType(markSheathe);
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

				const auto sheatheRt = SheatheRightHandType(mark);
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
				SetSettings(true, false, false, true, false);
				EquipItem(kIronWarhammer, kBothHandsSlot);
				SettleMs(250);
				DrawAndWait(true);

				ToggleGrip();
				const auto deadline = NowMs() + 2000;
				bool drawSettled = false;
				do {
					const auto s = CaptureState();
					drawSettled = s.weaponState == static_cast<int>(RE::WEAPON_STATE::kDrawn) && s.graph3P.mode == 1 &&
						!ClipsContainAny(s.graph3P.clips, { "_equip" }) &&
						(!s.isFirstPerson || !ClipsContainAny(s.graph1P.clips, { "_equip" }));
					if (drawSettled) break;
					SleepMs(15);
				} while (NowMs() < deadline);
				t.Check(drawSettled, "manual 1H back: initial draw did not settle");
				if (!drawSettled) return;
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
				const auto revertDeadline = NowMs() + 1800;
				auto stReverted = CaptureState();
				while (stReverted.graph3P.mode != 0 && NowMs() < revertDeadline) {
					SleepMs(30);
					stReverted = CaptureState();
				}
				t.Check(stReverted.leftForm != kFlamesSpell, "left-hand spell should be unequipped on revert to 2H");
				t.Check(stReverted.graph1P.lt != 9, "1P iLeftHandType should not be magic (9) after revert to 2H");
				t.Check(stReverted.graph3P.mode == 0, "3P mode should be 0 after revert");
				// Let the queued locomotion refresh enter its equip clip before CheckCanSwing waits it out.
				SettleMs(200);
				t.CheckCanSwing("1P reverted 2H swing", false);
				t.CheckCanBlock("1P reverted 2H block");
				SetCamera(false);
			} });

			suite.push_back({ "sheathed_torch_revert", [](TestContext& t) {
				using State = RE::WEAPON_STATE;
				const auto checkStowed = [&](const StateSnapshot& s, const std::string& phase) {
					t.Check(s.weaponState == static_cast<int>(State::kSheathed), phase + ": expected stowed weapon state");
					const auto checkGraph = [&](const GraphSnapshot& g, const char* pov) {
						t.Check(g.re == 0 && g.le == 0, phase + pov + ": expected stowed graph, re=" +
						        std::to_string(g.re) + " le=" + std::to_string(g.le));
					};
					checkGraph(s.graph3P, " 3P");
					checkGraph(s.graph1P, " 1P");
				};
				for (const bool duringSheathe : { false, true }) {
					ResetPlayerClean();
					SetSettings(false, true, false);
					EquipItemAndWait(kIronWarhammer, kBothHandsSlot);
					DrawAndWait(true);
					EquipItemAndWait(kTorch, kLeftHandSlot);
					const auto drawn = CaptureState();
					t.Check(drawn.modState.tracked == kIronWarhammer && drawn.leftForm == kTorch &&
					        drawn.weaponState == static_cast<int>(State::kDrawn), "expected drawn auto-grip with torch");
					if (duringSheathe) {
						DrawWeapon(false);
						const auto deadline = NowMs() + 2000;
						auto ws = GetWeaponState();
						while (ws != State::kWantToSheathe && ws != State::kSheathing && ws != State::kSheathed && NowMs() < deadline) {
							SleepMs(10);
							ws = GetWeaponState();
						}
						if (ws != State::kWantToSheathe && ws != State::kSheathing) {
							t.Check(false, "never observed a sheathe transition before torch removal; ws=" + std::to_string(static_cast<int>(ws)));
							continue;
						}
					} else {
						DrawAndWait(false);
						checkStowed(CaptureState(), "before torch removal");
					}
					UnequipItemAndWait(kTorch, kLeftHandSlot);
					const auto reverted = CaptureState();
					t.Check(reverted.modState.tracked == 0 && reverted.rightForm == kIronWarhammer &&
					        reverted.graph3P.mode == 0 && reverted.graph1P.mode == 0 &&
					        reverted.graph3P.rt == 6 && reverted.graph1P.rt == 6 && reverted.leftForm != kTorch,
					        "expected restored native 2H weapon after torch removal");
					checkStowed(reverted, duringSheathe ? "mid-sheathe revert completed" : "settled sheathed revert");
					if (duringSheathe) continue;
					UnequipItemAndWait(kIronWarhammer, kBothHandsSlot);
					const auto empty = CaptureState();
					t.Check(empty.rightForm == 0 && empty.leftForm == 0, "expected empty hands");
					checkStowed(empty, "empty hands");
					EquipSpellAndWait(kHealingSpell, kRightHandSlot);
					const auto healing = CaptureState();
					t.Check(healing.rightForm == kHealingSpell && healing.leftForm == 0, "expected Healing selected but not drawn");
					checkStowed(healing, "undrawn Healing");
				}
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

			suite.push_back({ "09_offhand_native_2h_return", [](TestContext& t) {
				auto button = [](bool left, float value, float held) {
					return RunOnGameThread([=] {
						auto* pc = RE::PlayerControls::GetSingleton();
						auto* events = RE::UserEvents::GetSingleton();
						auto* handler = pc->attackBlockHandler;
						auto* event = RE::ButtonEvent::Create(RE::INPUT_DEVICE::kMouse,
							left ? events->leftAttack : events->rightAttack, left ? 1 : 0, value, held);
						const bool accepted = handler->CanProcess(event);
						if (accepted) {
							handler->UpdateHeldStateActive(event);
							handler->ProcessButton(event, &pc->data);
						}
						delete event;
						return accepted;
					});
				};
				auto swing = [&](const std::string& label) {
					const auto mark = EventMark();
					const bool accepted = button(false, 1.0f, 0.0f);
					for (int i = 1; i <= 3; ++i) {
						SleepMs(35);
						button(false, 1.0f, i * 0.035f);
					}
					SleepMs(35);
					button(false, 0.0f, 0.14f);
					bool swung = false;
					bool stopped = false;
					const auto deadline = NowMs() + 3300;
					while (!stopped && NowMs() < deadline) {
						SleepMs(35);
						const auto events = GetEventsSnapshot();
						for (auto i = mark; i < events.size(); ++i) {
							if (events[i].tag == "weaponSwing" || events[i].tag == "HitFrame") swung = true;
							if (swung && events[i].tag == "attackStop") stopped = true;
						}
					}
					const auto attack = RunOnGameThread([] {
						return static_cast<int>(RE::PlayerCharacter::GetSingleton()->AsActorState()->GetAttackState());
					});
					SKSE::log::info("OFFHAND_RETURN {} accepted={} swung={} stopped={} attackState={}", label, accepted, swung, stopped, attack);
					return swung && stopped;
				};
				auto graph = [](const StateSnapshot& state) -> const GraphSnapshot& {
					return state.isFirstPerson ? state.graph1P : state.graph3P;
				};
				for (const auto scenario : { "spell-rapid", "spell-settled", "spell-casting", "spell-sheathe", "torch-standing", "torch-moving" }) {
					const std::string label(scenario);
					const bool torch = label.starts_with("torch");
					if (torch && (g_firstPersonMode || g_locomotionMode)) continue;
					const bool moving = label == "torch-moving";
					const bool sheathe = label == "spell-sheathe";
					const bool casting = label == "spell-casting";
					ResetPlayerClean();
					SetSettings(false, true, false);
					EquipItemAndWait(kIronWarhammer, kBothHandsSlot);
					DrawAndWait(true);
					if (label == "spell-rapid") {
						const bool control = swing("native-2h-control");
						t.Check(control, "native right attack failed before any offhand equip");
						if (!control) return;
					}
					if (torch) EquipItemAndWait(kTorch, kLeftHandSlot);
					else if (label == "spell-rapid") EquipSpell(kFlamesSpell, kLeftHandSlot);
					else EquipSpellAndWait(kFlamesSpell, kLeftHandSlot);
					const auto equipped = CaptureState();
					const bool switched = graph(equipped).mode == 1 && equipped.leftForm == (torch ? kTorch : kFlamesSpell);
					t.Check(switched, label + ": offhand did not engage 1H grip");
					if (!switched) continue;
					if (moving) {
						SetMoveVec(0.0f, 1.0f);
						SleepMs(220);
						t.Check(CaptureState().speed > 20.0f, label + ": player did not start moving");
					}
					if (casting) {
						button(true, 1.0f, 0.0f);
						for (int i = 1; i <= 12; ++i) {
							SleepMs(50);
							button(true, 1.0f, i * 0.05f);
						}
					}
					if (sheathe) DrawWeapon(false);
					const auto start = NowMs();
					if (torch) UnequipItem(kTorch, kLeftHandSlot);
					else UnequipSpell(kFlamesSpell, kLeftHandSlot);
					if (casting) button(true, 0.0f, 0.60f);
					auto state = CaptureState();
					while (graph(state).mode != 0 && NowMs() - start < 2300) {
						SleepMs(25);
						state = CaptureState();
					}
					const auto& current = graph(state);
					const bool reverted = current.mode == 0 && state.modState.tracked == 0;
					SKSE::log::info("OFFHAND_RETURN {} revert={} elapsed={}ms ws={} lt={} rt={} iState={} speed={}",
						label, reverted, NowMs() - start, state.weaponState, current.lt, current.rt, current.iState, state.speed);
					t.Check(reverted, label + ": offhand removal did not restore 2H");
					if (!reverted) {
						if (moving) SetMoveVec(0.0f, 0.0f);
						continue;
					}
					if (sheathe) {
						DrawAndWait(false);
						DrawAndWait(true);
					}
					const bool immediate = swing(label + "/first");
					const bool swung = immediate || (!moving && swing(label + "/retry"));
					t.Check(swung, label + ": native right attack did not swing after returning to 2H");
					if (moving) {
						const auto deadline = NowMs() + 1800;
						bool resumed = false;
						do {
							const auto after = CaptureState();
							const auto& clips = graph(after).clips;
							resumed = after.speed > 20.0f &&
							          ClipsContainAny(clips, { "2hm_walk", "2hm_run", "2hw_walk", "2hw_run" }) &&
							          !ClipsContainAny(clips, { "1hm_walk", "1hm_run" });
							if (resumed) break;
							SleepMs(35);
						} while (NowMs() < deadline);
						SetMoveVec(0.0f, 0.0f);
						t.Check(resumed, label + ": 2H locomotion did not resume after the attack");
					}
				}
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
				const auto bSheatheRt = SheatheRightHandType(markBoundSheathe);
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
					t.Check(HasOneHandWarhammerType(st, true),
						"Fist+2H(L): expected matching 1H Warhammer remap in 3P/1P, got 3P=" +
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
					t.Check(HasOneHandWarhammerType(stRedraw, true),
						"Fist+2H(L) redraw: expected matching 1H Warhammer remap in 3P/1P");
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
					t.Check(HasOneHandWarhammerType(st, true),
						"1H+2H(L): expected matching 1H Warhammer remap in 3P/1P, got 3P=" +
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
					t.Check(HasOneHandWarhammerType(st, true),
						"Spell+2H(L): expected matching 1H Warhammer remap in 3P/1P, got 3P=" +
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
				t.Check(HasOneHandWarhammerType(stDual, false),
					"Dual2H: expected matching right 1H Warhammer remap in 3P/1P");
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
				t.Check(HasOneHandWarhammerType(stRedraw, false) && stRedraw.graph3P.lt == 1 && stRedraw.graph3P.mode == 1,
					"Dual2H redraw: expected right 1H Warhammer remap, lt=1 and mode=1");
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
				// Earlier running probes can carry the player out of the clear attack area.
				if (g_locomotionMode && g_hasArenaOrigin) {
					RunOnGameThread([] {
						if (auto* player = RE::PlayerCharacter::GetSingleton()) {
							player->SetPosition(g_arenaOrigin, true);
						}
					});
				}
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
					t.Check(stRun.graph3P.mode == 1, pfx + ": expected 1H grip while both weapons are equipped");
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
				SettleMs(900);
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

				// Enabling IED from standalone hip releases GripSwitch's attachments.
				ToggleSheathOnHipLive(true);
				SettleMs(300);
				SetSettings(true, true, true, true, true);
				SettleMs(300);
				const auto stHandoff = CaptureState();
				t.Check(stHandoff.bones3P.weaponBack >= 1 &&
					(stHandoff.bones3P.weaponBackAxeMaceLeft >= 1 || stHandoff.bones3P.weaponBackLeft >= 1),
					"expected both equipped weapons returned to IED carriers on integration handoff");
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

			// -------------------------------------------------------------------------
			// 45-48: Comprehensive IED + GripSwitch position, node & draw-anim verification
			// -------------------------------------------------------------------------
			struct WeaponNodeEntry
			{
				std::string node;
				std::string parent;
				std::string mesh;
				float wx{ 0.f }, wy{ 0.f }, wz{ 0.f };
				float lx{ 0.f }, ly{ 0.f }, lz{ 0.f };
				float distPelvis{ 0.f };
				float distSpine{ 0.f };
			};
			struct IedSceneSnapshot
			{
				bool hipPresetActive{ false };
				std::string weaponBackParent;
				std::vector<WeaponNodeEntry> entries;
			};

			auto InspectIedScene = []() -> IedSceneSnapshot {
				IedSceneSnapshot snap;
				RunOnGameThread([&snap] {
					auto* player = RE::PlayerCharacter::GetSingleton();
					auto* root = player ? player->Get3D(false) : nullptr;
					if (!root) return;

					auto* pelvis = root->GetObjectByName("NPC Pelvis [Pelv]");
					auto* spine2 = root->GetObjectByName("NPC Spine2 [Spn2]");
					const RE::NiPoint3 pelvisPos = pelvis ? pelvis->world.translate : root->world.translate;
					const RE::NiPoint3 spinePos = spine2 ? spine2->world.translate : pelvisPos;
					const RE::NiMatrix3 pelvisRot = pelvis ? pelvis->world.rotate : root->world.rotate;

					if (auto* wb = root->GetObjectByName("WeaponBack")) {
						if (wb->parent && wb->parent->name.c_str()) {
							snap.weaponBackParent = wb->parent->name.c_str();
							snap.hipPresetActive = (snap.weaponBackParent.find("FSM") != std::string::npos);
						}
					}

					static constexpr const char* kNodes[] = {
						"WeaponBack", "OBJECT R WeaponBack",
						"WeaponBackAxeMace", "OBJECT R WeaponBackAxeMace",
						"WeaponBackLeft", "OBJECT R WeaponBackLeft",
						"WeaponBackAxeMaceLeft", "OBJECT R WeaponBackAxeMaceLeft",
						"WeaponSword", "OBJECT R WeaponSword",
						"WeaponSwordLeft", "OBJECT R WeaponSwordLeft",
						"WeaponAxe", "OBJECT R WeaponAxe",
						"WeaponAxeLeft", "OBJECT R WeaponAxeLeft",
						"WeaponMace", "OBJECT R WeaponMace",
						"WeaponMaceLeft", "OBJECT R WeaponMaceLeft",
						"Weapon", "SHIELD"
					};

					for (const char* nName : kNodes) {
						auto* obj = root->GetObjectByName(nName);
						auto* node = obj ? obj->AsNode() : nullptr;
						if (!node) continue;
						std::string pName = (node->parent && node->parent->name.c_str()) ? node->parent->name.c_str() : "";
						for (auto& ch : node->GetChildren()) {
							if (!ch || ch->GetAppCulled()) continue;
							const char* chName = ch->name.c_str();
							if (chName && std::strcmp(chName, "Scb") == 0) continue;
							WeaponNodeEntry e;
							e.node = nName;
							e.parent = pName;
							e.mesh = ch->name.c_str() ? ch->name.c_str() : "<unnamed>";
							e.wx = ch->world.translate.x;
							e.wy = ch->world.translate.y;
							e.wz = ch->world.translate.z;
							const RE::NiPoint3 dp = ch->world.translate - pelvisPos;
							// Project delta into pelvis-local axes (transpose of pelvisRot)
							e.lx = pelvisRot.entry[0][0] * dp.x + pelvisRot.entry[1][0] * dp.y + pelvisRot.entry[2][0] * dp.z;
							e.ly = pelvisRot.entry[0][1] * dp.x + pelvisRot.entry[1][1] * dp.y + pelvisRot.entry[2][1] * dp.z;
							e.lz = pelvisRot.entry[0][2] * dp.x + pelvisRot.entry[1][2] * dp.y + pelvisRot.entry[2][2] * dp.z;
							e.distPelvis = dp.Length();
							e.distSpine = (ch->world.translate - spinePos).Length();
							snap.entries.push_back(std::move(e));
						}
					}
				});
				return snap;
			};

			auto FormatScene = [](const IedSceneSnapshot& snap) -> std::string {
				std::ostringstream os;
				os << "[preset=" << (snap.hipPresetActive ? "HIPS" : "BACK")
				   << " wbParent=" << snap.weaponBackParent << " count=" << snap.entries.size() << "]";
				for (const auto& e : snap.entries) {
					os << " {" << e.node << "<-" << e.parent << " mesh=\"" << e.mesh
					   << "\" pelv=(" << std::fixed << std::setprecision(1)
					   << e.lx << "," << e.ly << "," << e.lz
					   << ") dP=" << e.distPelvis << " dS=" << e.distSpine << "}";
				}
				return os.str();
			};

			auto CountAt = [](const IedSceneSnapshot& snap, std::initializer_list<const char*> names) -> int {
				int n = 0;
				for (const auto& e : snap.entries) {
					for (const char* name : names) {
						if (e.node == name) { ++n; break; }
					}
				}
				return n;
			};

			auto MaxDistAt = [](const IedSceneSnapshot& snap, std::initializer_list<const char*> names, bool spine) -> float {
				float m = 0.f;
				for (const auto& e : snap.entries) {
					for (const char* name : names) {
						if (e.node == name) {
							m = std::max(m, spine ? e.distSpine : e.distPelvis);
							break;
						}
					}
				}
				return m;
			};
			auto CheckNoSheathOverlap = [&](TestContext& t, const std::string& label, const IedSceneSnapshot& snap) {
				const auto dump = FormatScene(snap);
				std::vector<const WeaponNodeEntry*> sheathed;
				for (const auto& e : snap.entries) {
					if (e.node == "Weapon" || e.node == "SHIELD") continue;
					sheathed.push_back(&e);
				}
				for (std::size_t i = 0; i < sheathed.size(); ++i) {
					for (std::size_t j = i + 1; j < sheathed.size(); ++j) {
						const auto* a = sheathed[i];
						const auto* b = sheathed[j];
						const float dx = a->wx - b->wx;
						const float dy = a->wy - b->wy;
						const float dz = a->wz - b->wz;
						const float sep = std::sqrt(dx * dx + dy * dy + dz * dz);
						t.Check(a->node != b->node,
							label + ": visual merge - two weapons on same node " + a->node +
							" (" + a->mesh + " & " + b->mesh + "); " + dump);
						t.Check(sep >= 4.5f,
							label + ": visual overlap - weapons only " + std::to_string(sep) +
							"u apart (" + a->node + " & " + b->node + "); " + dump);
					}
				}
			};

			auto RefreshIedFavorites = [&]() {
				EquipItemAndWait(kIronDagger, kRightHandSlot);
				ResetPlayerClean();
				SetSettings(true, true, false, true, true);
				SleepMs(700);
			};

			auto ClearAllTestFavs = [&]() {
				for (RE::FormID id : { kIronGreatsword, kIronWarhammer, kIronBattleaxe, kIronSword, kIronDagger, kIronShield }) {
					SetItemFavorite(id, false);
				}
			};

			auto EnsureExtraTestItems = []() {
				RunOnGameThread([] {
					auto* player = RE::PlayerCharacter::GetSingleton();
					if (!player) return;
					for (RE::FormID id : { kIronGreatsword, kIronWarhammer, kIronBattleaxe, kIronSword, kIronShield }) {
						if (auto* obj = RE::TESForm::LookupByID<RE::TESBoundObject>(id)) {
							const auto counts = player->GetInventoryCounts([obj](RE::TESBoundObject& a_o) { return &a_o == obj; });
							const int have = counts.contains(obj) ? counts.at(obj) : 0;
							if (have == 0) {
								player->AddObjectToContainer(obj, nullptr, 1, nullptr);
							} else if (have > 1) {
								player->RemoveItem(obj, have - 1, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
							}
						}
					}
				});
				SleepMs(150);
			};

			auto VerifyCleanDrawAndSheathe = [&](TestContext& t, const std::string& label,
			                                     bool expectRightHand, bool expectLeftHand, bool expect1HGrip) {
				const auto mark = EventMark();
				const auto t0 = NowMs();
				RunOnGameThread([] {
					if (auto* p = RE::PlayerCharacter::GetSingleton()) {
						p->DrawWeaponMagicHands(true);
					}
				});

				bool sawEquipClip = false;
				std::int64_t firstEquipClipMs = -1;
				std::int64_t drawnMs = -1;
				std::vector<std::string> equipClips;
				std::vector<std::string> sampleTimeline;

				for (int step = 0; step < 85; ++step) { // up to ~3.4s at 40ms
					SleepMs(40);
					auto st = CaptureState();
					const auto dt = NowMs() - t0;
					for (const auto& c : st.graph3P.clips) {
						std::string low = c;
						std::transform(low.begin(), low.end(), low.begin(),
							[](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
						if (low.find("equip") != std::string::npos) {
							if (!sawEquipClip) {
								sawEquipClip = true;
								firstEquipClipMs = dt;
							}
							if (std::find(equipClips.begin(), equipClips.end(), c) == equipClips.end()) {
								equipClips.push_back(c);
							}
						}
					}
					if (step < 25 || (step % 5 == 0)) {
						std::string cs;
						for (std::size_t i = 0; i < std::min<std::size_t>(st.graph3P.clips.size(), 3); ++i) {
							if (i) cs += ",";
							cs += st.graph3P.clips[i];
						}
						sampleTimeline.push_back("t=" + std::to_string(dt) + " ws=" + std::to_string(st.weaponState) +
							" m=" + std::to_string(st.graph3P.mode) + " rt=" + std::to_string(st.graph3P.rt) +
							" hR=" + std::to_string(st.bones3P.weaponHand) + " hL=" + std::to_string(st.bones3P.shield) +
							" [" + cs + "]");
					}
					if (st.weaponState == 3) { // kDrawn
						drawnMs = dt;
						break;
					}
				}

				// H2H_Equip (left-hand-only 2H) sets ws=3 early (~50ms) while still playing; wait for equip clip to finish before sheathing
				if (drawnMs >= 0 && drawnMs < 400) {
					for (int w = 0; w < 25; ++w) {
						SleepMs(50);
						auto stW = CaptureState();
						if (!ClipsContainAny(stW.graph3P.clips, { "equip" })) break;
					}
				}
				SettleMs(250);
				auto stDrawn = CaptureState();
				int beginDrawCount = 0;
				int weaponDrawCount = 0;
				int equipOutCount = 0;
				{
					std::lock_guard lock(g_eventMutex);
					for (std::size_t i = mark; i < g_events.size(); ++i) {
						if (g_events[i].tag == "BeginWeaponDraw") ++beginDrawCount;
						else if (g_events[i].tag == "WeaponDraw") ++weaponDrawCount;
						else if (g_events[i].tag == "WeapEquip_Out") ++equipOutCount;
					}
				}

				std::string eqList;
				for (std::size_t i = 0; i < equipClips.size(); ++i) {
					if (i) eqList += ",";
					eqList += equipClips[i];
				}
				std::string traceSummary;
				for (std::size_t i = 0; i < std::min<std::size_t>(sampleTimeline.size(), 8); ++i) {
					if (i) traceSummary += " | ";
					traceSummary += sampleTimeline[i];
				}
				SKSE::log::info("DRAW_TRACE [{}]: drawnMs={} firstEquipMs={} begin={} wdraw={} eqOut={} equipClips=[{}] mode={} rt={} lt={} hR={} hL={} | {}",
					label, drawnMs, firstEquipClipMs, beginDrawCount, weaponDrawCount, equipOutCount,
					eqList, stDrawn.graph3P.mode, stDrawn.graph3P.rt, stDrawn.graph3P.lt,
					stDrawn.bones3P.weaponHand, stDrawn.bones3P.shield, traceSummary);

				t.Check(drawnMs >= 0, label + ": draw failed to reach kDrawn (" + traceSummary + ")");
				t.Check(sawEquipClip, label + ": NO equip animation clip played during draw (standing frozen bug) (" + traceSummary + ")");
				t.Check(firstEquipClipMs >= 0 && firstEquipClipMs <= 600,
					label + ": draw stalled before equip clip started (firstEquipMs=" + std::to_string(firstEquipClipMs) + ") (" + traceSummary + ")");
				t.Check(drawnMs >= 0 && drawnMs <= 2400,
					label + ": draw took too long (drawnMs=" + std::to_string(drawnMs) + ") (" + traceSummary + ")");
				const int maxBeginDraws = (expectRightHand && expectLeftHand) ? 2 : 1;
				t.Check(beginDrawCount >= 1 && beginDrawCount <= maxBeginDraws,
					label + ": expected 1.." + std::to_string(maxBeginDraws) + " BeginWeaponDraw, got " + std::to_string(beginDrawCount));
				if (expectRightHand) {
					t.Check(stDrawn.bones3P.weaponHand >= 1,
						label + ": right weapon missing from WEAPON hand bone after draw");
				}
				if (expectLeftHand) {
					t.Check(stDrawn.bones3P.shield >= 1,
						label + ": left weapon missing from SHIELD hand bone after draw");
				}
				if (expect1HGrip) {
					t.Check(stDrawn.graph3P.mode == 1,
						label + ": expected iGripSwitchMode==1 after draw, got " + std::to_string(stDrawn.graph3P.mode));
				} else {
					t.Check(stDrawn.graph3P.mode == 0,
						label + ": expected iGripSwitchMode==0 (2H grip) after draw, got " + std::to_string(stDrawn.graph3P.mode));
				}
				if (expectRightHand) {
					t.CheckCanSwing(label + " swing", expect1HGrip);
				}

				// Now sheathe and verify clean return
				DrawAndWait(false);
				SettleMs(400);
				auto stSheathed = CaptureState();
				t.Check(stSheathed.weaponState == 0, label + ": failed to return to kSheathed");
				t.Check(stSheathed.bones3P.weaponHand == 0 && stSheathed.bones3P.shield == 0,
					label + ": hand bones not empty after sheathe");
			};

			auto NormalizeSingleCopies = []() {
				RunOnGameThread([] {
					auto* player = RE::PlayerCharacter::GetSingleton();
					if (!player) return;
					for (RE::FormID id : { kIronGreatsword, kIronWarhammer, kIronBattleaxe }) {
						if (auto* obj = RE::TESForm::LookupByID<RE::TESBoundObject>(id)) {
							auto counts = player->GetInventoryCounts([obj](RE::TESBoundObject& it) { return &it == obj; });
							const int have = counts.contains(obj) ? counts[obj] : 0;
							if (have == 0) {
								player->AddObjectToContainer(obj, nullptr, 1, nullptr);
							} else if (have > 1) {
								player->RemoveItem(obj, have - 1, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
							}
						}
					}
				});
				SleepMs(150);
			};

			// 45. IED favorited/displayed 2H permutations (unequipped) + screenshots
			suite.push_back({ "45_ied_display_favorited_2h", [=](TestContext& t) {
				if (!GetModuleHandleA("ImmersiveEquipmentDisplays.dll")) {
					SKSE::log::info("45_ied_display_favorited_2h: skipped (IED not loaded)");
					return;
				}
				EnsureExtraTestItems();
				ClearAllTestFavs();

				struct FavCase {
					const char* label;
					std::vector<RE::FormID> favs;
					int expectCount;
				};
				const std::vector<FavCase> cases = {
					{ "45a_fav_gs_only",     { kIronGreatsword },                1 },
					{ "45b_fav_ba_only",     { kIronBattleaxe },                 1 },
					{ "45c_fav_wh_only",     { kIronWarhammer },                 1 },
					{ "45d_fav_gs_wh",       { kIronGreatsword, kIronWarhammer }, 2 },
					{ "45e_fav_gs_ba",       { kIronGreatsword, kIronBattleaxe }, 2 },
					{ "45f_fav_gs_1hsword",  { kIronGreatsword, kIronSword },    2 },
					{ "45g_fav_ba_1hsword",  { kIronBattleaxe, kIronSword },     2 },
				};

				for (const auto& c : cases) {
					ClearAllTestFavs();
					for (RE::FormID id : c.favs) {
						SetItemFavorite(id, true);
					}
					RefreshIedFavorites();
					auto s = InspectIedScene();
					const auto dump = FormatScene(s);
					SKSE::log::info("NODE_DUMP [{}]: {}", c.label, dump);
					CaptureCaseViews(c.label);
					CheckNoSheathOverlap(t, c.label, s);

					if (s.hipPresetActive) {
						t.Check(CountAt(s, { "OBJECT R WeaponSword", "WeaponSword", "OBJECT R WeaponAxe", "WeaponAxe",
						                     "OBJECT R WeaponMace", "WeaponMace" }) == 0,
							std::string(c.label) + " (Hips): unexpected 2H weapon on 1H hip node; " + dump);
						t.Check(MaxDistAt(s, { "OBJECT R WeaponBack", "OBJECT R WeaponBackLeft", "OBJECT R WeaponBackAxeMaceLeft" }, false) <= 36.f,
							std::string(c.label) + " (Hips): weapon too far from pelvis; " + dump);
					} else {
						t.Check(MaxDistAt(s, { "OBJECT R WeaponBack", "OBJECT R WeaponBackLeft", "OBJECT R WeaponBackAxeMaceLeft" }, true) <= 40.f,
							std::string(c.label) + " (Back): weapon floating >40u from spine; " + dump);
					}
					if (std::string(c.label) == "45d_fav_gs_wh") {
						t.Check(CountAt(s, { "OBJECT R WeaponBack" }) == 1 &&
						        CountAt(s, { "OBJECT R WeaponBackAxeMaceLeft", "OBJECT R WeaponBackLeft" }) == 1,
							std::string("45d_fav_gs_wh (") + (s.hipPresetActive ? "Hips" : "Back") + "): expected GS on WeaponBack + WH on opposite left node; " + dump);
					} else if (std::string(c.label) == "45e_fav_gs_ba") {
						t.Check(CountAt(s, { "OBJECT R WeaponBack" }) == 1 &&
						        CountAt(s, { "OBJECT R WeaponBackAxeMaceLeft", "OBJECT R WeaponBackLeft" }) == 1,
							std::string("45e_fav_gs_ba (") + (s.hipPresetActive ? "Hips" : "Back") + "): expected GS on WeaponBack + BA on opposite left node; " + dump);
					}
				}
				ClearAllTestFavs();
			} });

			// 46. Single right-hand 2H equipped (2H grip & 1H grip, alone, with fav 2H, + shield/1H/spell) + screenshots
			suite.push_back({ "46_ied_equipped_right_2h_with_fav", [=](TestContext& t) {
				if (!GetModuleHandleA("ImmersiveEquipmentDisplays.dll")) {
					SKSE::log::info("46_ied_equipped_right_2h_with_fav: skipped (IED not loaded)");
					return;
				}
				EnsureExtraTestItems();
				ClearAllTestFavs();

				struct CaseSpec {
					const char* name;
					RE::FormID equipId;
					RE::FormID favId;      // 0 = none
					bool favEquippedToo;   // realistic player state: both favorited
					bool runDrawCheck;
					const char* hipNode;
					const char* favHipNodes[2];
				};
				const CaseSpec cases[] = {
					{ "46a_R_gs_only",      kIronGreatsword, 0,               true,  false, "WeaponSword", { "", "" } },
					{ "46b_R_ba_only",      kIronBattleaxe,  0,               true,  false, "WeaponAxe",   { "", "" } },
					{ "46c_R_wh_only",      kIronWarhammer,  0,               true,  false, "WeaponMace",  { "", "" } },
					{ "46d_R_gs_fav_wh",    kIronGreatsword, kIronWarhammer,  true,  true,  "WeaponSword", { "OBJECT R WeaponMace", "OBJECT R WeaponMaceLeft" } },
					{ "46e_R_gs_fav_ba",    kIronGreatsword, kIronBattleaxe,  true,  true,  "WeaponSword", { "OBJECT R WeaponAxe", "OBJECT R WeaponAxeLeft" } },
					{ "46f_R_wh_fav_gs",    kIronWarhammer,  kIronGreatsword, true,  true,  "WeaponMace",  { "OBJECT R WeaponSword", "OBJECT R WeaponSwordLeft" } },
					{ "46g_R_ba_fav_gs",    kIronBattleaxe,  kIronGreatsword, true,  true,  "WeaponAxe",   { "OBJECT R WeaponSword", "OBJECT R WeaponSwordLeft" } },
				};

				for (const auto& c : cases) {
					ClearAllTestFavs();
					ResetPlayerClean();
					SetSettings(true, true, false, true, true);
					if (c.favEquippedToo) SetItemFavorite(c.equipId, true);
					if (c.favId) SetItemFavorite(c.favId, true);
					EquipItemAndWait(c.equipId, kBothHandsSlot);
					SleepMs(650);

					auto s2h = InspectIedScene();
					const auto dump2h = FormatScene(s2h);
					SKSE::log::info("NODE_DUMP [{}_2hgrip]: {}", c.name, dump2h);
					CaptureCaseViews(std::string(c.name) + "_2hgrip");
					CheckNoSheathOverlap(t, std::string(c.name) + "_2hgrip", s2h);

					t.Check(CountAt(s2h, { "WeaponBack" }) == 1,
						std::string(c.name) + (s2h.hipPresetActive ? " (Hips 2H)" : " (Back 2H)") + ": expected equipped weapon on WeaponBack; " + dump2h);
					if (s2h.hipPresetActive) {
						t.Check(MaxDistAt(s2h, { "WeaponBack", "OBJECT R WeaponBack", "OBJECT R WeaponBackLeft", "OBJECT R WeaponBackAxeMaceLeft" }, false) <= 36.f,
							std::string(c.name) + " (Hips 2H): weapon too far from pelvis; " + dump2h);
					}
					if (c.favId) {
						t.Check(CountAt(s2h, { "OBJECT R WeaponBackLeft", "OBJECT R WeaponBackAxeMaceLeft" }) == 1,
							std::string(c.name) + (s2h.hipPresetActive ? " (Hips 2H)" : " (Back 2H)") + ": expected favorited weapon shifted to opposite side; " + dump2h);
					}

					if (c.runDrawCheck) {
						VerifyCleanDrawAndSheathe(t, std::string(c.name) + "_2H", true, false, false);
					}

					// Switch to 1H grip (draw -> toggle -> sheathe)
					DrawAndWait(true);
					ToggleGrip();
					SettleMs(400);
					if (c.runDrawCheck && std::string(c.name) == "46d_R_gs_fav_wh") {
						CaptureCaseViews(std::string(c.name) + "_1h_drawn");
					}
					DrawAndWait(false);
					SettleMs(550);

					auto s1h = InspectIedScene();
					const auto dump1h = FormatScene(s1h);
					SKSE::log::info("NODE_DUMP [{}_1hgrip]: {}", c.name, dump1h);
					CaptureCaseViews(std::string(c.name) + "_1hgrip");
					CheckNoSheathOverlap(t, std::string(c.name) + "_1hgrip", s1h);
					t.Check(CountAt(s1h, { "WeaponBack" }) == 1,
						std::string(c.name) + (s1h.hipPresetActive ? " (Hips 1H)" : " (Back 1H)") + ": expected equipped 1H-grip weapon on WeaponBack; " + dump1h);
					if (s1h.hipPresetActive) {
						t.Check(MaxDistAt(s1h, { "WeaponBack", "OBJECT R WeaponBack", "OBJECT R WeaponBackLeft", "OBJECT R WeaponBackAxeMaceLeft" }, false) <= 36.f,
							std::string(c.name) + " (Hips 1H): weapon too far from pelvis; " + dump1h);
					}
					if (c.favId) {
						t.Check(CountAt(s1h, { "OBJECT R WeaponBackLeft", "OBJECT R WeaponBackAxeMaceLeft" }) == 1,
							std::string(c.name) + (s1h.hipPresetActive ? " (Hips 1H)" : " (Back 1H)") + ": expected favorited weapon shifted to opposite side; " + dump1h);
					}
					if (c.runDrawCheck) {
						VerifyCleanDrawAndSheathe(t, std::string(c.name) + "_1H", true, false, true);
					}
				}

				// Mixed off-hand combinations with 1H-gripped 2H Greatsword + favorited Warhammer
				struct MixedCase {
					const char* label;
					RE::FormID offhandId;
					bool isArmor;
					bool isSpell;
				};
				const MixedCase mixed[] = {
					{ "46h_Rgs1h_Lshield_fav_wh",  kIronShield,  true,  false },
					{ "46i_Rgs1h_L1hsword_fav_wh", kIronSword,   false, false },
					{ "46j_Rgs1h_Lspell_fav_wh",   kFlamesSpell, false, true  },
				};
				for (const auto& m : mixed) {
					ClearAllTestFavs();
					ResetPlayerClean();
					SetSettings(true, true, false, true, true);
					SetItemFavorite(kIronGreatsword, true);
					SetItemFavorite(kIronWarhammer, true);
					EquipItemAndWait(kIronGreatsword, kBothHandsSlot);
					DrawAndWait(true);
					ToggleGrip();
					SettleMs(300);
					if (m.isSpell) {
						EquipSpellAndWait(m.offhandId, kLeftHandSlot);
					} else {
						EquipItemAndWait(m.offhandId, kLeftHandSlot);
					}
					DrawAndWait(false);
					SleepMs(600);
					auto sm = InspectIedScene();
					const auto dumpM = FormatScene(sm);
					SKSE::log::info("NODE_DUMP [{}]: {}", m.label, dumpM);
					CaptureCaseViews(m.label);
					CheckNoSheathOverlap(t, m.label, sm);
				}

				ClearAllTestFavs();
			} });

			// 47. Single left-hand 2H equipped (alone, with fav 2H, + R=1H sword) + screenshots
			suite.push_back({ "47_ied_equipped_left_2h_with_fav", [=](TestContext& t) {
				if (!GetModuleHandleA("ImmersiveEquipmentDisplays.dll")) {
					SKSE::log::info("47_ied_equipped_left_2h_with_fav: skipped (IED not loaded)");
					return;
				}
				EnsureExtraTestItems();
				ClearAllTestFavs();

				struct LeftCase {
					const char* name;
					RE::FormID rightId;    // 0 = empty right hand
					RE::FormID leftId;
					RE::FormID favId;      // 0 = none
					bool runDrawCheck;
					const char* hipLeftNode;
					const char* backLeftNode;
				};
				const LeftCase cases[] = {
					{ "47a_L_gs_only",          0,          kIronGreatsword, 0,               false, "WeaponSwordLeft", "WeaponBackLeft" },
					{ "47b_L_ba_only",          0,          kIronBattleaxe,  0,               false, "WeaponAxeLeft",   "WeaponBackAxeMaceLeft" },
					{ "47c_L_wh_only",          0,          kIronWarhammer,  0,               false, "WeaponMaceLeft",  "WeaponBackAxeMaceLeft" },
					{ "47d_L_gs_fav_wh",        0,          kIronGreatsword, kIronWarhammer,  true,  "WeaponSwordLeft", "WeaponBackLeft" },
					{ "47e_L_gs_fav_ba",        0,          kIronGreatsword, kIronBattleaxe,  true,  "WeaponSwordLeft", "WeaponBackLeft" },
					{ "47f_L_wh_fav_gs",        0,          kIronWarhammer,  kIronGreatsword, true,  "WeaponMaceLeft",  "WeaponBackAxeMaceLeft" },
					{ "47g_L_ba_fav_gs",        0,          kIronBattleaxe,  kIronGreatsword, true,  "WeaponAxeLeft",   "WeaponBackAxeMaceLeft" },
					{ "47h_R1hsword_L_gs_fav",  kIronSword, kIronGreatsword, kIronWarhammer,  false, "WeaponSwordLeft", "WeaponBackLeft" },
					{ "47i_R1hsword_L_ba_fav",  kIronSword, kIronBattleaxe,  kIronGreatsword, false, "WeaponAxeLeft",   "WeaponBackAxeMaceLeft" },
				};

				for (const auto& c : cases) {
					ClearAllTestFavs();
					ResetPlayerClean();
					SetSettings(true, true, false, true, true);
					SetItemFavorite(c.leftId, true);
					if (c.favId) SetItemFavorite(c.favId, true);
					if (c.rightId) {
						EquipItemAndWait(c.rightId, kRightHandSlot);
						SettleMs(200);
					}
					EquipItemAndWait(c.leftId, kLeftHandSlot);
					SleepMs(650);

					auto s = InspectIedScene();
					const auto dump = FormatScene(s);
					SKSE::log::info("NODE_DUMP [{}]: {}", c.name, dump);
					CaptureCaseViews(c.name);
					CheckNoSheathOverlap(t, c.name, s);

					t.Check(CountAt(s, { c.backLeftNode }) == 1,
						std::string(c.name) + (s.hipPresetActive ? " (Hips)" : " (Back)") + ": expected left 2H on " + c.backLeftNode + "; " + dump);
					if (s.hipPresetActive) {
						t.Check(MaxDistAt(s, { "WeaponBackLeft", "WeaponBackAxeMaceLeft", "OBJECT R WeaponBack" }, false) <= 36.f,
							std::string(c.name) + " (Hips): weapon too far from pelvis; " + dump);
					}
					if (c.favId) {
						t.Check(CountAt(s, { "OBJECT R WeaponBack" }) == 1,
							std::string(c.name) + (s.hipPresetActive ? " (Hips)" : " (Back)") + ": expected favorited 2H on opposite side OBJECT R WeaponBack; " + dump);
					}

					if (c.runDrawCheck) {
						VerifyCleanDrawAndSheathe(t, c.name, c.rightId != 0, true, false);
					}
				}
				ClearAllTestFavs();
			} });

			// 48. Dual-wielded 2H (all R+L pairs + 3rd fav 2H) sheathed & drawn + screenshots
			suite.push_back({ "48_ied_dual_2h_equipped", [=](TestContext& t) {
				if (!GetModuleHandleA("ImmersiveEquipmentDisplays.dll")) {
					SKSE::log::info("48_ied_dual_2h_equipped: skipped (IED not loaded)");
					return;
				}
				EnsureExtraTestItems();
				ClearAllTestFavs();

				struct DualCase {
					const char* label;
					RE::FormID rightId;
					RE::FormID leftId;
					RE::FormID extraFavId;
					const char* hipR;
					const char* hipL;
					const char* backL;
					bool runDrawCheck;
					bool shotDrawn;
				};
				const DualCase pairs[] = {
					{ "48a_dual_Rgs_Lwh",         kIronGreatsword, kIronWarhammer,  0,              "WeaponSword", "WeaponMaceLeft",  "WeaponBackAxeMaceLeft", true,  true  },
					{ "48b_dual_Rgs_Lba",         kIronGreatsword, kIronBattleaxe,  0,              "WeaponSword", "WeaponAxeLeft",   "WeaponBackAxeMaceLeft", true,  false },
					{ "48c_dual_Rwh_Lgs",         kIronWarhammer,  kIronGreatsword, 0,              "WeaponMace",  "WeaponSwordLeft", "WeaponBackLeft",        true,  true  },
					{ "48d_dual_Rba_Lgs",         kIronBattleaxe,  kIronGreatsword, 0,              "WeaponAxe",   "WeaponSwordLeft", "WeaponBackLeft",        true,  false },
					{ "48e_dual_Rba_Lwh",         kIronBattleaxe,  kIronWarhammer,  0,              "WeaponAxe",   "WeaponMaceLeft",  "WeaponBackAxeMaceLeft", false, false },
					{ "48f_dual_Rwh_Lba",         kIronWarhammer,  kIronBattleaxe,  0,              "WeaponMace",  "WeaponAxeLeft",   "WeaponBackAxeMaceLeft", false, false },
					{ "48g_dual_Rgs_Lwh_fav_ba",  kIronGreatsword, kIronWarhammer,  kIronBattleaxe, "WeaponSword", "WeaponMaceLeft",  "WeaponBackAxeMaceLeft", false, false },
				};

				for (const auto& p : pairs) {
					ClearAllTestFavs();
					ResetPlayerClean();
					SetSettings(true, true, false, true, true);
					SetItemFavorite(p.rightId, true);
					SetItemFavorite(p.leftId, true);
					if (p.extraFavId) SetItemFavorite(p.extraFavId, true);
					EquipItemAndWait(p.rightId, kBothHandsSlot);
					SettleMs(200);
					EquipItemAndWait(p.leftId, kLeftHandSlot);
					SleepMs(650);

					auto s = InspectIedScene();
					const auto dump = FormatScene(s);
					SKSE::log::info("NODE_DUMP [{}]: {}", p.label, dump);
					CaptureCaseViews(p.label);
					CheckNoSheathOverlap(t, p.label, s);

					t.Check(CountAt(s, { "WeaponBack" }) == 1 && CountAt(s, { p.backL }) == 1,
						std::string(p.label) + (s.hipPresetActive ? " (Hips)" : " (Back)") + ": expected WeaponBack + " + p.backL + "; " + dump);
					if (s.hipPresetActive) {
						t.Check(MaxDistAt(s, { "WeaponBack", "WeaponBackLeft", "WeaponBackAxeMaceLeft" }, false) <= 36.f,
							std::string(p.label) + " (Hips): weapon too far from pelvis; " + dump);
					}

					if (p.shotDrawn) {
						DrawAndWait(true);
						SettleMs(400);
						CaptureCaseViews(std::string(p.label) + "_drawn");
						DrawAndWait(false);
						SettleMs(400);
					}
					if (p.runDrawCheck) {
						VerifyCleanDrawAndSheathe(t, p.label, true, true, true);
					}
				}
				ClearAllTestFavs();
			} });

			// 49. Outfit sheath position & draw animation across Naked, Clothed, Light Armor, Heavy Armor
			suite.push_back({ "49_ied_outfit_sheath_positions", [=](TestContext& t) {
				if (!GetModuleHandleA("ImmersiveEquipmentDisplays.dll")) {
					SKSE::log::info("49_ied_outfit_sheath_positions: skipped (IED not loaded)");
					return;
				}
				EnsureExtraTestItems();
				ClearAllTestFavs();

				auto FindBodyArmor = [](RE::FormID a_preferred, const char* a_kwName) -> RE::TESObjectARMO* {
					if (auto* ar = RE::TESForm::LookupByID<RE::TESObjectARMO>(a_preferred)) {
						if (ar->HasPartOf(RE::BIPED_MODEL::BipedObjectSlot::kBody) && ar->HasKeywordString(a_kwName)) {
							return ar;
						}
					}
					if (auto* dh = RE::TESDataHandler::GetSingleton()) {
						for (auto* ar : dh->GetFormArray<RE::TESObjectARMO>()) {
							if (!ar || !ar->GetPlayable() || ar->IsDynamicForm()) continue;
							if ((ar->GetFormID() >> 24) != 0) continue; // Skyrim.esm only
							if (ar->HasPartOf(RE::BIPED_MODEL::BipedObjectSlot::kBody) && ar->HasKeywordString(a_kwName)) {
								return ar;
							}
						}
					}
					return nullptr;
				};

				// Remember original body armor to restore afterward
				RE::TESObjectARMO* origBodyArmor = nullptr;
				RE::TESObjectARMO* armorClothing = nullptr;
				RE::TESObjectARMO* armorLight = nullptr;
				RE::TESObjectARMO* armorHeavy = nullptr;
				RunOnGameThread([&] {
					auto* player = RE::PlayerCharacter::GetSingleton();
					if (player) {
						origBodyArmor = player->GetWornArmor(RE::BIPED_MODEL::BipedObjectSlot::kBody);
					}
					armorClothing = FindBodyArmor(0x000CEE76, "ArmorClothing"); // Fine Clothes
					armorLight    = FindBodyArmor(0x00013911, "ArmorLight");    // Leather Armor
					armorHeavy    = FindBodyArmor(0x00012E49, "ArmorHeavy");    // Iron Armor
				});
				SKSE::log::info("49_outfits: clothing={:08X} ({}), light={:08X} ({}), heavy={:08X} ({})",
					armorClothing ? armorClothing->GetFormID() : 0, armorClothing ? armorClothing->GetName() : "none",
					armorLight ? armorLight->GetFormID() : 0, armorLight ? armorLight->GetName() : "none",
					armorHeavy ? armorHeavy->GetFormID() : 0, armorHeavy ? armorHeavy->GetName() : "none");

				auto SetBodyArmor = [](RE::TESObjectARMO* a_target) {
					RunOnGameThread([a_target] {
						auto* player = RE::PlayerCharacter::GetSingleton();
						auto* mgr = RE::ActorEquipManager::GetSingleton();
						if (!player || !mgr) return;
						if (auto* cur = player->GetWornArmor(RE::BIPED_MODEL::BipedObjectSlot::kBody)) {
							if (cur != a_target) {
								mgr->UnequipObject(player, cur, nullptr, 1, nullptr, false, false, false, false, nullptr);
							}
						}
						if (a_target) {
							const auto counts = player->GetInventoryCounts([a_target](RE::TESBoundObject& a_o) { return &a_o == a_target; });
							if (!counts.contains(a_target) || counts.at(a_target) == 0) {
								player->AddObjectToContainer(a_target, nullptr, 1, nullptr);
							}
							mgr->EquipObject(player, a_target, nullptr, 1, nullptr, false, false, false, false);
						}
					});
					SleepMs(500);
				};

				struct OutfitSpec {
					const char* tag;
					RE::TESObjectARMO* armor;
					bool isNaked;
				};
				const OutfitSpec outfits[] = {
					{ "naked",   nullptr,       true  },
					{ "clothed", armorClothing, false },
					{ "light",   armorLight,    false },
					{ "heavy",   armorHeavy,    false },
				};

				for (const auto& o : outfits) {
					if (!o.isNaked && !o.armor) {
						t.Check(false, std::string("49_") + o.tag + ": failed to find vanilla Skyrim.esm armor");
						continue;
					}
					SetBodyArmor(o.armor);

					// 1) Unequipped (favorited GS + WH)
					ClearAllTestFavs();
					SetItemFavorite(kIronGreatsword, true);
					SetItemFavorite(kIronWarhammer, true);
					RefreshIedFavorites();
					{
						const std::string lbl = std::string("49_") + o.tag + "_unequipped_gs_wh";
						auto s = InspectIedScene();
						SKSE::log::info("NODE_DUMP [{}]: {}", lbl, FormatScene(s));
						CaptureCaseViews(lbl);
						CheckNoSheathOverlap(t, lbl, s);
					}

					// 2) Single equipped R=Greatsword (2H grip) + Fav=Warhammer + draw anim
					ResetPlayerClean();
					SetSettings(true, true, false, true, true);
					SetItemFavorite(kIronGreatsword, true);
					SetItemFavorite(kIronWarhammer, true);
					EquipItemAndWait(kIronGreatsword, kBothHandsSlot);
					SleepMs(650);
					{
						const std::string lbl = std::string("49_") + o.tag + "_Rgs2h_fav_wh";
						auto s = InspectIedScene();
						SKSE::log::info("NODE_DUMP [{}]: {}", lbl, FormatScene(s));
						CaptureCaseViews(lbl);
						CheckNoSheathOverlap(t, lbl, s);
						VerifyCleanDrawAndSheathe(t, lbl, true, false, false);
					}

					// 3) Single equipped R=Greatsword (1H grip) + Fav=Warhammer + draw anim
					DrawAndWait(true);
					ToggleGrip();
					SettleMs(350);
					DrawAndWait(false);
					SleepMs(550);
					{
						const std::string lbl = std::string("49_") + o.tag + "_Rgs1h_fav_wh";
						auto s = InspectIedScene();
						SKSE::log::info("NODE_DUMP [{}]: {}", lbl, FormatScene(s));
						CaptureCaseViews(lbl);
						CheckNoSheathOverlap(t, lbl, s);
						VerifyCleanDrawAndSheathe(t, lbl, true, false, true);
					}

					// 4) Dual equipped R=Greatsword + L=Warhammer + draw anim
					EquipItemAndWait(kIronWarhammer, kLeftHandSlot);
					SleepMs(650);
					{
						const std::string lbl = std::string("49_") + o.tag + "_dual_Rgs_Lwh";
						auto s = InspectIedScene();
						SKSE::log::info("NODE_DUMP [{}]: {}", lbl, FormatScene(s));
						CaptureCaseViews(lbl);
						CheckNoSheathOverlap(t, lbl, s);
						VerifyCleanDrawAndSheathe(t, lbl, true, true, true);
					}
				}

				// Restore original outfit
				ClearAllTestFavs();
				SetBodyArmor(origBodyArmor);
			} });

			// 50. Direct weapon switches without unequipping everything in between
			suite.push_back({ "50_ied_direct_weapon_switches", [=](TestContext& t) {
				if (!GetModuleHandleA("ImmersiveEquipmentDisplays.dll")) {
					SKSE::log::info("50_ied_direct_weapon_switches: skipped (IED not loaded)");
					return;
				}
				EnsureExtraTestItems();
				ClearAllTestFavs();

				auto VerifySwitch = [&](const char* a_label, bool a_expectR, bool a_expectL, bool a_expect1HGrip, bool a_drawCheck) {
					SleepMs(650);
					auto s = InspectIedScene();
					SKSE::log::info("NODE_DUMP [{}]: {}", a_label, FormatScene(s));
					CaptureCaseViews(a_label);
					CheckNoSheathOverlap(t, a_label, s);
					if (a_drawCheck) {
						VerifyCleanDrawAndSheathe(t, a_label, a_expectR, a_expectL, a_expect1HGrip);
					}
				};

				// --- Right-hand direct switches (no unequip between steps) ---
				ResetPlayerClean();
				SetSettings(true, true, false, true, true);
				SetItemFavorite(kIronGreatsword, true);
				SetItemFavorite(kIronWarhammer, true);
				EquipItemAndWait(kIronGreatsword, kBothHandsSlot);
				SleepMs(500);

				// 50a: R=GS (2H) -> directly equip R=WH (2H)
				EquipItemAndWait(kIronWarhammer, kBothHandsSlot);
				VerifySwitch("50a_R_gs_to_wh", true, false, false, true);

				// 50b: R=WH (2H) -> directly equip R=GS (2H)
				EquipItemAndWait(kIronGreatsword, kBothHandsSlot);
				VerifySwitch("50b_R_wh_to_gs", true, false, false, true);

				// 50c: R=GS (2H) -> directly equip R=BA (2H) (with GS+BA fav)
				SetItemFavorite(kIronWarhammer, false);
				SetItemFavorite(kIronBattleaxe, true);
				EquipItemAndWait(kIronBattleaxe, kBothHandsSlot);
				VerifySwitch("50c_R_gs_to_ba", true, false, false, true);

				// 50d: R=BA (2H) -> directly equip R=GS (2H)
				EquipItemAndWait(kIronGreatsword, kBothHandsSlot);
				VerifySwitch("50d_R_ba_to_gs", true, false, false, true);

				// 50e: R=GS in 1H grip -> directly equip R=WH (2H)
				SetItemFavorite(kIronBattleaxe, false);
				SetItemFavorite(kIronWarhammer, true);
				DrawAndWait(true);
				ToggleGrip();
				SettleMs(350);
				DrawAndWait(false);
				SleepMs(450);
				EquipItemAndWait(kIronWarhammer, kBothHandsSlot);
				VerifySwitch("50e_R_gs1h_to_wh", true, false, false, true);

				// 50f: R=WH (2H) -> directly equip R=1H Iron Sword
				EquipItemAndWait(kIronSword, kRightHandSlot);
				VerifySwitch("50f_R_wh_to_1hsword", true, false, false, false);

				// 50g: R=1H Iron Sword -> directly equip R=GS (remembers 1H grip from 50e because rememberGrip=true)
				EquipItemAndWait(kIronGreatsword, kBothHandsSlot);
				VerifySwitch("50g_R_1hsword_to_gs", true, false, true, true);

				// --- Left-hand direct switches (no unequip between steps) ---
				ResetPlayerClean();
				SetSettings(true, true, false, true, true);
				SetItemFavorite(kIronGreatsword, true);
				SetItemFavorite(kIronWarhammer, true);
				EquipItemAndWait(kIronGreatsword, kLeftHandSlot);
				SleepMs(500);

				// 50h: L=GS -> directly equip L=WH (single left-hand 2H keeps iGripSwitchMode==0)
				EquipItemAndWait(kIronWarhammer, kLeftHandSlot);
				VerifySwitch("50h_L_gs_to_wh", false, true, false, true);

				// 50i: L=WH -> directly equip L=GS
				EquipItemAndWait(kIronGreatsword, kLeftHandSlot);
				VerifySwitch("50i_L_wh_to_gs", false, true, false, true);

				// 50j: L=GS -> directly equip L=BA (with GS+BA fav)
				SetItemFavorite(kIronWarhammer, false);
				SetItemFavorite(kIronBattleaxe, true);
				EquipItemAndWait(kIronBattleaxe, kLeftHandSlot);
				VerifySwitch("50j_L_gs_to_ba", false, true, false, true);

				// 50k: L=BA -> directly equip L=GS
				EquipItemAndWait(kIronGreatsword, kLeftHandSlot);
				VerifySwitch("50k_L_ba_to_gs", false, true, false, true);

				// --- Dual-wield direct single-hand swaps (no unequip between steps) ---
				ResetPlayerClean();
				SetSettings(true, true, false, true, true);
				SetItemFavorite(kIronGreatsword, true);
				SetItemFavorite(kIronWarhammer, true);
				SetItemFavorite(kIronBattleaxe, true);
				EquipItemAndWait(kIronGreatsword, kBothHandsSlot);
				EquipItemAndWait(kIronWarhammer, kLeftHandSlot);
				SleepMs(500);

				// 50l: R=GS + L=WH -> directly swap R to BA (keep L=WH)
				EquipItemAndWait(kIronBattleaxe, kRightHandSlot);
				VerifySwitch("50l_dual_Rgs_Lwh_swap_Rba", true, true, true, true);

				// 50m: R=BA + L=WH -> directly swap L to GS (keep R=BA)
				EquipItemAndWait(kIronGreatsword, kLeftHandSlot);
				VerifySwitch("50m_dual_Rba_Lwh_swap_Lgs", true, true, true, true);

				ClearAllTestFavs();
			} });

			suite.push_back({ "50_ied_greatsword_hip_parity", [=](TestContext& t) {
				if (!GetModuleHandleA("ImmersiveEquipmentDisplays.dll") || !InspectIedScene().hipPresetActive) {
					SKSE::log::info("skipping 50_ied_greatsword_hip_parity: IED Hips preset not active");
					return;
				}
				EnsureExtraTestItems();
				struct BladePose
				{
					bool visible{ false };
					RE::NiPoint3 center;
					RE::NiTransform transform;
				};
				auto capture = [&](const std::string& label, const char* nodeName) {
					BladePose pose;
					RunOnGameThread([&] {
						auto* player = RE::PlayerCharacter::GetSingleton();
						auto* root = player ? player->Get3D(false) : nullptr;
						if (!root) return;
						auto* pelvis = root->GetObjectByName("NPC Pelvis [Pelv]");
						auto* mount = root->GetObjectByName(nodeName);
						if (!pelvis || !mount) return;
						auto findBlade = [](auto&& recurse, RE::NiAVObject* object) -> RE::NiAVObject* {
							if (!object || object->GetAppCulled() || object->name == "Scb" || object->name == "ScbLeft") return nullptr;
							if (object->AsGeometry()) return object;
							if (auto* node = object->AsNode()) {
								for (auto& child : node->GetChildren()) {
									if (auto* blade = recurse(recurse, child.get())) return blade;
								}
							}
							return nullptr;
						};
						if (auto* blade = findBlade(findBlade, mount)) {
							const auto invPelvis = pelvis->world.Invert();
							pose = { true, invPelvis * blade->worldBound.center, invPelvis * blade->world };
						}
					});
					t.Check(pose.visible, label + ": no visible greatsword geometry on " + nodeName);
					CaptureCaseViews(label);
					return pose;
				};
				for (const auto primary : { kIronWarhammer, kIronBattleaxe }) {
					const std::string label = primary == kIronWarhammer ? "parity_wh" : "parity_ba";
					ClearAllTestFavs();
					ResetPlayerClean();
					SetSettings(true, true, false, true, true);
					SetItemFavorite(primary, true);
					SetItemFavorite(kIronGreatsword, true);
					EquipItemAndWait(primary, kBothHandsSlot);
					SleepMs(650);
					const auto favorite = capture(label + "_fav", "OBJECT R WeaponBackLeft");
					EquipItemAndWait(kIronGreatsword, kLeftHandSlot);
					SleepMs(650);
					const auto equipped = capture(label + "_equipped", "WeaponBackLeft");
					if (favorite.visible && equipped.visible) {
						const float distance = (favorite.center - equipped.center).Length();
						float rotationDelta = 0.0f;
						for (int row = 0; row < 3; ++row) {
							for (int col = 0; col < 3; ++col) {
								rotationDelta = std::max(rotationDelta, std::abs(favorite.transform.rotate.entry[row][col] - equipped.transform.rotate.entry[row][col]));
							}
						}
						const float scaleDelta = std::abs(favorite.transform.scale - equipped.transform.scale);
						SKSE::log::info("HIP_PARITY {} position={:.4f} rotation={:.4f} scale={:.4f}", label, distance, rotationDelta, scaleDelta);
						t.Check(distance < 0.25f && rotationDelta < 0.01f && scaleDelta < 0.01f,
							label + ": favorited blade no longer matches equipped blade (position delta " + std::to_string(distance) + ")");
					}
					EquipItemAndWait(primary == kIronWarhammer ? kIronBattleaxe : kIronWarhammer, kLeftHandSlot);
					SleepMs(650);
					const auto shared = capture(label + "_shared", "OBJECT R WeaponBackLeft");
					const auto scene = InspectIedScene();
					t.Check(CountAt(scene, { "WeaponBackAxeMaceLeft" }) == 1, label + ": missing equipped axe/hammer on right hip: " + FormatScene(scene));
					CheckNoSheathOverlap(t, label + "_shared", scene);
					if (shared.visible && equipped.visible) {
						const float distance = (shared.center - equipped.center).Length();
						SKSE::log::info("HIP_PARITY {}_shared clearance={:.4f}", label, distance);
						t.Check(distance >= 4.5f, label + ": no greatsword clearance on shared hip");
					}
				}
				ClearAllTestFavs();
			} });

			suite.push_back({ "51_ied_hip_regressions", [=](TestContext& t) {
				if (!GetModuleHandleA("ImmersiveEquipmentDisplays.dll")) {
					SKSE::log::info("skipping 51_ied_hip_regressions: IED not loaded");
					return;
				}
				EnsureExtraTestItems();
				ResetPlayerClean();
				SetSettings(true, true, false, true, true);
				ClearAllTestFavs();
				auto sInit = InspectIedScene();
				if (!sInit.hipPresetActive) {
					SKSE::log::info("skipping 51_ied_hip_regressions: not in hip profile");
					return;
				}

				auto waitForWs = [](int targetWs, int maxMs) -> bool {
					for (int waited = 0; waited < maxMs; waited += 40) {
						if (CaptureState().weaponState == targetWs) return true;
						SleepMs(40);
					}
					return CaptureState().weaponState == targetWs;
				};

				struct TransitionReport
				{
					bool                     reachedTarget{ false };
					int                      finalWs{ -1 };
					int                      finalRt{ -1 };
					int                      finalMode{ -1 };
					bool                     was1P{ false };
					int                      beginDrawCount{ 0 };
					int                      backFlashFrames{ 0 };
					int                      leftHipFlashFrames{ 0 };
					bool                     sawBrief1hIdle{ false };
					float                    peakHandX{ -999.0f };
					float                    minHandX{ 999.0f };
					float                    minDistRightHip{ 999.0f };
					float                    minDistLeftHip{ 999.0f };
					float                    maxPostDrawHandJump{ 0.0f };
					int                      maxJumpMs{ -1 };
					std::vector<std::string> equipClips;
					std::vector<std::string> allClips;
				};

				auto RecordWeaponTransition = [&](const std::string& label, bool draw, bool expect2HStandalone) -> TransitionReport {
					TransitionReport rep;
					const auto evMark = EventMark();
					const int targetWs = draw ? 3 : 0;
					const auto startMs = NowMs();
					DrawWeapon(draw);

					bool targetReached = false;
					std::uint64_t settledStartMs = 0;
					bool hasPrevHand = false;
					RE::NiPoint3 prevHand{};
					std::uint64_t drawHandoffMs = 0;

					for (int step = 0; step < 220; ++step) {
						SleepMs(16);
						const auto now = NowMs();
						const int relMs = static_cast<int>(now - startMs);
						auto st = CaptureState();
						if (step == 0) rep.was1P = st.isFirstPerson;
						rep.finalWs = st.weaponState;
						rep.finalRt = st.graph3P.rt;
						rep.finalMode = st.graph3P.mode;

						const auto& activeClips = st.isFirstPerson ? st.graph1P.clips : st.graph3P.clips;
						bool equipActive = false;
						for (const auto& c : activeClips) {
							std::string lc = c;
							for (auto& ch : lc) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
							if (std::find(rep.allClips.begin(), rep.allClips.end(), lc) == rep.allClips.end()) {
								rep.allClips.push_back(lc);
							}
							if (lc.find("equip") != std::string::npos) {
								equipActive = true;
								if (std::find(rep.equipClips.begin(), rep.equipClips.end(), lc) == rep.equipClips.end()) {
									rep.equipClips.push_back(lc);
								}
							}
							if (draw && expect2HStandalone && st.weaponState == 3 &&
								(lc.find("1hm_idle") != std::string::npos || lc.find("1hm_walkarm") != std::string::npos || lc.find("1hm_runarm") != std::string::npos)) {
								rep.sawBrief1hIdle = true;
							}
						}

						if (!st.isFirstPerson) {
							// Sample 3P right-hand pelvis-local trajectory + weapon socket flash check
							RE::NiPoint3 handLocal{};
							bool gotHand = false;
							bool backFlash = false;
							bool leftFlash = false;
							RunOnGameThread([&] {
								auto* p = RE::PlayerCharacter::GetSingleton();
								auto* root = p ? p->Get3D(false) : nullptr;
								if (!root) return;
								auto* pelvis = root->GetObjectByName("NPC Pelvis [Pelv]");
								auto* rhand = root->GetObjectByName("NPC R Hand [RHnd]");
								if (pelvis && rhand) {
									const RE::NiPoint3 dp = rhand->world.translate - pelvis->world.translate;
									const auto& R = pelvis->world.rotate;
									handLocal.x = R.entry[0][0] * dp.x + R.entry[1][0] * dp.y + R.entry[2][0] * dp.z;
									handLocal.y = R.entry[0][1] * dp.x + R.entry[1][1] * dp.y + R.entry[2][1] * dp.z;
									handLocal.z = R.entry[0][2] * dp.x + R.entry[1][2] * dp.y + R.entry[2][2] * dp.z;
									gotHand = true;
								}
								if (auto* wb = root->GetObjectByName("WeaponBack")) {
									const char* pName = (wb->parent && wb->parent->name.c_str()) ? wb->parent->name.c_str() : "";
									const bool onFsm = std::strstr(pName, "FSM") != nullptr;
									if (!onFsm) {
										if (auto* n = wb->AsNode()) {
											for (auto& ch : n->GetChildren()) {
												if (ch && !ch->GetAppCulled()) { backFlash = true; break; }
											}
										}
									}
								}
								for (const char* ln : { "WeaponSword", "WeaponAxe", "WeaponMace", "WeaponSwordLeft", "WeaponAxeLeft", "WeaponMaceLeft" }) {
									if (auto* lo = root->GetObjectByName(ln)) {
										if (auto* n = lo->AsNode()) {
											for (auto& ch : n->GetChildren()) {
												if (ch && !ch->GetAppCulled()) { leftFlash = true; break; }
											}
										}
									}
								}
							});
							if (backFlash) ++rep.backFlashFrames;
							if (leftFlash) ++rep.leftHipFlashFrames;
							if (gotHand) {
								if (equipActive || st.weaponState == 1 || st.weaponState == 2 || st.weaponState == 4 || st.weaponState == 5) {
									if (handLocal.x > rep.peakHandX) rep.peakHandX = handLocal.x;
									if (handLocal.x < rep.minHandX) rep.minHandX = handLocal.x;
									const float dRight = (handLocal - RE::NiPoint3(13.2f, 14.2f, 13.9f)).Length();
									const float dLeft = (handLocal - RE::NiPoint3(-13.2f, 14.2f, 13.9f)).Length();
									if (dRight < rep.minDistRightHip) rep.minDistRightHip = dRight;
									if (dLeft < rep.minDistLeftHip) rep.minDistLeftHip = dLeft;
								}
								if (draw && st.weaponState == 3 && drawHandoffMs == 0) {
									drawHandoffMs = now;
								}
								if (hasPrevHand && draw && drawHandoffMs != 0 && (now - drawHandoffMs) >= 60) {
									const float jump = (handLocal - prevHand).Length();
									if (jump > rep.maxPostDrawHandJump) {
										rep.maxPostDrawHandJump = jump;
										rep.maxJumpMs = relMs;
									}
								}
								prevHand = handLocal;
								hasPrevHand = true;
							}
						}

						if (st.weaponState == targetWs && !equipActive) {
							if (!targetReached) {
								targetReached = true;
								settledStartMs = now;
							} else if (now - settledStartMs >= 260) {
								rep.reachedTarget = true;
								break;
							}
						} else {
							targetReached = false;
						}
					}

					{
						std::lock_guard lock(g_eventMutex);
						for (std::size_t idx = evMark; idx < g_events.size(); ++idx) {
							if (g_events[idx].tag == "BeginWeaponDraw") {
								++rep.beginDrawCount;
							}
						}
					}

					std::string eqStr;
					for (const auto& c : rep.equipClips) eqStr += (eqStr.empty() ? "" : ",") + c;
					SKSE::log::info("TRANSITION [{}] draw={} ok={} ws={} rt={} m={} beginDraws={} backFlash={} leftFlash={} brief1h={} peakX={:.1f} dRHip={:.1f} dLHip={:.1f} maxJump={:.1f}@{}ms equip=[{}]",
						label, draw, rep.reachedTarget, rep.finalWs, rep.finalRt, rep.finalMode,
						rep.beginDrawCount, rep.backFlashFrames, rep.leftHipFlashFrames, rep.sawBrief1hIdle,
						rep.peakHandX, rep.minDistRightHip, rep.minDistLeftHip,
						rep.maxPostDrawHandJump, rep.maxJumpMs, eqStr);
					return rep;
				};

				auto CheckLeftHipDrawAndSheathe = [&](const std::string& label, RE::FormID weapId, bool standalone2H) {
					auto sc = InspectIedScene();
					SKSE::log::info("NODE_DUMP [{}_sheathed]: {}", label, FormatScene(sc));
					bool onLeftHip = false;
					for (const auto& e : sc.entries) {
						if (e.node == "WeaponBack" && e.parent.find("FSM") != std::string::npos && e.lx < -5.0f && e.distPelvis <= 36.0f) {
							onLeftHip = true;
						}
					}
					t.Check(onLeftHip && CountAt(sc, { "WeaponSword", "WeaponAxe", "WeaponMace" }) == 0,
						label + ": expected WeaponBack on LEFT hip (MOV WeaponBackFSM, lx<-5): " + FormatScene(sc));
					CaptureCaseViews(label + "_sheathed");

					auto dr = RecordWeaponTransition(label + "_draw", true, standalone2H);
					std::string drClips;
					bool sawWrongDraw = false;
					for (const auto& c : dr.equipClips) {
						drClips += (drClips.empty() ? "" : ",") + c;
						if (c.find("axe_equip") != std::string::npos || c.find("mace_equip") != std::string::npos) {
							sawWrongDraw = true;
						}
					}
					t.Check(dr.reachedTarget, label + ": draw did not settle to kDrawn (ws=" + std::to_string(dr.finalWs) + ")");
					t.Check(dr.beginDrawCount <= 1, label + ": duplicate BeginWeaponDraw during draw (" + std::to_string(dr.beginDrawCount) + ")");
					t.Check(dr.backFlashFrames == 0 && dr.leftHipFlashFrames == 0,
						label + ": weapon jumped off FSM or onto 1H node during draw (back=" + std::to_string(dr.backFlashFrames) + " 1hNode=" + std::to_string(dr.leftHipFlashFrames) + ")");
					if (!dr.was1P) {
						t.Check(!sawWrongDraw, label + ": draw played wrong-side axe/mace clip: [" + drClips + "]");
						t.Check(dr.minHandX <= -10.0f && dr.minDistLeftHip <= 15.0f,
							label + ": right hand did not reach LEFT hip on draw (minX=" + std::to_string(dr.minHandX) +
							" dLHip=" + std::to_string(dr.minDistLeftHip) + " dRHip=" + std::to_string(dr.minDistRightHip) + ")");
						if (standalone2H) {
							t.Check(!dr.sawBrief1hIdle, label + ": brief 1hm_idle tweak detected after standalone 2H hip draw");
						}
					}

					auto sh = RecordWeaponTransition(label + "_sheathe", false, standalone2H);
					std::string shClips;
					bool sawWrongSh = false;
					for (const auto& c : sh.equipClips) {
						shClips += (shClips.empty() ? "" : ",") + c;
						if (c.find("axe_unequip") != std::string::npos || c.find("mace_unequip") != std::string::npos) {
							sawWrongSh = true;
						}
					}
					t.Check(sh.reachedTarget && sh.finalWs == 0, label + ": sheath should settle to kSheathed (ws=" + std::to_string(sh.finalWs) + ")");
					t.Check(sh.backFlashFrames == 0 && sh.leftHipFlashFrames == 0,
						label + ": weapon jumped off FSM or onto 1H node during sheath (back=" + std::to_string(sh.backFlashFrames) + " 1hNode=" + std::to_string(sh.leftHipFlashFrames) + ")");
					if (!sh.was1P) {
						t.Check(!sawWrongSh, label + ": sheath played wrong-side axe/mace clip: [" + shClips + "]");
					}
					(void)weapId;
				};

				// 51a: Greatsword standalone on left hip -> cross-draw from left hip + clean sheath
				ResetPlayerClean();
				SetSettings(true, true, false, true, true);
				EquipItemAndWait(kIronGreatsword, kBothHandsSlot);
				SleepMs(200);
				CheckLeftHipDrawAndSheathe("51a_hip_gs", kIronGreatsword, true);

				// 51b: Battleaxe standalone on left hip -> cross-draw from left hip (NOT axe_equip) + clean sheath
				ResetPlayerClean();
				SetSettings(true, true, false, true, true);
				EquipItemAndWait(kIronBattleaxe, kBothHandsSlot);
				SleepMs(200);
				CheckLeftHipDrawAndSheathe("51b_hip_ba", kIronBattleaxe, true);

				// 51c: Warhammer standalone on left hip -> cross-draw from left hip (NOT axe_equip) + clean sheath
				ResetPlayerClean();
				SetSettings(true, true, false, true, true);
				EquipItemAndWait(kIronWarhammer, kBothHandsSlot);
				SleepMs(200);
				CheckLeftHipDrawAndSheathe("51c_hip_wh", kIronWarhammer, true);

				// 51d: Dual-wield WH (R, left hip) + GS (L, right hip) -> symmetric hips, clean draw/sheath -> unequip left GS -> WH stays on left hip
				ResetPlayerClean();
				SetSettings(true, true, false, true, true);
				EquipItemAndWait(kIronWarhammer, kBothHandsSlot);
				EquipItemAndWait(kIronGreatsword, kLeftHandSlot);
				SleepMs(350);
				{
					auto sDual = InspectIedScene();
					SKSE::log::info("NODE_DUMP [51d_dual_Rwh_Lgs]: {}", FormatScene(sDual));
					bool rLeftHip = false, lRightHip = false;
					for (const auto& e : sDual.entries) {
						if (e.node == "WeaponBack" && e.parent.find("FSM") != std::string::npos && e.lx < -5.0f) rLeftHip = true;
						if (e.node == "WeaponBackLeft" && e.parent.find("LeftFSM") != std::string::npos && e.lx > 5.0f) lRightHip = true;
					}
					t.Check(rLeftHip && lRightHip,
						"51d: expected symmetric dual hips (R on WeaponBackFSM lx<-5, L on WeaponBackLeftFSM lx>+5): " + FormatScene(sDual));
					CaptureCaseViews("51d_dual_Rwh_Lgs");
					VerifyCleanDrawAndSheathe(t, "51d_dual_Rwh_Lgs", true, true, true);
				}
				UnequipItem(kIronGreatsword, kLeftHandSlot);
				SleepMs(400);
				{
					auto sAfter = InspectIedScene();
					SKSE::log::info("NODE_DUMP [51d_wh_after_unequip_left]: {}", FormatScene(sAfter));
					bool stillLeftHip = false;
					for (const auto& e : sAfter.entries) {
						if (e.node == "WeaponBack" && e.parent.find("FSM") != std::string::npos && e.lx < -5.0f) stillLeftHip = true;
					}
					t.Check(stillLeftHip, "51d: Warhammer after unequipping left-hand GS must stay on left hip (WeaponBackFSM): " + FormatScene(sAfter));
					CaptureCaseViews("51d_wh_after_unequip_left");
				}

				// 51e: Left-hand BA & WH standalone -> right hip (WeaponBackAxeMaceLeftFSM, lx>+5), clean draw/sheath, unequip returns fav cleanly
				ClearAllTestFavs();
				ResetPlayerClean();
				SetItemFavorite(kIronBattleaxe, true);
				SetItemFavorite(kIronWarhammer, true);
				for (auto [lbl, wid] : std::vector<std::pair<const char*, RE::FormID>>{ { "51e_left_ba", kIronBattleaxe }, { "51e_left_wh", kIronWarhammer } }) {
					EquipItemAndWait(wid, kLeftHandSlot);
					SleepMs(300);
					auto sc = InspectIedScene();
					SKSE::log::info("NODE_DUMP [{}]: {}", lbl, FormatScene(sc));
					bool onRightHip = false;
					for (const auto& e : sc.entries) {
						if (e.node == "WeaponBackAxeMaceLeft" && e.parent.find("LeftFSM") != std::string::npos && e.lx > 5.0f && e.distPelvis <= 36.0f) {
							onRightHip = true;
						}
					}
					t.Check(onRightHip, std::string(lbl) + ": expected left 2H on right hip (WeaponBackAxeMaceLeftFSM, lx>+5): " + FormatScene(sc));
					CaptureCaseViews(lbl);
					VerifyCleanDrawAndSheathe(t, lbl, false, true, false);
					UnequipItem(wid, kLeftHandSlot);
					SleepMs(350);
				}
				ClearAllTestFavs();

				// 51f: Single wield + offhand (spell, torch, shield) for GS, BA, WH -> left hip, no wrong-side axe/mace draw/sheath
				struct OffhandCase { const char* name; RE::FormID weap; };
				const std::vector<OffhandCase> ohCases = {
					{ "gs", kIronGreatsword },
					{ "ba", kIronBattleaxe },
					{ "wh", kIronWarhammer },
				};
				for (const auto& wc : ohCases) {
					for (int oh = 0; oh < 3; ++oh) {
						const char* ohName = (oh == 0) ? "spell" : (oh == 1) ? "torch" : "shield";
						std::string lbl = std::string("51f_") + wc.name + "_" + ohName;
						ResetPlayerClean();
						SetSettings(true, true, false, true, true);
						EquipItemAndWait(wc.weap, kBothHandsSlot);
						if (oh == 0) EquipSpellAndWait(kFlamesSpell, kLeftHandSlot);
						else if (oh == 1) EquipItemAndWait(kTorch, kLeftHandSlot);
						else EquipItemAndWait(kIronShield, kLeftHandSlot);
						SleepMs(250);
						CheckLeftHipDrawAndSheathe(lbl, wc.weap, false);
					}
				}

				// 51g: Locomotion draw + sheathe on hip for GS, BA, WH
				for (const auto& wc : ohCases) {
					ResetPlayerClean();
					SetSettings(true, true, false, true, true);
					EquipItemAndWait(wc.weap, kBothHandsSlot);
					SleepMs(200);
					SetMoveVec(0.0f, 1.0f, true);
					SleepMs(300);
					CheckLeftHipDrawAndSheathe(std::string("51g_loco_") + wc.name, wc.weap, true);
					SetMoveVec(0.0f, 0.0f, false);
				}

				ClearAllTestFavs();
				(void)waitForWs;
			} });

			// 52. Rapid unsheathe -> immediate sheathe while running (repro for stuck sheathe during locomotion)
			suite.push_back({ "52_rapid_run_draw_sheathe", [=](TestContext& t) {
				struct Case {
					const char* name;
					RE::FormID rightWeap;
					RE::FormID leftWeap;
					bool toggle1H;
					bool earlyPressBeforeOut;
					bool iedIntegration = true;
				};
				const std::vector<Case> cases = {
					{ "vanilla_1h_after_out",  kIronSword,      0,              false, false },
					{ "gs_2h_after_out",       kIronGreatsword, 0,              false, false },
					{ "ba_2h_after_out",       kIronBattleaxe,  0,              false, false },
					{ "wh_2h_after_out",       kIronWarhammer,  0,              false, false },
					{ "gs_1h_after_out",       kIronGreatsword, 0,              true,  false },
					{ "ba_1h_after_out",       kIronBattleaxe,  0,              true,  false },
					{ "wh_1h_after_out",       kIronWarhammer,  0,              true,  false },
					{ "dual_gs_wh_after_out",  kIronGreatsword, kIronWarhammer, false, false },
					{ "gs_2h_early_press",     kIronGreatsword, 0,              false, true  },
					{ "gs_1h_early_press",     kIronGreatsword, 0,              true,  true  },
					{ "wh_1h_early_press",     kIronWarhammer,  0,              true,  true  },
					{ "standalone_wh_1h_early_press", kIronWarhammer, 0, true, true, false },
				};
				for (const auto& c : cases) {
					ResetPlayerClean();
					SetSettings(true, true, false, true, c.iedIntegration);
					EquipItemAndWait(c.rightWeap, c.rightWeap == kIronSword ? kRightHandSlot : kBothHandsSlot);
					if (c.leftWeap) {
						EquipItemAndWait(c.leftWeap, kLeftHandSlot);
					}
					if (c.toggle1H) {
						DrawAndWait(true);
						ToggleGrip();
						SettleMs(400);
						DrawAndWait(false);
						SettleMs(300);
					}
					// Keep running continuously through draw AND sheathe
					SetMoveVec(0.0f, 1.0f, true);
					SleepMs(300);
					const auto mark = EventMark();
					RunOnGameThread([] {
						if (auto* p = RE::PlayerCharacter::GetSingleton()) {
							p->DrawWeaponMagicHands(true);
						}
					});
					// Wait for weaponDraw (ws == 3)
					bool sawDrawn = false;
					for (int i = 0; i < 200; ++i) {
						int ws = 0;
						RunOnGameThread([&] {
							if (auto* p = RE::PlayerCharacter::GetSingleton()) {
								ws = static_cast<int>(p->AsActorState()->GetWeaponState());
							}
						});
						if (ws == 3) { sawDrawn = true; break; }
						SleepMs(10);
					}
					if (c.earlyPressBeforeOut) {
						// Simulate pressing R right after weaponDraw while equip clip is still finishing
						SleepMs(80);
						RunOnGameThread([] {
							if (auto* p = RE::PlayerCharacter::GetSingleton()) {
								p->DrawWeaponMagicHands(false);
							}
						});
					} else {
						// Wait for WeapEquip_Out / WeapEquip_OutMoving (draw finished while running)
						for (int i = 0; i < 150; ++i) {
							auto evsNow = GetEventsSnapshot();
							bool sawOut = false;
							for (std::size_t k = mark; k < evsNow.size(); ++k) {
								if (evsNow[k].tag == "WeapEquip_Out" || evsNow[k].tag == "WeapEquip_OutMoving") {
									sawOut = true;
									break;
								}
							}
							if (sawOut) break;
							SleepMs(10);
						}
						// Immediately sheathe while STILL running
						RunOnGameThread([] {
							if (auto* p = RE::PlayerCharacter::GetSingleton()) {
								p->DrawWeaponMagicHands(false);
							}
						});
					}
					// Poll up to 1500ms for kSheathed WHILE STILL RUNNING, tracking speed
					int finalWs = -1;
					bool sheathedWhileRunning = false;
					float minSpeed = 9999.0f;
					float maxSpeed = 0.0f;
					for (int i = 0; i < 150; ++i) {
						float sp = 0.0f;
						RunOnGameThread([&] {
							if (auto* p = RE::PlayerCharacter::GetSingleton()) {
								finalWs = static_cast<int>(p->AsActorState()->GetWeaponState());
								p->GetGraphVariableFloat("Speed", sp);
							}
						});
						if (sp < minSpeed) minSpeed = sp;
						if (sp > maxSpeed) maxSpeed = sp;
						if (finalWs == 0) { sheathedWhileRunning = true; break; }
						SleepMs(10);
					}
					// If early press was dropped, check if pressing R again after draw-out while STILL running works
					bool retrySheathed = false;
					if (c.earlyPressBeforeOut && !sheathedWhileRunning) {
						RunOnGameThread([] {
							if (auto* p = RE::PlayerCharacter::GetSingleton()) {
								p->DrawWeaponMagicHands(false);
							}
						});
						for (int i = 0; i < 150; ++i) {
							RunOnGameThread([&] {
								if (auto* p = RE::PlayerCharacter::GetSingleton()) {
									finalWs = static_cast<int>(p->AsActorState()->GetWeaponState());
								}
							});
							if (finalWs == 0) { retrySheathed = true; break; }
							SleepMs(10);
						}
					}
					auto stPost = CaptureState();
					SetMoveVec(0.0f, 0.0f, false);
					auto joinClips = [](const std::vector<std::string>& v) {
						std::string out;
						for (const auto& s : v) { out += (out.empty() ? "" : ",") + s; }
						return out;
					};
					auto evs = GetEventsSnapshot();
					std::string evStr;
					for (std::size_t i = mark; i < evs.size(); ++i) {
						evStr += (evStr.empty() ? "" : ",") + evs[i].tag + "(rt=" + std::to_string(evs[i].rt) + ")";
					}
					SKSE::log::info("LOCO_SHEATHE [{}]: drawn={} sheathedRunning={} retrySheathed={} finalWs={} minSp={:.1f} maxSp={:.1f} post(rt={},m={},clips=[{}]) evs=[{}]",
						c.name, sawDrawn, sheathedWhileRunning, retrySheathed, finalWs, minSpeed, maxSpeed,
						stPost.graph3P.rt, stPost.graph3P.mode, joinClips(stPost.graph3P.clips), evStr);
					if (c.leftWeap == 0) {
						const bool dwLeak = evStr.find("WPNLeftHandDraw") != std::string::npos ||
							joinClips(stPost.graph3P.clips).find("DW_ShieldAdjustment") != std::string::npos;
						t.Check(!dwLeak, std::string(c.name) + ": single weapon played dual-wield draw/sheathe animation");
					}
					t.Check(sawDrawn && sheathedWhileRunning && minSpeed > 100.0f,
						std::string(c.name) + ": must sheathe on first press while continuously running (drawn=" +
						std::to_string(sawDrawn) + " sheathed=" + std::to_string(sheathedWhileRunning) +
						" retry=" + std::to_string(retrySheathed) +
						" finalWs=" + std::to_string(finalWs) + " minSp=" + std::to_string(minSpeed) + ")");
				}
			} });

			suite.push_back({ "53_ied_ready_weapon_burst", [=](TestContext& t) {
				if (!GetModuleHandleA("ImmersiveEquipmentDisplays.dll")) return;
				using State = RE::WEAPON_STATE;
				enum class Press { Tap, DuringTransition, Tail, Held };
				auto hasTransition = [](const GraphSnapshot& graph) {
					return ClipsContainAny(graph.clips, { "_equip", "_unequip" });
				};
				auto ready = [&](const std::string& label, int press, Press kind = Press::Tap) {
					return RunOnGameThread([&] {
						auto* pc = RE::PlayerControls::GetSingleton();
						auto* handler = pc ? pc->readyWeaponHandler : nullptr;
						auto* events = RE::UserEvents::GetSingleton();
						auto* player = RE::PlayerCharacter::GetSingleton();
						if (!handler || !events || !player) return false;
						if (kind == Press::DuringTransition || kind == Press::Tail) {
							const auto state = player->AsActorState()->GetWeaponState();
							if (state == State::kDrawn || state == State::kSheathed) {
								RE::BSTSmartPointer<RE::BSAnimationGraphManager> mgr;
								if (!player->GetAnimationGraphManager(mgr) || !mgr || mgr->graphs.empty()) return false;
								auto* camera = RE::PlayerCamera::GetSingleton();
								if (!hasTransition(ReadGraph(mgr->graphs[0].get())) &&
									!(camera && camera->IsInFirstPerson() && mgr->graphs.size() > 1 &&
										hasTransition(ReadGraph(mgr->graphs[1].get())))) return false;
							} else if (kind == Press::Tail) {
								return false;
							}
						}
						bool handled = false;
						for (const bool down : { true, false }) {
							if (auto* ev = RE::ButtonEvent::Create(RE::INPUT_DEVICE::kKeyboard,
									events->readyWeapon, 0x13, down ? 1.0f : 0.0f,
									down && kind != Press::Held ? 0.0f : 0.25f)) {
								const bool accepted = handler->IsInputEventHandlingEnabled() && handler->CanProcess(ev);
								SKSE::log::info("READY_BURST [{}] tick={} press={} down={} accepted={} ws={}",
									label, NowMs(), press, down, accepted,
									static_cast<int>(player->AsActorState()->GetWeaponState()));
								if (accepted) handler->ProcessButton(ev, &pc->data);
								if (down) handled = accepted;
								delete ev;
							}
						}
						return handled;
					});
				};
				auto isStable = [&](const StateSnapshot& state) {
					return (state.weaponState == static_cast<int>(State::kSheathed) ||
						state.weaponState == static_cast<int>(State::kDrawn)) &&
						!hasTransition(state.graph3P) && (!state.isFirstPerson || !hasTransition(state.graph1P));
				};
				auto waitForState = [&](State target) {
					const auto deadline = NowMs() + 3200;
					while (NowMs() < deadline) {
						const auto state = CaptureState();
						if (state.weaponState == static_cast<int>(target) && isStable(state)) return true;
						SleepMs(30);
					}
					return false;
				};
				enum class Grip { Left, Right, Deferred };
				for (const auto grip : { Grip::Left, Grip::Right, Grip::Deferred }) {
					const bool left = grip == Grip::Left;
					const bool deferred = grip == Grip::Deferred;
					if (deferred && (g_locomotionMode || g_firstPersonMode)) continue;
					auto equip = [&] {
						ResetPlayerClean();
						SetSettings(true, deferred, false, true, !deferred);
						EquipItemAndWait(kIronWarhammer, left ? kLeftHandSlot : kBothHandsSlot);
						if (deferred) {
							EquipItemAndWait(kIronShield, kLeftHandSlot);
							// IED normally applies auto-grip immediately. Enable it with a draw already armed.
							SetSettings(true, true, false, true, true);
						} else if (!left) {
							DrawAndWait(true);
							ToggleGrip();
							SettleMs(400);
							DrawAndWait(false);
						}
					};
					equip();
					const auto setup = CaptureState();
					const auto scene = InspectIedScene();
					if (deferred && !scene.hipPresetActive) continue;
					const auto label = std::format("{}/{}/{}", scene.hipPresetActive ? "hips" : "back",
						left ? "left-only" : (deferred ? "deferred-auto-grip" : "right-only-1h"),
						g_locomotionMode ? "moving" : (setup.isFirstPerson ? "1p" : "3p"));
					auto armed = [](const StateSnapshot& state) {
						return state.leftForm == kIronShield && state.modState.tracked == 0 && state.modState.armed == kIronWarhammer;
					};
					const bool equipped = setup.modState.iedDrawAnimActive &&
						(deferred ? armed(setup) : left ? (setup.rightForm == 0 && setup.modState.leftTracked == kIronWarhammer) :
							(setup.leftForm == 0 && setup.modState.tracked == kIronWarhammer));
					t.Check(equipped, label + ": expected IED active and the specified grip setup");
					if (!equipped) continue;
					SKSE::log::info("READY_BURST [{}] setup {}", label, FormatScene(scene));
					for (const bool draw : { true, false }) {
						if (deferred && !draw) continue;
						const auto trial = label + (draw ? "/during-draw" : "/during-sheathe");
						const auto start = draw ? State::kSheathed : State::kDrawn;
						const auto target = draw ? State::kDrawn : State::kSheathed;
						auto prepare = [&](State state) {
							if (!deferred) DrawAndWait(state == State::kDrawn);
							return waitForState(state) && (!deferred || armed(CaptureState()));
						};
						const bool control = prepare(start) && ready(trial + "/control", 0) && waitForState(target);
						t.Check(control, trial + ": one Ready Weapon press did not complete control transition");
						if (!control) continue;
						if (deferred) equip();
						const bool prepared = prepare(start);
						t.Check(prepared, trial + ": could not return to a stable starting state");
						if (!prepared) continue;
						ClearEvents();
						const bool hips = scene.hipPresetActive;
						bool sentDuringTransition = false;
						bool sentInTail = false;
						const auto t0 = NowMs();
						int press = 0;
						int prev = -1;
						std::vector<std::string> clips;
						constexpr int taps = 15;
						constexpr unsigned intervalMs = 125;
						const auto settleMs = hips ? 3200u : 5000u;
						while (NowMs() - t0 < (taps - 1) * intervalMs + settleMs) {
							if (press < taps && NowMs() - t0 >= intervalMs * static_cast<unsigned>(press)) {
								const auto kind = hips && press != 0 ? Press::DuringTransition : Press::Tap;
								const bool sent = ready(trial, press++, kind);
								if (kind == Press::DuringTransition && sent) sentDuringTransition = true;
							}
							const auto s = CaptureState();
							if (hips && !sentInTail && s.weaponState == static_cast<int>(target) && !isStable(s)) {
								sentInTail = ready(trial + "/tail", press, Press::Tail);
							}
							const auto& graph = s.isFirstPerson ? s.graph1P : s.graph3P;
							if (prev != s.weaponState || clips != graph.clips) {
								std::string clipNames;
								for (const auto& clip : graph.clips) {
									if (!clipNames.empty()) clipNames += ',';
									clipNames += clip;
								}
								SKSE::log::info("READY_BURST [{}] tick={} +{}ms ws={} speed={:.0f} lt={} rt={} iState={} handL={} handR={} clips=[{}]",
									trial, NowMs(), NowMs() - t0, s.weaponState, s.speed, graph.lt, graph.rt, graph.iState,
									s.bones3P.shield, s.bones3P.weaponHand, clipNames);
								prev = s.weaponState;
								clips = graph.clips;
							}
							SleepMs(30);
						}
						if (hips) {
							t.Check(sentDuringTransition, trial + ": no extra press was sent during the transition");
							if (!left && !deferred) t.Check(sentInTail, trial + ": no extra press was sent during the clip tail");
							t.Check(ready(trial + "/held", 0, Press::Held), trial + ": held press was not delivered");
							SleepMs(100);
						}
						bool reversedWithoutFreshPress = false;
						for (const auto& e : GetEventsSnapshot()) {
							const auto tag = ToLower(e.tag);
							reversedWithoutFreshPress |= tag == (draw ? "beginweaponsheathe" : "beginweapondraw");
							if (tag.find("weapon") != std::string::npos || tag.find("equip") != std::string::npos || tag == "attackstop") {
								SKSE::log::info("READY_BURST [{}] event +{}ms {} lt={} rt={} iState={}",
									trial, e.ms + g_runStartMs - t0, e.tag, e.lt, e.rt, e.iState);
							}
						}
						const auto settled = CaptureState();
						const bool stable = isStable(settled);
						t.Check(stable, trial + ": burst did not settle");
						if (hips) {
							t.Check(settled.weaponState == static_cast<int>(target) && !reversedWithoutFreshPress,
								trial + ": a mid-transition or held press carried over into another transition");
							if (deferred) t.Check(settled.modState.tracked == kIronWarhammer, trial + ": draw did not engage auto-grip");
						}
						if (!stable) continue;
						const auto next = settled.weaponState == static_cast<int>(State::kDrawn) ? State::kSheathed : State::kDrawn;
						const bool accepted = ready(trial + "/fresh", 0);
						const bool recovered = waitForState(next);
						SKSE::log::info("READY_BURST [{}] result settled={} next={} recovered={} final={}", trial,
							settled.weaponState, static_cast<int>(next), recovered, static_cast<int>(GetWeaponState()));
						t.Check(accepted && recovered, trial + ": a fresh Ready Weapon press did not complete the next transition");
					}
				}
			} });

			suite.push_back({ "54_manual_g_revert_no_redraw", [](TestContext& t) {
				auto pressG = [] {
					RunOnGameThread([] {
						auto* input = RE::BSInputDeviceManager::GetSingleton();
						for (const bool down : { true, false }) {
							auto* button = RE::ButtonEvent::Create(RE::INPUT_DEVICE::kKeyboard, "", 0x22,
								down ? 1.0f : 0.0f, down ? 0.0f : 0.05f);
							RE::InputEvent* event = button;
							input->SendEvent(&event);
							delete button;
						}
					});
				};
				enum class Probe { Redraw, Attack, Block, Sheathe };
				auto button = [](Probe probe, bool down, float held) {
					RunOnGameThread([=] {
						auto* pc = RE::PlayerControls::GetSingleton();
						auto* events = RE::UserEvents::GetSingleton();
						const bool ready = probe == Probe::Sheathe;
						const bool block = probe == Probe::Block;
						auto* event = RE::ButtonEvent::Create(ready ? RE::INPUT_DEVICE::kKeyboard : RE::INPUT_DEVICE::kMouse,
							ready ? events->readyWeapon : block ? events->leftAttack : events->rightAttack,
							ready ? 0x13 : block ? 1 : 0, down ? 1.0f : 0.0f, held);
						if (ready) {
							auto* handler = pc->readyWeaponHandler;
							if (handler->IsInputEventHandlingEnabled() && handler->CanProcess(event)) handler->ProcessButton(event, &pc->data);
						} else {
							auto* handler = pc->attackBlockHandler;
							if (handler->CanProcess(event)) {
								handler->UpdateHeldStateActive(event);
								handler->ProcessButton(event, &pc->data);
							}
						}
						delete event;
					});
				};
				auto combat = [&](Probe probe) {
					const auto mark = EventMark();
					button(probe, true, 0.0f);
					for (int i = 1; i <= 3; ++i) {
						SleepMs(35);
						button(probe, true, i * 0.035f);
					}
					SleepMs(35);
					button(probe, false, 0.14f);
					return probe == Probe::Block ? WaitForEvent("blockStartOut", 700, mark) :
						(WaitForEvent("weaponSwing", 700, mark) || WaitForEvent("HitFrame", 100, mark));
				};
				auto trial = [&](bool withSpell, Probe probe) {
				SetSettings(false, false, false, true, false);
				EquipItemAndWait(kIronGreatsword, kBothHandsSlot);
				DrawAndWait(true);
				pressG();
				SettleMs(500);
				const auto before = CaptureState();
				const auto& graph = before.isFirstPerson ? before.graph1P : before.graph3P;
				t.Check(graph.mode == 1 && before.leftForm == 0, "G did not enter right-only 1H grip");
				if (graph.mode != 1 || before.leftForm != 0) return;
				if (withSpell) {
					EquipSpellAndWait(kFlamesSpell, kLeftHandSlot);
					t.Check(CaptureState().leftForm == kFlamesSpell, "Flames was not equipped for the manual revert trial");
				}
				if (probe == Probe::Redraw) {
					const auto settleDeadline = NowMs() + 2000;
					for (;;) {
						const auto state = CaptureState();
						if (state.weaponState == static_cast<int>(RE::WEAPON_STATE::kDrawn) &&
							!ClipsContainAny(state.graph3P.clips, { "_equip" }) &&
							!ClipsContainAny(state.graph1P.clips, { "_equip" })) break;
						if (NowMs() >= settleDeadline) {
							t.Check(false, "manual G redraw probe: setup equip animation did not settle");
							return;
						}
						SleepMs(15);
					}
				}
				const auto mark = EventMark();
				pressG();
				if (probe == Probe::Attack || probe == Probe::Block) {
					SleepMs(35);
					const auto label = std::string(withSpell ? "Flames: " : "empty offhand: ") +
						(probe == Probe::Block ? "block" : "attack");
					t.Check(combat(probe), label + " failed immediately after G");
					SettleMs(1400);
					t.Check(combat(probe), label + " failed in settled 2H control");
					return;
				}
				if (probe == Probe::Sheathe) {
					SleepMs(35);
					button(probe, true, 0.0f);
					SleepMs(100);
					button(probe, false, 0.1f);
					const auto deadline = NowMs() + 1200;
					while (NowMs() < deadline && GetWeaponState() != RE::WEAPON_STATE::kSheathed) SleepMs(15);
					t.Check(GetWeaponState() == RE::WEAPON_STATE::kSheathed, "immediate Ready Weapon input did not sheathe");
					return;
				}
				bool drew = false;
				bool reverted = false;
				const auto deadline = NowMs() + 700;
				while (NowMs() < deadline) {
					const auto state = CaptureState();
					const auto& active = state.isFirstPerson ? state.graph1P : state.graph3P;
					reverted |= active.mode == 0 && active.rt == 5 && active.lt == 5;
					drew |= ClipsContainAny(state.graph3P.clips, { "2hm_equip", "2hw_equip", "2hc_equip" }) ||
						ClipsContainAny(state.graph1P.clips, { "2hm_equip", "2hw_equip", "2hc_equip" });
					SleepMs(15);
				}
				const auto events = GetEventsSnapshot();
				for (auto i = mark; i < events.size(); ++i) {
					drew |= events[i].tag == "weaponDraw" || events[i].tag == "WeapEquip_Out" ||
						events[i].tag == "WeapEquip_OutMoving";
				}
				t.Check(reverted, "second G press did not restore native 2H grip");
				t.Check(!drew, "manual G revert replayed the draw animation");
				};
				for (const bool withSpell : { false, true }) {
					for (const auto probe : { Probe::Redraw, Probe::Attack, Probe::Block, Probe::Sheathe }) {
						ResetPlayerClean();
						trial(withSpell, probe);
					}
				}
			} });

			auto native2hPov = [](TestContext& t, bool continuous) {
				using State = RE::WEAPON_STATE;
				auto require = [&](bool ok, const std::string& message) {
					t.Check(ok, message);
					return ok;
				};
				auto button = [](bool pov, bool down) {
					return RunOnGameThread([=] {
						auto* controls = RE::PlayerControls::GetSingleton();
						auto* events = RE::UserEvents::GetSingleton();
						const auto keyboard = RE::INPUT_DEVICE::kKeyboard;
						const auto key = pov ? RE::ControlMap::GetSingleton()->GetMappedKey(events->togglePOV.c_str(), keyboard) : 0x13;
						if (pov && key >= 256) return false;
						auto* event = RE::ButtonEvent::Create(keyboard, pov ? events->togglePOV : events->readyWeapon,
							key, down ? 1.0f : 0.0f, down ? 0.0f : 0.05f);
						if (!event) return false;
						bool accepted = true;
						if (pov) {
							// PlayerControls handles held-state dispatch for TogglePOVHandler.
							RE::InputEvent* input = event;
							RE::BSInputDeviceManager::GetSingleton()->SendEvent(&input);
						} else {
							auto* handler = controls->readyWeaponHandler;
							accepted = handler->IsInputEventHandlingEnabled() && handler->CanProcess(event);
							if (accepted) handler->ProcessButton(event, &controls->data);
						}
						delete event;
						return accepted;
					});
				};
				auto tap = [&](bool pov) {
					const bool down = button(pov, true);
					if (pov) SleepMs(50);
					const bool up = button(pov, false);
					return down && (!pov || up);
				};
				auto waitFor = [](auto predicate, std::uint32_t timeout) {
					const auto deadline = NowMs() + timeout;
					do {
						if (predicate()) return true;
						SleepMs(15);
					} while (NowMs() < deadline);
					return false;
				};
				auto wait = [&](auto predicate, std::uint32_t timeout) {
					return waitFor([&] { return predicate(CaptureState()); }, timeout);
				};
				const auto inPov = [](bool firstPerson) {
					return RunOnGameThread([=] {
						auto* camera = RE::PlayerCamera::GetSingleton();
						return camera && (firstPerson ? camera->IsInFirstPerson() : camera->IsInThirdPerson());
					});
				};
				const auto thirdPersonZoomTarget = [] {
					return RunOnGameThread([]() -> std::optional<float> {
						auto* camera = RE::PlayerCamera::GetSingleton();
						if (!camera || !camera->IsInThirdPerson()) return std::nullopt;
						return static_cast<RE::ThirdPersonState*>(camera->currentState.get())->targetZoomOffset;
					});
				};
				auto waitForPov = [&](bool firstPerson) {
					return waitFor([&] { return inPov(firstPerson); }, 1000);
				};
				auto logSnapshot = [](std::string_view label, const StateSnapshot& s) {
					auto names = [](const GraphSnapshot& graph) {
						std::string out;
						for (const auto& clip : graph.clips) {
							if (!out.empty()) out += ',';
							out += clip;
						}
						return out;
					};
					SKSE::log::info("POV_SHEATHE [{}] ws={} 1p={} speed={:.1f} hands={}/{} 3p=[{}] 1p=[{}]",
						label, s.weaponState, s.isFirstPerson, s.speed, s.bones3P.weaponHand, s.bones1P.weaponHand,
						names(s.graph3P), names(s.graph1P));
				};
				const bool start1p = g_firstPersonMode.load();
				auto log = [&](std::string_view label) { logSnapshot(label, CaptureState()); };
				auto setup = [&](const std::string& label) {
					ResetPlayerClean();
					SetSettings(false, false, false);
					EquipItemAndWait(kIronWarhammer, kBothHandsSlot);
					if (!inPov(start1p) && !require(tap(true) && waitForPov(start1p), label + ": could not establish initial POV")) return false;
					const auto initial = CaptureState();
					if (!require(initial.weaponState == static_cast<int>(State::kSheathed) && initial.modState.tracked == 0 &&
						initial.modState.leftTracked == 0 && initial.rightForm == kIronWarhammer && initial.leftForm == kIronWarhammer,
						label + ": native 2H setup")) return false;
					StopOrResumeLocomotion();
					return !g_locomotionMode || require(wait([](const StateSnapshot& s) { return s.speed > 40.0f; }, 1200),
						label + ": player did not start moving");
				};
				auto switchPov = [&](bool from1p, State transition, const std::string& label) {
					const auto initialZoom = from1p ? std::nullopt : thirdPersonZoomTarget();
					if (!tap(true)) return false;
					auto switched = [&](const StateSnapshot& s) {
						if (s.isFirstPerson == from1p || s.weaponState != static_cast<int>(transition) ||
							(continuous && g_locomotionMode && s.speed <= 40.0f)) return false;
						logSnapshot(label + " after POV input", s);
						return true;
					};
					bool changed = wait(switched, initialZoom ? 85 : 350);
					if (!changed && initialZoom) {
						const auto zoom = thirdPersonZoomTarget();
						// From wider 3P zoom the first tap can zoom in without switching POV.
						// Send the next native tap only if still 3P, zoom moved, and the same transition is live.
						if (zoom && *zoom < *initialZoom && GetWeaponState() == transition && !tap(true)) return false;
						changed = wait(switched, 265);
					}
					if (!changed) log(label + " missed POV switch");
					return changed;
				};
				if (continuous) {
					if (!setup("continuous POV")) return;
					// No resets or out-of-transition camera changes between cycles.
					for (int cycle = 1; cycle <= 6; ++cycle) {
						std::size_t mark = 0;
						for (bool drawing : { true, false }) {
							const bool from1p = drawing ? start1p : !start1p;
							const auto label = std::format("continuous cycle {} {} {} -> {}", cycle,
								drawing ? "draw" : "sheathe", from1p ? "1P" : "3P", from1p ? "3P" : "1P");
							if (!drawing && !require(WaitForEvent("attackStop", 1800, mark), label + ": draw did not reach attackStop")) return;
							mark = EventMark();
							if (!require(inPov(from1p) && tap(false), label + ": wrong starting POV or Ready Weapon input rejected")) return;
							const auto transition = drawing ? State::kDrawing : State::kSheathing;
							if (!require(WaitForEvent(drawing ? "BeginWeaponDraw" : "BeginWeaponSheathe", 1500, mark) &&
								wait([=](const StateSnapshot& s) { return s.weaponState == static_cast<int>(transition); }, 300) &&
								switchPov(from1p, transition, label), label + ": did not switch POV during the transition")) return;
							const auto settled = drawing ? State::kDrawn : State::kSheathed;
							if (!require(WaitForEvent(drawing ? "weaponDraw" : "WeaponSheathe", 2200, mark) && wait([=](const StateSnapshot& s) {
								return s.weaponState == static_cast<int>(settled) && s.isFirstPerson != from1p &&
									(s.bones3P.weaponHand > 0) == drawing && (s.bones1P.weaponHand > 0) == drawing;
							}, 400), label + ": did not finish in the new POV with correct hand attachments")) return;
							log(label + " complete");
						}
					}
					return;
				}
				for (const std::string_view phase : { "control", "draw", "sheathe" }) {
					const auto label = std::format("{} {} {}", phase, start1p ? "1P" : "3P", g_locomotionMode ? "moving" : "standing");
					if (!setup(label)) continue;
					const auto drawMark = EventMark();
					if (!require(tap(false), label + ": native draw input rejected")) continue;
					if (phase == "draw") {
						if (!require(WaitForEvent("BeginWeaponDraw", 1500, drawMark), label + ": draw did not begin")) continue;
						if (!require(wait([](const StateSnapshot& s) {
							return s.weaponState == static_cast<int>(State::kDrawing) &&
								ClipsContainAny((s.isFirstPerson ? s.graph1P : s.graph3P).clips, { "_equip" });
						}, 300), label + ": active draw clip not observed")) continue;
						if (!require(switchPov(start1p, State::kDrawing, label), label + ": did not switch POV during draw")) continue;
					}
					if (!require(wait([](const StateSnapshot& s) { return s.weaponState == static_cast<int>(State::kDrawn); }, 2000),
						label + ": initial draw did not complete")) continue;
					if (phase == "sheathe") {
						if (!require(WaitForEvent("attackStop", 1800, drawMark), label + ": initial draw did not settle")) continue;
					}
					log(label + " before press");
					const auto sheatheMark = EventMark();
					if (!require(tap(false), label + ": native sheathe input rejected")) continue;
					if (phase == "sheathe") {
						t.Check(WaitForEvent("BeginWeaponSheathe", 1500, sheatheMark) && switchPov(start1p, State::kSheathing, label), label + ": did not switch POV during sheathe");
					}
					const bool sheathed = wait([](const StateSnapshot& s) {
						return s.weaponState == static_cast<int>(State::kSheathed) && s.bones3P.weaponHand == 0 && s.bones1P.weaponHand == 0;
					}, 2400);
					log(label + " after press");
					if (!require(sheathed, label + ": a single sheathe press did not stow the weapon in both POVs")) continue;
					t.CheckRenderedModels(CaptureState(), label + " sheathed");
					const auto redrawMark = EventMark();
					const bool redrew = tap(false) && WaitForEvent("weaponDraw", 2000, redrawMark) && wait([](const StateSnapshot& s) {
						return s.weaponState == static_cast<int>(State::kDrawn) && s.bones3P.weaponHand > 0 && s.bones1P.weaponHand > 0;
					}, 2000);
					t.Check(redrew, label + ": fresh draw failed after the sheathe");
					if (redrew) t.Check(wait([](const StateSnapshot& s) {
						return s.weaponState == static_cast<int>(State::kDrawn) &&
							!ClipsContainAny(s.graph3P.clips, { "_equip" }) &&
							(!s.isFirstPerson || !ClipsContainAny(s.graph1P.clips, { "_equip" }));
					}, 2000), label + ": redraw did not settle or a delayed sheathe fired");
					if (redrew) t.Check(!WaitForEvent("BeginWeaponSheathe", 50, redrawMark), label + ": an old sheathe fired during redraw");
				}
			};
			suite.push_back({ "57_native_2h_pov_sheathe", [native2hPov](TestContext& t) { native2hPov(t, false); } });
			suite.push_back({ "58_native_2h_pov_continuous", [native2hPov](TestContext& t) { native2hPov(t, true); } });

			suite.push_back({ "55_back_draw_recovery", [](TestContext& t) {
				auto suppressRestore = [](bool suppress) {
					RunOnGameThread([=]() mutable {
						SKSE::GetMessagingInterface()->Dispatch(GripSwitchIPC::kSuppressBackDrawRestore,
							&suppress, sizeof(suppress), GripSwitchIPC::kPluginName);
					});
				};
				SetSettings(false, false, false, true, false);
				EquipItemAndWait(kIronGreatsword, kBothHandsSlot);
				DrawAndWait(true);
				ToggleGrip();
				SettleMs(500);
				for (const bool missed : { false, true }) {
					DrawAndWait(false);
					SettleMs(400);
					const auto mark = EventMark();
					{
						struct RestoreCallbacks {
							decltype(suppressRestore)& set;
							~RestoreCallbacks() { set(false); }
						} restoreCallbacks{ suppressRestore };
						suppressRestore(missed);
						DrawAndWait(true);
						if (missed) {
							const auto before = CaptureState();
							const auto& graph = before.isFirstPerson ? before.graph1P : before.graph3P;
							t.Check(graph.mode == 0 && graph.rt == 5, "fault injection did not leave temporary 2H graph values");
						}
						SettleMs(missed ? 4500 : 1500);
					}
					const auto state = CaptureState();
					const auto events = GetEventsSnapshot();
					bool backDraw = false;
					for (auto i = mark; i < events.size(); ++i) {
						backDraw |= events[i].tag == "BeginWeaponDraw" && events[i].rt == 5;
					}
					const std::string label = missed ? "missing restore: " : "normal restore: ";
					t.Check(backDraw && state.weaponState == static_cast<int>(RE::WEAPON_STATE::kDrawn) &&
						state.modState.tracked == kIronGreatsword, label + "did not exercise a tracked standalone back-draw");
					const auto& graph = state.isFirstPerson ? state.graph1P : state.graph3P;
					t.Check(graph.mode == 1 && graph.rt == 1 && graph.re == 1,
						label + "drawn graph did not recover to one-handed grip");
				}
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
					    << ", \"le3\": " << s.graph3P.le
					    << ", \"mode3\": " << s.graph3P.mode << ", \"iState3\": " << s.graph3P.iState
					    << ", \"rt1\": " << s.graph1P.rt << ", \"re1\": " << s.graph1P.re << ", \"lt1\": " << s.graph1P.lt
					    << ", \"le1\": " << s.graph1P.le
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
			auto is3POnlyIedTest = [](const std::string& n) {
				return n.starts_with("45_ied") || n.starts_with("46_ied") ||
				       n.starts_with("47_ied") || n.starts_with("48_ied") ||
				       n.starts_with("49_ied") || n.starts_with("50_ied");
			};
			for (const auto& tc : baseSuite) {
				if (is3POnlyIedTest(tc.name)) {
					continue;
				}
				runnable.push_back({ tc.name + "_1p", tc.fn, false, true });
				if (tc.name == "57_native_2h_pov_sheathe" || tc.name == "58_native_2h_pov_continuous") {
					runnable.push_back({ tc.name + "_1p_moving", tc.fn, true, true });
				}
			}
			for (const auto& tc : baseSuite) {
				if (is3POnlyIedTest(tc.name) ||
					tc.name == "15_movement_walk_run_erratic" ||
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
		SKSE::log::info("GripSwitchTests dormant (no valid GRIPSWITCH_TEST_CFG)");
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
