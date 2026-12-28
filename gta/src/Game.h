// The per-frame bridge (SkyCraft's Game.cpp): who drives CJ, where Minecraft's player is, and the
// camera. Runs right after GTA's own game process, before GTA renders the frame.
#pragma once

#include "Common.h"

namespace gtacraft::Game
{
	void Start();
	void Update();
	// From the heartbeat thread: holds Minecraft's player while GTA's frame has stopped (its menu).
	void Watchdog();
	void DrawDebug();
	// The bridge's state as JSON members (no braces), for the test console.
	std::string Describe();
}
