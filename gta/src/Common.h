// GtaCraft: the GTA San Andreas side of GTASaCraft. GTA plays the part the SKSE plugin plays for
// Skyrim: it owns the world, the camera and the peds, and Minecraft (the Fabric mod, unchanged)
// owns the player. See docs/DESIGN.md; SkyCraft's (github.com/chasmlol/SkyCraft, skse/src) counterpart of each file is named at its top.
#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "gtasacraft_protocol.h"

namespace gtacraft
{
	namespace proto = gtasacraft::proto;

	// GTA units are metres and Minecraft blocks are metres too: 1 GTA unit == 1 block.
	// GTA is Z-up with +Y north; Minecraft is Y-up with -Z north (same as Skyrim's mapping).
	struct Vec3
	{
		double x{ 0 }, y{ 0 }, z{ 0 };
	};

	inline Vec3 GtaToMc(double a_x, double a_y, double a_z) { return { a_x, a_z, -a_y }; }
	inline Vec3 McToGta(double a_x, double a_y, double a_z) { return { a_x, -a_z, a_y }; }

	// Minecraft yaw (degrees, 0 = facing +Z/south, turning right increases it) <-> GTA heading
	// (radians, 0 = facing +Y/north, counter-clockwise). Both describe forward = (-sin, cos) in
	// their own (x, forward-axis) plane, and MC +Z is GTA -Y, so heading = pi - yaw.
	inline float McYawToHeading(float a_yawDeg)
	{
		float h = 3.14159265f - a_yawDeg * (3.14159265f / 180.0f);
		h = std::fmod(h, 6.2831853f);
		if (h > 3.14159265f) h -= 6.2831853f;
		if (h < -3.14159265f) h += 6.2831853f;
		return h;
	}
	inline float HeadingToMcYaw(float a_heading)
	{
		float y = 180.0f - a_heading * (180.0f / 3.14159265f);
		y = std::fmod(y, 360.0f);
		return y < 0.0f ? y + 360.0f : y;
	}

	// State shared between the per-frame update, the window procedure and the renderers. All of
	// those run on GTA's main thread.
	struct State
	{
		bool  puppeting{ false };          // Minecraft drives CJ and the camera
		bool  mcInWorld{ false };
		bool  mcScreenOpen{ false };       // an MC screen (inventory, chat, ...) is up
		bool  gtaMenuOpen{ false };        // GTA's pause menu owns input
		bool  enabled{ true };             // F11: hand everything back to GTA
		bool  showDebug{ false };          // F10
		float yaw{ 0.0f }, pitch{ 0.0f };  // authoritative look (MC degrees)
		bool  lookInitialized{ false };
		float sensitivity{ 0.5f };
		int   viewportW{ 1920 }, viewportH{ 1080 };
		int   cursorX{ 960 }, cursorY{ 540 };
		int   mcGuiScale{ 0 };
		bool  mcCrosshair{ false };
		std::uint32_t worldId{ 0 };
		float dayLight{ 1.0f };            // 0..1, for block lighting: how bright skyTint is
		float skyTint[3]{ 1.0f, 1.0f, 1.0f };  // GTA's sky light this frame (RGB, 1 = a clear noon): on Minecraft's sky light
		// Away from GTA's world (Away.cpp): Minecraft's blocks lit as Minecraft lights them in that
		// dimension (its ambient light and gamma curve), GTA's sky having no say. < 0: GTA's lighting.
		float mcAmbient{ -1.0f };
		int   vehicleRequest{ 0 };         // the vehicle key: 1 drive, 2 ride as a passenger
		bool  hudOnly{ false };           // GTA plays CJ (a vehicle, the phone) under Minecraft's HUD
		bool  mcSneaking{ false };        // Minecraft's player crouches (while it drives CJ)
	};
	State& St();

	void Log(const char* a_fmt, ...);
	std::string ModuleDir();
	int  IniInt(const char* a_section, const char* a_key, int a_default);
	float IniFloat(const char* a_section, const char* a_key, float a_default);
}
