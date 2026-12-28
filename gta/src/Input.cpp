#include "Input.h"

#include "Link.h"

#include "plugin.h"
#include "CPad.h"

namespace gtacraft::Input
{
	namespace
	{
		// Keyboard scan code (set 1, what DirectInput calls DIK_*; extended keys | 0x80) -> SDL
		// scancode / USB HID usage (what Minecraft uses). Same table as the Skyrim plugin's.
		constexpr auto kDikToSdl = [] {
			std::array<std::uint16_t, 256> t{};
			t[0x01] = 41;  // Esc
			for (int i = 0; i < 9; ++i) t[0x02 + i] = static_cast<std::uint16_t>(30 + i);  // 1-9
			t[0x0B] = 39;  // 0
			t[0x0C] = 45, t[0x0D] = 46, t[0x0E] = 42, t[0x0F] = 43;  // - = Backspace Tab
			t[0x10] = 20, t[0x11] = 26, t[0x12] = 8, t[0x13] = 21, t[0x14] = 23;  // Q W E R T
			t[0x15] = 28, t[0x16] = 24, t[0x17] = 12, t[0x18] = 18, t[0x19] = 19;  // Y U I O P
			t[0x1A] = 47, t[0x1B] = 48, t[0x1C] = 40, t[0x1D] = 224;               // [ ] Enter LCtrl
			t[0x1E] = 4, t[0x1F] = 22, t[0x20] = 7, t[0x21] = 9, t[0x22] = 10;     // A S D F G
			t[0x23] = 11, t[0x24] = 13, t[0x25] = 14, t[0x26] = 15;                // H J K L
			t[0x27] = 51, t[0x28] = 52, t[0x29] = 53, t[0x2A] = 225, t[0x2B] = 49;  // ; ' ` LShift backslash
			t[0x2C] = 29, t[0x2D] = 27, t[0x2E] = 6, t[0x2F] = 25, t[0x30] = 5;    // Z X C V B
			t[0x31] = 17, t[0x32] = 16, t[0x33] = 54, t[0x34] = 55, t[0x35] = 56;  // N M , . /
			t[0x36] = 229, t[0x37] = 85, t[0x38] = 226, t[0x39] = 44, t[0x3A] = 57;  // RShift KP* LAlt Space Caps
			for (int i = 0; i < 10; ++i) t[0x3B + i] = static_cast<std::uint16_t>(58 + i);  // F1-F10
			t[0x45] = 83, t[0x46] = 71;                                             // NumLock ScrollLock
			t[0x47] = 95, t[0x48] = 96, t[0x49] = 97, t[0x4A] = 86;                 // KP7 KP8 KP9 KP-
			t[0x4B] = 92, t[0x4C] = 93, t[0x4D] = 94, t[0x4E] = 87;                 // KP4 KP5 KP6 KP+
			t[0x4F] = 89, t[0x50] = 90, t[0x51] = 91, t[0x52] = 98, t[0x53] = 99;   // KP1 KP2 KP3 KP0 KP.
			t[0x56] = 100, t[0x57] = 68, t[0x58] = 69;                              // OEM102 F11 F12
			t[0x9C] = 88, t[0x9D] = 228, t[0xB5] = 84, t[0xB7] = 70, t[0xB8] = 230;  // KPEnter RCtrl KP/ PrtSc RAlt
			t[0xC5] = 72, t[0xC7] = 74, t[0xC8] = 82, t[0xC9] = 75, t[0xCB] = 80;  // Pause Home Up PgUp Left
			t[0xCD] = 79, t[0xCF] = 77, t[0xD0] = 81, t[0xD1] = 78, t[0xD2] = 73;  // Right End Down PgDn Insert
			t[0xD3] = 76, t[0xDB] = 227, t[0xDC] = 231, t[0xDD] = 101;             // Delete LWin RWin Menu
			return t;
		}();

		constexpr std::uint32_t kDikEscape = 0x01;  // GTA's pause menu (or closes an MC screen)
		constexpr std::uint32_t kDikO = 0x18;       // Minecraft's pause / options menu
		constexpr std::uint32_t kDikTab = 0x0F;     // GTA's action key: answers the phone
		constexpr std::uint32_t kDikF10 = 0x44;     // GtaCraft debug text
		constexpr std::uint32_t kDikF11 = 0x57;     // GtaCraft on/off: hand CJ back to GTA
		constexpr std::uint32_t kDikLShift = 0x2A, kDikRShift = 0x36;

		std::uint32_t vehicleKey = 0x22;  // G: get into a vehicle ([Input] iVehicleKey)

		WNDPROC originalProc = nullptr;
		float   lookDx = 0.0f, lookDy = 0.0f;
		bool    mcHeld[256]{};   // keys Minecraft has seen go down
		bool    gtaHeld[256]{};  // keys GTA has seen go down (their release must reach it too)
		bool    buttonsHeld[5]{};
		int     mouseYSign = -1;

		bool Routed()
		{
			const auto& st = St();
			return st.puppeting && !st.gtaMenuOpen && Link::Get().Valid();
		}

		// What a key message does. Returns true when GTA must not see it.
		bool OnKey(std::uint32_t a_dik, bool a_down)
		{
			auto&      st = St();
			auto&      link = Link::Get();
			const auto sdl = kDikToSdl[a_dik & 0xFF];
			if (!a_down) {
				const bool wasMc = mcHeld[a_dik];
				const bool wasGta = gtaHeld[a_dik];
				mcHeld[a_dik] = false;
				gtaHeld[a_dik] = false;
				if (wasMc && sdl) {
					link.PushInput(proto::kInKey, sdl, 0);
				}
				return !wasGta;
			}
			if (a_dik == kDikF10) {
				st.showDebug = !st.showDebug;
				return true;
			}
			if (a_dik == kDikF11) {
				st.enabled = !st.enabled;
				ReleaseAll();
				return true;
			}
			if (!Routed()) {
				if (a_dik == vehicleKey) {
					Log("vehicle key: GTA's (Minecraft isn't driving CJ%s)", st.gtaMenuOpen ? ", GTA's menu is open" : "");
				}
				gtaHeld[a_dik] = true;
				return false;
			}
			if (a_dik == vehicleKey && st.mcScreenOpen) {
				Log("vehicle key: Minecraft's (a screen of its own is open)");
			}
			if (!st.mcScreenOpen) {
				if (a_dik == kDikEscape || a_dik == kDikTab) {
					gtaHeld[a_dik] = true;
					return false;
				}
				if (a_dik == kDikO) {
					ReleaseAll();
					link.PushInput(proto::kInOpenMenu, 0);
					return true;
				}
				if (a_dik == vehicleKey) {
					// GTA's own: CJ gets into the nearest vehicle (Shift: as a passenger).
					const bool shift = mcHeld[kDikLShift] || mcHeld[kDikRShift];
					st.vehicleRequest = shift ? 2 : 1;
					return true;
				}
			}
			if (sdl) {
				mcHeld[a_dik] = true;
				link.PushInput(proto::kInKey, sdl, 1);
			}
			return true;
		}

		LRESULT CALLBACK WndProc(HWND a_hwnd, UINT a_msg, WPARAM a_wparam, LPARAM a_lparam)
		{
			switch (a_msg) {
			case WM_KEYDOWN:
			case WM_SYSKEYDOWN:
			case WM_KEYUP:
			case WM_SYSKEYUP:
				{
					const bool down = a_msg == WM_KEYDOWN || a_msg == WM_SYSKEYDOWN;
					const bool repeat = down && (a_lparam & (1 << 30));
					std::uint32_t dik = (a_lparam >> 16) & 0x7F;
					if (a_lparam & (1 << 24)) {
						dik |= 0x80;
					}
					if (repeat) {
						// Held keys: Minecraft repeats on its own; text repeats come as WM_CHAR.
						if (mcHeld[dik]) {
							return 0;
						}
						break;
					}
					const bool swallow = OnKey(dik, down);
					// Alt-combinations (Alt+Tab, Alt+F4) stay Windows' too.
					if (swallow && !(a_msg == WM_SYSKEYDOWN || a_msg == WM_SYSKEYUP)) {
						return 0;
					}
					break;
				}
			case WM_CHAR:
				if (Routed()) {
					if (St().mcScreenOpen) {
						// GTA's window is ANSI: WM_CHAR carries a byte in the system code page.
						const char  ansi = static_cast<char>(a_wparam & 0xFF);
						wchar_t     wide = 0;
						if (a_wparam < 0x80) {
							wide = static_cast<wchar_t>(a_wparam);
						} else {
							::MultiByteToWideChar(CP_ACP, 0, &ansi, 1, &wide, 1);
						}
						if (wide >= 0x20 && wide != 0x7F) {
							Link::Get().PushInput(proto::kInText, 0, static_cast<std::int32_t>(wide));
						}
					}
					return 0;
				}
				break;
			case WM_KILLFOCUS:
			case WM_ACTIVATEAPP:
				if (a_msg == WM_KILLFOCUS || !a_wparam) {
					ReleaseAll();
				}
				break;
			default:
				break;
			}
			return ::CallWindowProcA(originalProc, a_hwnd, a_msg, a_wparam, a_lparam);
		}
	}

	void Install(HWND a_window)
	{
		if (!a_window || originalProc) {
			return;
		}
		// CPad's mouse Y is DirectInput's lY negated (up positive); Minecraft wants down positive.
		mouseYSign = IniInt("Input", "bInvertMouseY", 0) ? 1 : -1;
		vehicleKey = static_cast<std::uint32_t>(IniInt("Input", "iVehicleKey", 0x22)) & 0xFF;
		originalProc = reinterpret_cast<WNDPROC>(::SetWindowLongPtrA(a_window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&WndProc)));
		Log("input: window procedure hooked (%p)", a_window);
	}

	void PerFrame()
	{
		auto&       st = St();
		auto&       link = Link::Get();
		const auto& mouse = CPad::NewMouseControllerState;
		const float dx = mouse.x;
		const float dy = mouse.y * static_cast<float>(mouseYSign);
		const bool  routed = Routed();

		if (routed) {
			if (st.mcScreenOpen) {
				const int x = std::clamp(st.cursorX + static_cast<int>(std::lround(dx)), 0, std::max(st.viewportW - 1, 0));
				const int y = std::clamp(st.cursorY + static_cast<int>(std::lround(dy)), 0, std::max(st.viewportH - 1, 0));
				if (x != st.cursorX || y != st.cursorY) {
					st.cursorX = x;
					st.cursorY = y;
					link.PushInput(proto::kInCursor, 0, x, y);
				}
			} else {
				lookDx += dx;
				lookDy += dy;
			}
		}

		// SDL buttons: 1 left, 2 middle, 3 right, 4 and 5 the side buttons.
		const bool               now[5] = { mouse.lmb != 0, mouse.mmb != 0, mouse.rmb != 0, mouse.bmx1 != 0, mouse.bmx2 != 0 };
		static constexpr std::uint16_t kSdl[5] = { 1, 2, 3, 4, 5 };
		for (int i = 0; i < 5; ++i) {
			if (now[i] == buttonsHeld[i]) {
				continue;
			}
			if (now[i] && !routed) {
				continue;  // pressed while GTA had the mouse: not Minecraft's
			}
			buttonsHeld[i] = now[i];
			link.PushInput(proto::kInMouseButton, kSdl[i], now[i] ? 1 : 0);
		}
		if (routed && (mouse.wheelUp || mouse.wheelDown)) {
			link.PushInput(proto::kInScroll, 0, mouse.wheelUp ? 120 : -120);
		}
	}

	void ConsumeLook(float& a_dx, float& a_dy)
	{
		a_dx = lookDx;
		a_dy = lookDy;
		lookDx = lookDy = 0.0f;
	}

	void ReleaseAll()
	{
		std::fill(std::begin(mcHeld), std::end(mcHeld), false);
		std::fill(std::begin(buttonsHeld), std::end(buttonsHeld), false);
		lookDx = lookDy = 0.0f;
		Link::Get().PushInput(proto::kInReleaseAll, 0);
	}

	void InjectLook(float a_dx, float a_dy)
	{
		if (Routed() && !St().mcScreenOpen) {
			lookDx += a_dx;
			lookDy += a_dy;
		}
	}

	bool InjectButton(int a_sdlButton, bool a_down)
	{
		if (!Routed()) {
			return false;
		}
		Link::Get().PushInput(proto::kInMouseButton, static_cast<std::uint16_t>(a_sdlButton), a_down ? 1 : 0);
		return true;
	}
}
