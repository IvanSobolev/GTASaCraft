// The Minecraft player in another dimension (the Nether, the End): no SKSE counterpart.
//
// Minecraft's other dimensions have the same coordinates as GTA's map, so the map is hidden around
// the player while it's away: GTA's buildings and map objects are made invisible and non-solid
// (flags, not removed: GTA may stream them out and in meanwhile), its peds and traffic are cleared
// and stop coming, and its sky, sun, clouds and sea give way to the dimension's own colours. What's
// left is Minecraft's blocks, drawn as everywhere, whose solid ones are GTA collision (DigPhysics.cpp),
// so CJ's vehicles drive on netherrack and the stand-ins of Minecraft's monsters (Mobs.cpp) can be
// shot and run over. Vehicles take Minecraft's portals too: GTA sees portal blocks among
// Minecraft's lights and sends the player through (proto::kInEnterPortal).
#pragma once

#include "Common.h"

class CPlayerPed;

namespace gtacraft::Away
{
	void Install();  // GTA's sea, clouds and sun skip themselves while away
	// Main thread, once a frame: the Minecraft player's dimension (proto::McDimension) and feet. A
	// change hides or brings back GTA's world and takes CJ's vehicle along to Minecraft's player
	// (held there until Minecraft's blocks under it are collision). True on a change.
	bool Update(CPlayerPed* a_player, std::uint32_t a_dimension, const Vec3* a_mcFeet, float a_delta);
	bool Active();  // GTA's world is hidden (any thread)
	// proto::kEvGroundQuery: GTA's ground (or sea) at that Minecraft block column, answered as
	// proto::kInGround. Main thread.
	void GroundQuery(std::int32_t a_x, std::int32_t a_z);
}
