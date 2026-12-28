// Fighting GTA's peds with Minecraft (SkyCraft's Combat.cpp, much reduced).
//
// Peds near the player are published in the actor table; Minecraft spawns an invisible, hittable
// proxy for each, so every Minecraft weapon works on them with Minecraft's own damage rules (and
// its monsters go after them). Its hits come back as events and go through GTA's own damage event,
// so peds flinch, die, flee, fight back and draw the police. Vehicles are published too, as a row
// of boxes along each body: arrows stop at them and stick in them (Arrows.h), and hits damage them.
// So are the objects near CJ that GTA lets break or fall over: hits go through GTA's own object
// damage and knock them about. Damage GTA does to CJ goes to Minecraft (whose health is the real one).
#pragma once

#include "Common.h"

class CObject;
class CPlayerPed;

namespace gtacraft::Combat
{
	// Actor table ids: a ped's GTA handle, or for a vehicle (proto::kActorVehicle) this bit with
	// its handle << 3 and which of its boxes it is (a car is a row of square stand-ins).
	constexpr std::uint32_t kVehicleTag = 0x40000000u;
	inline bool IsVehicleId(std::uint32_t a_id) { return (a_id & kVehicleTag) != 0; }
	inline int VehicleHandle(std::uint32_t a_id) { return static_cast<int>((a_id & ~kVehicleTag) >> 3); }
	// ...or for an object that breaks or gets knocked over (bins, fences, lamp posts; also
	// proto::kActorVehicle: not a person), this bit with its handle.
	constexpr std::uint32_t kObjectTag = 0x20000000u;
	inline bool IsObjectId(std::uint32_t a_id) { return (a_id & (kVehicleTag | kObjectTag)) == kObjectTag; }
	inline int ObjectHandle(std::uint32_t a_id) { return static_cast<int>(a_id & ~kObjectTag); }

	// An object Minecraft has a hittable stand-in for (published in the actor table).
	bool HasStandIn(const CObject* a_object);

	// Hooks GTA killing a blown-up car's occupants, so CJ's death there is Minecraft's to decide.
	void Install();
	// a_mcHealth: Minecraft's player is in the world, so its health is the real one (whoever drives
	// CJ). a_puppet: Minecraft drives CJ this frame. a_mcDead: the Minecraft player is dead.
	void PerFrame(CPlayerPed* a_player, bool a_mcHealth, bool a_puppet, bool a_mcDead, float a_delta);
	// Damage GTA does to CJ for this long isn't passed on: we're moving him ourselves (teleports),
	// and GTA takes a big drop to the ground (an interior exit) as a fall.
	void IgnoreHurt(DWORD a_ms);
	// Minecraft's sprinting, running and swimming train CJ's stamina, fat and lung capacity the way
	// his own would (GTA's stat updates). a_mcFlags: proto::McFlags. Every frame Minecraft drives CJ.
	void TrainBody(CPlayerPed* a_player, std::uint32_t a_mcFlags);
	// Around GTA's save: CJ's real health in the file, and GTA filling it up isn't taken as a hit.
	void AroundSave(bool a_before);
}
