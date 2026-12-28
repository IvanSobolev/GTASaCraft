// GTA's peds and traffic route around Minecraft's blocks (SkyCraft's PathAvoid.cpp). Skyrim's
// pathfinder takes avoid spheres per request; GTA's cars and wandering peds follow its path nodes,
// so the nodes under Minecraft's blocks are switched off the way mission scripts close a road
// (SWITCH_ROADS_OFF, SWITCH_PED_ROADS_OFF): no car is routed and no ped wanders through them. They
// go back to how the map has them (..._BACK_TO_ORIGINAL) when the blocks go, and around GTA's saves,
// so a save never keeps them closed (a mission's own closure in the same spot opens with them).
// Peds that bump into the blocks anyway stop at them: they're GTA collision (DigPhysics.cpp).
#pragma once

#include "Common.h"

namespace gtacraft::PathAvoid
{
	// Main thread, every frame. a_active: Minecraft's blocks are GTA collision now.
	void Update(bool a_active);
	// Around GTA's save (Saves.cpp): everything open while it writes.
	void AroundSave(bool a_before);
}
