// Minecraft's blocks throw shadows on GTA's world (SkyCraft's WorldRender.cpp's block shadows from the
// sun's shadow map, and its contact shadows where the blocks meet Skyrim's world). GTA has no shadow
// maps (its buildings are prelit); what it has are the soft shadows it projects onto the ground
// under peds, cars and poles. Each box of Minecraft's solid blocks near the player gets two of
// those: its footprint pushed away from the sun by its height, as dark as GTA's own shadows are at
// this hour (none at night or indoors), and a fainter one hugging its foot whatever the hour.
#pragma once

#include "Common.h"

namespace gtacraft::BlockShadows
{
	// Game thread, every frame after CGame::Process (GTA draws what was stored this frame).
	// a_active: Minecraft's blocks are there (its player is in the world).
	void Update(bool a_active);
}
