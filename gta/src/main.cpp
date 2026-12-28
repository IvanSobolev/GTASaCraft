// GtaCraft.asi entry point (SkyCraft's main.cpp): creates the shared memory and hooks the game's
// frame. Load with an ASI loader (Silent's ASI Loader / CLEO); needs GTA San Andreas 1.0 US.
#include "Common.h"

// The test console (Control.cpp) is optional: without it the ASI still builds.
#if __has_include("Control.cpp")
#	include "Control.h"
#	define GTACRAFT_CONTROL 1
#endif
#include "CrashLog.h"
#include "Dig.h"
#include "Game.h"
#include "Input.h"
#include "Link.h"
#include "Render.h"

#include "plugin.h"
#include "CGame.h"
#include "CRenderer.h"
#include "CMirrors.h"
#include "CPlantMgr.h"

#include <cstdarg>
#include <cstdio>
#include <share.h>
#include <thread>

namespace gtacraft
{
	namespace
	{
		HMODULE ThisModule()
		{
			HMODULE module = nullptr;
			::GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(&ThisModule), &module);
			return module;
		}

		std::string IniPath()
		{
			return ModuleDir() + "\\GtaCraft.ini";
		}
	}

	State& St()
	{
		static State state;
		return state;
	}

	std::string ModuleDir()
	{
		char path[MAX_PATH]{};
		::GetModuleFileNameA(ThisModule(), path, MAX_PATH);
		std::string dir(path);
		const auto  slash = dir.find_last_of("\\/");
		return slash == std::string::npos ? std::string(".") : dir.substr(0, slash);
	}

	void Log(const char* a_fmt, ...)
	{
		static std::mutex lock;
		// Shared, so the log can be read (and copied) while GTA runs.
		static FILE* file = _fsopen((ModuleDir() + "\\GtaCraft.log").c_str(), "w", _SH_DENYNO);
		if (!file) {
			return;
		}
		char    text[1024];
		va_list args;
		va_start(args, a_fmt);
		std::vsnprintf(text, sizeof(text), a_fmt, args);
		va_end(args);
		SYSTEMTIME t;
		::GetLocalTime(&t);
		std::scoped_lock guard(lock);
		std::fprintf(file, "[%02d:%02d:%02d.%03d] %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, text);
		std::fflush(file);
	}

	int IniInt(const char* a_section, const char* a_key, int a_default)
	{
		return static_cast<int>(::GetPrivateProfileIntA(a_section, a_key, a_default, IniPath().c_str()));
	}

	float IniFloat(const char* a_section, const char* a_key, float a_default)
	{
		char value[64]{};
		::GetPrivateProfileStringA(a_section, a_key, "", value, sizeof(value), IniPath().c_str());
		return value[0] ? static_cast<float>(std::atof(value)) : a_default;
	}

	namespace
	{
		// CRenderer::RenderEverythingBarRoads, as called from RenderScene (0x53DFDD).
		void __cdecl RenderEverythingThenMinecraft()
		{
			CRenderer::RenderEverythingBarRoads();
			if (!CMirrors::bRenderingReflection) {
				Render::DrawWorld();
			} else {
				Render::DrawReflection();  // a mirror: only the player's own body
			}
		}

		// CRenderer::RenderFadingInEntities, as called from RenderScene (0x53E019).
		void __cdecl RenderFadingIn()
		{
			Dig::SetFadingPass(true);
			CRenderer::RenderFadingInEntities();
			Dig::SetFadingPass(false);
		}

		// CPlantMgr::Render, as called from RenderScene (0x53E103): after GTA's shadows and scorch
		// marks (drawn with a near plane of their own, put back by now) and its grass, the last of
		// what it lays over the ground before its water. What those and the fading pass drew over
		// holes is taken out again.
		void __cdecl RenderPlantsThenHoles()
		{
			CPlantMgr::Render();
			if (!CMirrors::bRenderingReflection) {
				Render::DrawWorld(true);
			}
		}
	}

	class GtaCraft
	{
	public:
		GtaCraft()
		{
			Log("GtaCraft starting (protocol v%u)", proto::kVersion);
			CrashLog::Install();
			// Early, while the 32-bit address space still has a free stretch for the mapping.
			Link::Get().Create();
			// Before GTA creates its Direct3D device: the depth buffer it asks for gets a stencil.
			Dig::InstallDepthStencil();

			plugin::Events::initRwEvent += [] {
				CrashLog::Install();  // again: something may have put its own in since
				Input::Install(RsGlobal.ps ? RsGlobal.ps->window : nullptr);
				Game::Start();
#ifdef GTACRAFT_CONTROL
				Control::Start();
#endif
				// Minecraft needs a heartbeat even while GTA's menu pauses the game, and to hold
				// its player meanwhile.
				std::thread([] {
					int lastState = -1;
					while (true) {
						Link::Get().Heartbeat();
						Game::Watchdog();
						// Where GTA is (logos, intro, menu, playing): a hang shows where it stopped.
						if (const int state = gGameState; state != lastState) {
							Log("GTA game state %d", state);
							lastState = state;
						}
						::Sleep(50);
					}
				}).detach();
			};
			plugin::Events::gameProcessEvent += [] {
				Game::Update();
#ifdef GTACRAFT_CONTROL
				Control::PumpGame();
#endif
			};
			// Minecraft's world right after GTA's buildings, peds and cars, before its water and
			// everything see-through (car windows, fading entities): those then blend over the blocks
			// and Steve as over GTA's own.
			plugin::patch::RedirectCall(0x53DFDD, reinterpret_cast<void*>(&RenderEverythingThenMinecraft));
			plugin::patch::RedirectCall(0x53E019, reinterpret_cast<void*>(&RenderFadingIn));
			plugin::patch::RedirectCall(0x53E103, reinterpret_cast<void*>(&RenderPlantsThenHoles));
			plugin::Events::drawingEvent += [] {
				Render::DrawOverlay();
				Game::DrawDebug();
#ifdef GTACRAFT_CONTROL
				Control::DrawToasts();
#endif
				Dig::ClearStencil(static_cast<IDirect3DDevice9*>(RwD3D9GetCurrentD3DDevice()));
			};
			plugin::Events::d3dLostEvent += [] { Render::OnDeviceLost(); };
		}
	} gtaCraft;
}
