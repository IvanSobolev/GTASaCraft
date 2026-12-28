// GTA's weapons and body armour, for Minecraft (no Skyrim counterpart: there the player's Skyrim
// gear isn't Minecraft's). Minecraft's player starts with nothing; whatever CJ gets (a pickup,
// Ammu-Nation, a mission, a cheat) is told to Minecraft (proto::kInGameWeapon), which gives its own
// counterpart (GameArsenal.java: a bow and arrows for a pistol, ...). CJ keeps his weapons (GTA's
// drive-bys use them). His armour goes to Minecraft whole, as an iron chestplate: left on CJ,
// GTA's armour would soak up hits before CJ's health (and so Minecraft's) ever saw them.
#pragma once

#include "Common.h"

class CPlayerPed;

namespace gtacraft::Arsenal
{
	// Once, at start: GTA's pickups only for a CJ who can reach them (CPickup::Update).
	void Install();
	// Every frame. a_mcInWorld: Minecraft's player is there to take things (otherwise they wait).
	// a_holding: a load is being held (Saves::Hold): what CJ has then is the save's, not a pickup.
	void PerFrame(CPlayerPed* a_player, bool a_mcInWorld, bool a_holding);
	// Minecraft (re)connected: every weapon CJ has is told to it again, without rounds (it gives
	// those it doesn't have yet: a Minecraft started after CJ got them, or a newer mod since).
	void Resend();
	// Every frame. a_want: Minecraft's player holds "use" with its spray can (proto::kMcSpraying).
	// CJ takes his own can out and GTA's fire button is pressed for him (Game.cpp), so GTA sprays:
	// its paint, its tags (the turf missions count those), its coughing peds. True while he does;
	// his weapon before goes back after.
	bool Spray(CPlayerPed* a_player, bool a_want);
	// Minecraft's player took a screenshot through its spyglass (proto::kEvPhoto): CJ's camera
	// takes a photo on the next Photograph.
	void WantPhoto();
	// Every frame, after the camera is Minecraft's view (Game.cpp). a_can: Minecraft drives it.
	// A wanted photo is taken by CJ's camera (when he has one) of that view: GTA's
	// CWeapon::TakePhotograph, so the peds and objects in it count as photographed for the
	// missions, and snapshots in it as collected.
	void Photograph(CPlayerPed* a_player, bool a_can);
}
