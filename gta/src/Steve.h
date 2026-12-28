// The player's Minecraft body in GTA (the third-person avatar of SkyCraft's WorldRender.cpp, and
// its death ragdoll's bone pinning put to wider use). Minecraft draws and animates the body
// itself: in third person while Minecraft drives, its live model (kRenAvatar) stands at the
// Minecraft player's feet. Whenever GTA animates CJ instead (cutscenes, scripted scenes, vehicles,
// wasted), Minecraft's standing snapshot (kRenRagdoll) is pinned part by part to the bones of
// whatever plays CJ (his ped, or the cutscene's "csplay" object), so it plays GTA's animations,
// and CJ himself is hidden.
#pragma once

#include "Common.h"

class CPlayerPed;

namespace gtacraft::Steve
{
	void Start();
	// Game thread, after the camera, before GTA renders. a_gtaAnimates: GTA, not Minecraft, moves
	// CJ this frame. a_avatarFeet: Minecraft's third-person camera is on and this is where its
	// player stands (MC coords); null otherwise.
	void Update(CPlayerPed* a_player, bool a_gtaAnimates, const Vec3* a_avatarFeet);
	// The live Minecraft model stands in for CJ this frame (Game hides CJ).
	bool ShowsAvatar();
	bool WantsDraw();
	// In GTA's 3D pass (from Render::DrawWorld, its device state already saved).
	void Draw();
	// Where Minecraft's player stands this frame (MC coords) and faces, while it drives CJ; null
	// otherwise. In first person nothing of the body is drawn but its reflection.
	void SetPlayer(const Vec3* a_feet, float a_yawDeg);
	// Into a mirror's reflection (Render::DrawReflection): the body as Draw draws it, and in first
	// person the standing snapshot where the player stands.
	bool WantsReflection();
	void DrawReflection();
}
