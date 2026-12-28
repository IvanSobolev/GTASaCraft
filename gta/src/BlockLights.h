// Minecraft's light-emitting blocks (torches, lava, glowstone, ...) as GTA lights
// (SkyCraft's BlockLights.cpp). Minecraft's blocks already carry Minecraft's block light in their
// vertices; these light what GTA draws around them: a point light for peds, cars and objects (GTA's
// buildings are prelit and take no dynamic light) and a glow on GTA's ground, the way GTA's fires
// light their surroundings.
#pragma once

#include "Common.h"

class CVector;

namespace gtacraft::BlockLights
{
	// proto::kRenLights (main thread, Render::Pump).
	void OnLights(const std::uint8_t* a_data, std::uint32_t a_bytes);
	void Clear();
	// What a Minecraft block does to whoever stands in it (proto::BlockHazard: lava, fire, magma),
	// from the light-emitting blocks Minecraft sent. Minecraft block coords.
	std::uint8_t HazardAt(std::int32_t a_x, std::int32_t a_y, std::int32_t a_z);
	bool         AnyHazards();
	// One of our point lights (GTA's CPointLights has them among its own this frame).
	bool IsOurs(const CVector& a_pos);
	// Game thread, after CGame::Process, every frame (GTA's point lights last one frame). a_player:
	// Minecraft coords, null when Minecraft isn't in the world. a_dayLight 0-1.
	void Update(const Vec3* a_player, float a_delta, float a_dayLight);
}
