// GTA's world as a roof over Minecraft's sky light. GTA's ground, bridges and buildings aren't
// blocks, so in the mirror world Minecraft sees open sky through them: everything dug under GTA's
// ground has sky light 15 and was lit like the street (a mine at night glowing as if moonlit, GTA's
// streetlamps shining through the ground into it). Here each Minecraft column asks GTA's own
// collision (a vertical line, buildings only, Minecraft's block bodies and dug blocks left out, the
// way GTA's peds see them) how high its world stands over it; a block under that loses its sky
// light, fading in over a few blocks from the nearest open column the way Minecraft's sky light
// spreads into a tunnel from a shaft. Main thread.
#pragma once

#include "Common.h"

namespace gtacraft::SkyRoof
{
	// Every frame (game thread, after CGame::Process): re-asks GTA about columns near the player
	// (streaming, digging). a_player: Minecraft coords, null when Minecraft isn't in the world.
	void Update(const Vec3* a_player);
	// The most sky light (0-15) Minecraft block cell (x, y, z) can have under GTA's world; 15 where
	// GTA doesn't roof it (or isn't asked: away from GTA's world, far from the player).
	int Cap(std::int32_t a_x, std::int32_t a_y, std::int32_t a_z);
	// Can anything in section (sx, sy, sz) be roofed? False: Cap is 15 for all of it (cheap check).
	bool MayRoof(std::int32_t a_sx, std::int32_t a_sy, std::int32_t a_sz);
	// What GTA said about the columns of a section may have changed (it was dug): asked again.
	void Invalidate(std::int32_t a_sx, std::int32_t a_sz);
	// Section columns (sx, sz) whose roof changed since the last call: their blocks are lit again.
	void TakeChanged(std::vector<std::pair<std::int32_t, std::int32_t>>& a_out);
	void Clear();
}
