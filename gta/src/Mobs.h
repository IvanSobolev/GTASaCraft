// Minecraft's monsters as GTA peds (no Skyrim counterpart: the reverse of Combat.h's stand-ins).
//
// Minecraft lists its monsters near the player (proto::kWeMonster); each gets an invisible GTA ped
// at its feet, of a ped type the peds around hate. GTA's own AI then does the rest: armed peds and
// cops shoot at it, others fight or flee, cars run it over. What GTA does to the stand-in goes to
// the monster as Minecraft damage from the actor who did it (proto::kInHurtMob), so it turns on
// them, and a monster's hit on a ped comes from its stand-in (proto::kEvMobHitActor), so the ped
// answers the monster rather than CJ.
#pragma once

#include "Common.h"

class CPed;
class CPlayerPed;
class CVector;

namespace gtacraft::Mobs
{
	// Game thread, once per frame. a_active: Minecraft is in its world and drives the game.
	void PerFrame(CPlayerPed* a_player, bool a_active);
	// Who GTA should blame for what Minecraft's monster a_mobId just did (a hit, a blast): its
	// stand-in, made on the spot if it has none and Minecraft lists it; null if it can't be had
	// (never CJ: a monster's doing is no crime of his). It keeps its stand-in while it fights.
	CPed* Culprit(std::uint32_t a_mobId);
	bool  IsStandIn(const CPed* a_ped);
	// Some stand-in is within a_range of a_pos: people there may fight it, so they need Minecraft
	// proxies (Combat.cpp) for the monster to know who hit it.
	bool  NearStandIn(const CVector& a_pos, float a_range);
	// Minecraft's latest list of things (proto::kWeMonster entries are its monsters).
	const proto::WorldEntities& Monsters();
	void  Clear();
}
