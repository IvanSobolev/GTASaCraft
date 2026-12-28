// Drawing Minecraft inside GTA's frame with GTA's own Direct3D 9 device.
//
// Overlay (SkyCraft's Overlay.cpp): Minecraft's hand, HUD and screens, which Minecraft renders into
// the shared overlay slots, drawn over everything.
// World (SkyCraft's WorldRender.cpp, much reduced): the block meshes Minecraft ships through the
// render ring, drawn in GTA's 3D pass so GTA's depth buffer hides them behind walls, plus the
// outline of the targeted block, the player's Minecraft body (posed by Steve.cpp), everything else
// Minecraft's entity renderers draw near its camera (proto::kRenScene: mobs, other players, chests
// and other block entities, particles) and its light things (proto::WorldEntities: arrows,
// tridents, dropped items and blocks, cracks, shadows under mobs). Block lights go to
// BlockLights.cpp (GTA's own lights).
#pragma once

#include "Common.h"

namespace gtacraft::Render
{
	// Once per frame (game thread): read the render ring.
	void Pump();
	// Inside GTA's 3D pass, right after its buildings, peds and cars and before its water and
	// see-through things (main.cpp).
	// a_afterFading: again after GTA's pass over what fades in, only if that drew over holes.
	void DrawWorld(bool a_afterFading = false);
	// Into a mirror's reflection (GTA's RenderScene again, with the mirror's camera): only the
	// player's body, so the player sees themselves.
	void DrawReflection();
	// After GTA's 2D pass.
	void DrawOverlay();
	void OnDeviceLost();
	// Drop every block mesh (Minecraft (re)connected; it sends them all again).
	void ClearWorld();

	// The player as Minecraft draws it: batches over a triangle list of Minecraft vertices.
	struct EntityMesh
	{
		std::vector<proto::RenBatch>  batches;
		std::vector<proto::RenVertex> verts;
	};
	// This frame's third-person model, relative to the feet (no batches: first person).
	const EntityMesh& Avatar();
	// The latest standing snapshot (proto::kRenRagdoll): feet at the origin, facing +Z, each batch
	// one body part (flags bits 8-11: proto::RagdollPart). Kept when Minecraft goes away.
	const EntityMesh& Body();
	// Inside DrawWorld only: a_mesh with its vertices at a_xyz (GTA world, 3 floats each). A
	// brightness of 0-1 lights it evenly; below 0 uses the vertices' Minecraft light levels.
	void DrawEntity(const EntityMesh& a_mesh, const float* a_xyz, float a_brightness);
}
