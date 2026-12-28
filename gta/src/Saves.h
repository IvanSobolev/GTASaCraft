// GTA's saves, for Minecraft (no Skyrim counterpart: there Minecraft's world isn't tied to saves).
// Minecraft keeps a copy of its world per GTA save slot: after GTA saves it copies its world as
// that slot's, and when GTA loads a save (or starts a new game) it puts that slot's copy back, so
// blocks broken since the last save come back with GTA's world.
#pragma once

#include "Common.h"

namespace gtacraft::Saves
{
	void Install();
	// Every frame with a player: a game that just started (loaded or new) is announced from here.
	void Update(bool a_playing);
	// After a load (or a new game) GTA's game stands still (CTimer::m_CodePause) until Minecraft has
	// opened that save's world (a_loadAck, McState::loadAck) and its player has arrived where CJ is,
	// so nothing happens to CJ meanwhile. Every frame; true while holding.
	bool Hold(bool a_mcAlive, std::uint32_t a_loadAck, bool a_arrived, float a_delta);
	bool Holding();
	// The save fields of SkyState.
	void Fill(proto::SkyState& a_sky);
}
