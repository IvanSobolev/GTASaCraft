// Digging into GTA's world (SkyCraft's Dig.h). Minecraft decides what's dug (the Minecraft world keeps
// a set of dug blocks, sent here per section as proto::kRenDug); in a dug block GTA's own geometry
// is gone: not drawn (DigMesh.cpp), not in the collision Minecraft sees (Collision.cpp), and not
// under GTA's peds and cars (DigPhysics.cpp). Minecraft's solid blocks (proto::kRenSolids) become
// GTA collision, so peds and cars stand on and bump into them (DigPhysics.cpp).
#pragma once

#include "Clip.h"

struct IDirect3DDevice9;

namespace gtacraft::Dig
{
	// ---- the dug blocks (Minecraft block coords) ----------------------------------------------
	// Render messages (main thread, Render::Pump).
	void OnDug(const std::uint8_t* a_data, std::uint32_t a_bytes);
	void OnSolids(const std::uint8_t* a_data, std::uint32_t a_bytes);
	// Minecraft is sending everything again (it reconnected, or changed world).
	void Clear();
	// GTA's current world (State::worldId); anything dug in another world is dropped.
	void SetWorld(std::uint32_t a_worldId);
	bool Any();  // any thread: anything dug at all (cheap)
	bool IsDug(std::int32_t a_x, std::int32_t a_y, std::int32_t a_z);  // any thread
	// Dug blocks whose cube overlaps [a_lo, a_hi] (Minecraft coords). Any thread.
	void Collect(const float a_lo[3], const float a_hi[3], std::vector<Clip::Cube>& a_out);
	// Blocks dug (or no longer dug) since the last call. Main thread.
	void TakeChanged(std::vector<Clip::Cube>& a_out);
	std::uint64_t Generation();  // changes whenever the dug blocks do

	// Minecraft's blocks with a collision shape. Main thread.
	bool SolidAt(std::int32_t a_x, std::int32_t a_y, std::int32_t a_z);
	// One of them that can't be broken (bedrock, barriers): a train stops before it. Main thread.
	bool HardAt(std::int32_t a_x, std::int32_t a_y, std::int32_t a_z);
	unsigned SolidSections();  // how many sections have Minecraft blocks (diagnostics)
	// GTA's ground seldom lies exactly on a block's top: a hair above it (a few centimetres to a few
	// tenths) it would be left hanging over the hole, a film that only digs from above. What lies
	// this far over a dug block goes with it (drawn, collision, physics), as in Skyrim's meshes.
	inline constexpr float kReachUp = 0.3f;  // blocks
	// Is (x, y, z) (Minecraft, fractional) in a dug block, or that little way above one? Only dug
	// blocks that held GTA ground count (HadGround).
	bool IsDugAt(float a_x, float a_y, float a_z);
	// Which blocks of a region hold diggable GTA geometry or lie under the land (Collision's
	// voxels, before anything is dug out): a block Minecraft dug elsewhere (an explosion's air,
	// next to a wall) has nothing of GTA's to take away, and GTA's walls there stay. bits: 512, bit
	// x + 8z + 64y. Any thread.
	void NoteGroundBlocks(int a_rx, int a_ry, int a_rz, const std::array<std::uint64_t, 8>& a_bits);
	bool HadGround(std::int32_t a_x, std::int32_t a_y, std::int32_t a_z);  // regions not seen yet: true
	std::uint64_t GroundGeneration();  // changes whenever what HadGround says does

	// ---- what can be dug ----------------------------------------------------------------------
	// The Minecraft block (proto::DigMaterial) a GTA surface (eSurfaceType) digs into.
	std::uint8_t MaterialFor(std::uint8_t a_surface);
	// Natural ground (grass, dirt, sand, rock...): the land, with dirt and stone under it.
	bool IsLand(std::uint8_t a_surface);
	// The land, roads and pavements: what can be dug. Buildings, walls and props stay (as in
	// Skyrim, where only ground, rocks and trees dig).
	bool IsGround(std::uint8_t a_surface);
	// The world's buildings near the player whose collision can be dug (main thread, from
	// Collision's gather). Only their contacts inside dug blocks are dropped.
	void SetDiggableModels(std::vector<const void*>&& a_colModels);
	// One of the invisible buildings that carry Minecraft's blocks (DigPhysics.cpp).
	bool IsBlockBody(const void* a_entity);
	void NoteSolidsChanged(std::int32_t a_sx, std::int32_t a_sy, std::int32_t a_sz);
	// Those buildings' boxes (GTA world coords), and a number that changes whenever they do.
	struct BlockBox
	{
		float lo[3], hi[3];
	};
	void          CollectBlockBoxes(std::vector<BlockBox>& a_out);
	std::uint64_t BlockBodiesGeneration();
	void ClearBlockBodies();

	// ---- light on Minecraft's blocks as GTA collision -----------------------------------------
	// GTA lights a ped by the surface it stands on (tColLighting: a day and a night level, 0-15,
	// baked into each collision triangle). The blocks' boxes get the light of the GTA ground that
	// was there, dimmed by Minecraft's sky light on the block's top and raised by its block light,
	// so a ped in an open pit looks as it did on the street, and darker in a tunnel. Main thread.
	// GTA ground (an upward triangle of the land, Minecraft coords) over the columns of a region.
	void NoteGroundLight(const float a_lo[3], const float a_hi[3], const float a_regionLo[3], const float a_regionHi[3], std::uint8_t a_lighting);
	bool GroundLightAt(std::int32_t a_x, std::int32_t a_z, std::uint8_t& a_lighting);  // false: not seen
	std::uint64_t GroundLightGeneration();
	// A section's mesh from Minecraft (kRenSection; 0 vertices: gone): the light on its top faces.
	void OnSectionLight(std::int32_t a_sx, std::int32_t a_sy, std::int32_t a_sz, const proto::RenVertex* a_verts, std::uint32_t a_count);
	// Minecraft's light on a block's top face: sky << 4 | block, or -1 when it has none showing.
	int TopLightAt(std::int32_t a_x, std::int32_t a_y, std::int32_t a_z);

	// ---- the parts ----------------------------------------------------------------------------
	void Install();  // GTA hooks (DigPhysics.cpp, DigMesh.cpp)
	// Main thread, every frame: Minecraft's blocks as GTA collision (DigPhysics.cpp) and the
	// buildings drawn with dug blocks cut out (DigMesh.cpp).
	void Update(const Vec3& a_playerMc, bool a_active);
	void UpdateBlockBodies(const Vec3& a_playerMc, bool a_active);
	void UpdateMeshes(const Vec3& a_playerMc, bool a_active);
	void InstallPhysics();
	void InstallMeshes();
	// Before RenderWare starts (from the ASI's constructor): GTA's depth buffer gets a stencil.
	void InstallDepthStencil();
	// Inside Render::DrawWorld, before Minecraft's blocks, with the device as RenderWare left it:
	// what GTA drew inside dug blocks goes (DigMesh.cpp).
	bool EraseDug(IDirect3DDevice9* a_device);  // true: something was taken out
	// Right after (outside our device state): peds, cars and objects in holes are drawn again.
	void RedrawInHoles();
	// After GTA's passes over what fades in (or is see-through) and its shadows and scorch marks:
	// the same again, over what those drew.
	bool EraseFaded(IDirect3DDevice9* a_device);
	// Around GTA's pass over what's fading in (main.cpp).
	void SetFadingPass(bool a_on);
	// End of every frame (main.cpp): the stencil back to zero. GTA clears only depth between frames
	// (it never had a stencil); its stencil shadows would count on top of last frame's leftovers.
	void ClearStencil(IDirect3DDevice9* a_device);
}
