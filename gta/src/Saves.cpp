#include "Saves.h"
#include "Combat.h"
#include "PathAvoid.h"

#include "safetyhook.hpp"

#include "plugin.h"
#include "CGenericGameStorage.h"
#include "CMenuManager.h"
#include "CTimer.h"

#include <ctime>

namespace gtacraft::Saves
{
	namespace
	{
		safetyhook::InlineHook saveHook, loadHook, restartHook;

		std::atomic<std::uint32_t> loadToken{ 0 }, saveToken{ 0 };
		std::atomic<std::int32_t>  loadSlot{ 0 }, saveSlot{ 0 };

		// GTA (re)starts its game in CGame::InitialiseWhenRestarting, loading a save there if one was
		// picked, or at boot. The first frame of play after that says which it was.
		bool                      starting = true;
		std::atomic<std::int32_t> loadedSlot{ -1 };  // GenericLoad succeeded for this slot; -1: none

		// Unlike earlier runs' tokens (Minecraft remembers the last ones it handled across runs).
		std::uint32_t NextToken()
		{
			static std::uint32_t next = static_cast<std::uint32_t>(std::time(nullptr)) * 2654435761u ^ ::GetTickCount();
			if (++next == 0) {
				++next;
			}
			return next;
		}

		// "...\GTASAsf3.b" -> 3: the number in the file name. Other names (save mods) get a stable
		// number of their own, clear of GTA's 1..8; nothing usable: the slot picked in the menu.
		std::int32_t SlotOf(const char* a_path)
		{
			if (a_path && *a_path) {
				const char* name = a_path;
				for (const char* p = a_path; *p; ++p) {
					if (*p == '\\' || *p == '/') {
						name = p + 1;
					}
				}
				std::int32_t number = -1, run = -1;  // the last run of digits
				for (const char* p = name;; ++p) {
					if (*p >= '0' && *p <= '9') {
						run = std::min((run < 0 ? 0 : run) * 10 + (*p - '0'), 100000);
					} else {
						number = run >= 0 ? run : number;
						run = -1;
						if (!*p) {
							break;
						}
					}
				}
				if (number > 0) {
					return number;
				}
				if (*name) {
					std::uint32_t h = 2166136261u;
					for (const char* p = name; *p; ++p) {
						h = (h ^ static_cast<std::uint8_t>(*p | 0x20)) * 16777619u;
					}
					return 1000 + static_cast<std::int32_t>(h % 1000000u);
				}
			}
			return FrontEndMenuManager.m_nSelectedSaveGame + 1;
		}

		bool __cdecl GenericSave(int a_unused)
		{
			Combat::AroundSave(true);
			PathAvoid::AroundSave(true);
			const bool ok = saveHook.ccall<bool>(a_unused);
			Combat::AroundSave(false);
			const char* path = CGenericGameStorage::ms_ValidSaveName;
			const std::int32_t slot = SlotOf(path);
			Log("GTA saved \"%s\" (slot %d)%s", path, slot, ok ? "; Minecraft keeps its world as this save's" : " - FAILED");
			if (ok) {
				saveSlot = slot;
				saveToken = NextToken();
			}
			return ok;
		}

		bool __cdecl GenericLoad(bool* a_variablesLoaded)
		{
			const char* path = CGenericGameStorage::ms_LoadFileNameWithPath;
			const std::int32_t slot = SlotOf(path);
			const bool ok = loadHook.ccall<bool>(a_variablesLoaded);
			Log("GTA loads \"%s\" (slot %d)%s", path, slot, ok ? "" : " - FAILED");
			if (ok) {
				loadedSlot = slot;
			}
			return ok;
		}

		void __cdecl ShutDownForRestart()
		{
			restartHook.ccall<void>();
			starting = true;
		}
	}

	void Install()
	{
		saveHook = safetyhook::create_inline(reinterpret_cast<void*>(0x5D13E0), reinterpret_cast<void*>(&GenericSave));
		loadHook = safetyhook::create_inline(reinterpret_cast<void*>(0x5D17B0), reinterpret_cast<void*>(&GenericLoad));
		restartHook = safetyhook::create_inline(reinterpret_cast<void*>(0x53C550), reinterpret_cast<void*>(&ShutDownForRestart));
	}

	void Update(bool a_playing)
	{
		if (!starting || !a_playing) {
			return;
		}
		starting = false;
		const std::int32_t slot = loadedSlot.exchange(-1);
		if (slot > 0) {
			Log("playing save slot %d: Minecraft puts back its world from that save", slot);
			loadSlot = slot;
		} else {
			Log("playing a new game: Minecraft starts a fresh world");
			loadSlot = 0;
		}
		loadToken = NextToken();
	}

	namespace
	{
		constexpr float kHoldMaxSeconds = 45.0f;  // Minecraft never got there: play on anyway
		std::uint32_t   heldFor = 0;               // the load token we waited for to the end
		bool            pausing = false;           // we set CTimer::m_CodePause
		float           holdTime = 0.0f;

		void Release()
		{
			if (std::exchange(pausing, false)) {
				CTimer::m_CodePause = false;
			}
			holdTime = 0.0f;
		}
	}

	bool Hold(bool a_mcAlive, std::uint32_t a_loadAck, bool a_arrived, float a_delta)
	{
		const std::uint32_t token = loadToken;
		if (token == 0 || token == heldFor || !a_mcAlive) {
			Release();
			return false;
		}
		holdTime += a_delta;
		if ((a_loadAck == token && a_arrived) || holdTime > kHoldMaxSeconds) {
			Log(a_loadAck == token ? "Minecraft's world is back (%.1f s): GTA plays on" : "Minecraft's world took over %.0f s: GTA plays on without it", holdTime);
			heldFor = token;
			Release();
			return false;
		}
		if (!pausing) {
			Log("GTA waits for Minecraft to open the world of this save");
			pausing = true;
		}
		CTimer::m_CodePause = true;
		return true;
	}

	bool Holding()
	{
		return pausing;
	}

	void Fill(proto::SkyState& a_sky)
	{
		a_sky.loadSlot = loadSlot;
		a_sky.loadToken = loadToken;
		a_sky.saveSlot = saveSlot;
		a_sky.saveToken = saveToken;
	}
}
