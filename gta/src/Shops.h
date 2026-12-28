// GTA's shops (no Skyrim counterpart): the barber, clothes, tattoos, restaurants, the gym. Their
// scripts sit CJ down, hold him (SET_PLAYER_CONTROL off) and put up a menu read from GTA's own
// keys; Minecraft can't play any of that. While a script holds CJ or such a menu is up, GTA plays
// CJ (Game.cpp's takeover): its keys and its camera, with Steve playing CJ's animations as in any
// scripted scene. What's bought there changes CJ only (Steve looks the same). A meal bought in a
// restaurant goes to Minecraft as food (proto::kGameFood): GTA fills up CJ's health, Minecraft's
// player gets food. When CJ throws up (GTA's own, after too many meals), Minecraft's player does too.
#pragma once

#include "Common.h"

class CPlayerPed;

namespace gtacraft::Shops
{
	// A script's menu the player picks from is up (a shop's, a restaurant's, the barber's...).
	bool MenuOpen();
	// A script holds CJ (SET_PLAYER_CONTROL off): a shop seating him, a scene without widescreen.
	bool ScriptHolds();
	// Every frame. a_mcInWorld: Minecraft's player is there to take the food.
	void PerFrame(CPlayerPed* a_player, bool a_mcInWorld, float a_delta);
}
