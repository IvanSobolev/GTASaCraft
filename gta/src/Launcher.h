// Minecraft starts with GTA (SkyCraft's Launcher.cpp). The GTASaCraft Fabric mod then waits on its title
// screen until GTA's world is up, hides its own window and opens the GTASaCraft world by itself, and
// quits again when this GTA closes. What to start comes from GtaCraft.ini [Minecraft]: by default
// Prism Launcher's "GTASaCraft" instance (from GTASaCraft-Minecraft.zip in a GtaCraft folder next to the
// ASI, unpacked to %LOCALAPPDATA%\GTASaCraft as the Skyrim plugin does, or an installed Prism).
#pragma once

#include "Common.h"

namespace gtacraft::Launcher
{
	enum class Status
	{
		kOff,         // not started by us (bStartWithGta = 0): the player starts Minecraft
		kRunning,     // already running when GTA started
		kStarting,
		kSignIn,      // first start of the bundled Prism: it asks for the Microsoft account
		kNoLauncher,  // nothing to start
		kFailed,
	};

	void   StartMinecraft();  // off the main thread where it takes a while
	Status GetStatus();
	bool   MinecraftRunning();  // a Minecraft with the GTASaCraft mod is up (its mutex)
	bool   PrismRunning();
}
