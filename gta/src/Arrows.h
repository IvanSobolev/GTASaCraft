// Minecraft arrows stuck in GTA's peds and vehicles (SkyCraft's WorldRender.cpp's StickArrow and
// BuildStuckArrows). Minecraft removes an arrow that hits a creature and tells us where it went in
// (proto::kEvArrowStuck); it's pinned to the bone of the ped its path passes closest to, or to the
// vehicle's body where the path meets it, so it follows the animation, the ragdoll or the car.
#pragma once

#include "Common.h"

class CPlayerPed;

namespace gtacraft::Arrows
{
	// Game thread: Minecraft's event (formId: a ped's or vehicle stand-in's actor id, Combat.h).
	void Stick(const proto::McEvent& a_event);

	struct Placed
	{
		float pos[3];  // MC coords: the arrow model's origin
		float dir[3];  // MC axes, unit: the way it flew
	};
	// Where every stuck arrow is now (in GTA's 3D pass, after its bones were posed). Arrows whose
	// ped or vehicle is gone are dropped.
	void Collect(std::vector<Placed>& a_out);
	void Clear();

	// Every frame: Minecraft's arrows in flight (proto::kWeArrow) as GTA's bullets. What GTA has
	// no Minecraft stand-in for (a mission's bottles and targets, glass) is hit along each arrow's
	// path with GTA's own bullet impact (CWeapon::DoBulletImpact): it breaks, and the script that
	// counts it sees it shot.
	void Fly(CPlayerPed* a_player);
	// Minecraft's hit on a vehicle (kEvHitActor) was an arrow Stick already put through GTA's
	// bullet impact (its tyres, its petrol tank, where it struck): not damaged a second time.
	bool TakeVehicleImpact(int a_vehicleHandle);
}
