// Keyboard and mouse to Minecraft (SkyCraft's Input.cpp). GTA keeps the window focus; while
// Minecraft drives the player its keys go to Minecraft instead of GTA, except Esc (GTA's menu) and Tab (its
// action key: answering the phone).
#pragma once

#include "Common.h"

namespace gtacraft::Input
{
	void Install(HWND a_window);
	// Once per frame, after GTA read its pads: mouse movement, buttons and wheel.
	void PerFrame();
	// Mouse movement since the last call, in mouse counts (down positive).
	void ConsumeLook(float& a_dx, float& a_dy);
	void ReleaseAll();
	// From the test console (Control.cpp): mouse movement and buttons as if from the mouse.
	void InjectLook(float a_dx, float a_dy);
	bool InjectButton(int a_sdlButton, bool a_down);
}
