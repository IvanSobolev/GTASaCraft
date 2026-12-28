// GTA's trains and Minecraft's blocks: no SKSE counterpart (Skyrim has no trains).
//
// GTA drives its trains along its track nodes and never asks the world what's in the way, so this
// looks ahead of each train near the player:
//  - rails dug out ahead (dug blocks that held GTA's ground under the rails): the train derails
//    the way GTA derails it when it takes a bend too fast, and falls into the hole;
//  - a Minecraft block in the way that can't be broken (bedrock, RenSolids' hard bits): the train
//    brakes and stops before it;
//  - any other Minecraft block in the way: the train breaks it (proto::kInTrainBreak).
// A rail block placed where the railway was dug out (proto::kEvRailPlaced) mends it: the dug
// blocks along the track around it are given back to GTA (proto::kInRestoreGround).
#pragma once

#include "Common.h"

namespace gtacraft::Trains
{
	// Main thread, once a frame. a_active: Minecraft's player is in GTA's world.
	void Update(bool a_active);
	// proto::kEvRailPlaced (main thread): a rail block at that Minecraft block.
	void RailPlaced(std::int32_t a_x, std::int32_t a_y, std::int32_t a_z);
}
