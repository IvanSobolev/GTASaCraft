// GTA's peds and traffic route around Minecraft's blocks (SkyCraft's PathAvoid.cpp).
#include "PathAvoid.h"

#include "Dig.h"

#include "plugin.h"
#include "CPlayerPed.h"
#include "extensions/ScriptCommands.h"
#include "game_sa/common.h"

namespace gtacraft::PathAvoid
{
	namespace
	{
		constexpr std::size_t kMaxAreas = 256;      // boxes nearest the player; each switch walks the loaded nodes
		constexpr float       kRange = 80.0f;       // metres around CJ
		constexpr float       kMargin = 0.5f;       // around a box: a node at its edge still runs into it
		constexpr float       kBelow = 1.5f;        // a node lies on the ground under the blocks resting on it
		constexpr DWORD       kMinIntervalMs = 1000;

		std::vector<Dig::BlockBox> closed;  // areas switched off, as switched
		std::vector<Dig::BlockBox> boxes;
		std::uint64_t              seenGeneration = 0;
		DWORD                      nextAt = 0;

		void Open()
		{
			for (const auto& a : closed) {
				plugin::Command<0x091D>(a.lo[0], a.lo[1], a.lo[2], a.hi[0], a.hi[1], a.hi[2]);  // SWITCH_ROADS_BACK_TO_ORIGINAL
				plugin::Command<0x091E>(a.lo[0], a.lo[1], a.lo[2], a.hi[0], a.hi[1], a.hi[2]);  // SWITCH_PED_ROADS_BACK_TO_ORIGINAL
			}
			closed.clear();
		}
	}

	void Update(bool a_active)
	{
		if (!a_active) {
			if (!closed.empty()) {
				Open();
			}
			seenGeneration = 0;
			return;
		}
		const std::uint64_t generation = Dig::BlockBodiesGeneration();
		const DWORD         now = ::GetTickCount();
		if (generation == seenGeneration || static_cast<LONG>(now - nextAt) < 0) {
			return;
		}
		CPlayerPed* player = FindPlayerPed(-1);
		if (!player) {
			return;
		}
		seenGeneration = generation;
		nextAt = now + kMinIntervalMs;
		Dig::CollectBlockBoxes(boxes);
		const CVector here = player->GetPosition();
		auto dist2 = [&](const Dig::BlockBox& a_b) {
			const float dx = std::max({ a_b.lo[0] - here.x, 0.0f, here.x - a_b.hi[0] });
			const float dy = std::max({ a_b.lo[1] - here.y, 0.0f, here.y - a_b.hi[1] });
			return dx * dx + dy * dy;
		};
		std::erase_if(boxes, [&](const Dig::BlockBox& a_b) { return dist2(a_b) > kRange * kRange; });
		if (boxes.size() > kMaxAreas) {
			std::partial_sort(boxes.begin(), boxes.begin() + kMaxAreas, boxes.end(), [&](const auto& a, const auto& b) { return dist2(a) < dist2(b); });
			boxes.resize(kMaxAreas);
		}
		Open();
		for (const auto& b : boxes) {
			const Dig::BlockBox a{ { b.lo[0] - kMargin, b.lo[1] - kMargin, b.lo[2] - kBelow }, { b.hi[0] + kMargin, b.hi[1] + kMargin, b.hi[2] } };
			plugin::Command<0x01E8>(a.lo[0], a.lo[1], a.lo[2], a.hi[0], a.hi[1], a.hi[2]);  // SWITCH_ROADS_OFF
			plugin::Command<0x022B>(a.lo[0], a.lo[1], a.lo[2], a.hi[0], a.hi[1], a.hi[2]);  // SWITCH_PED_ROADS_OFF
			closed.push_back(a);
		}
		static int logged = 0;
		if (logged < 10) {
			++logged;
			Log("paths: %u areas under Minecraft's blocks closed to traffic and peds", unsigned(closed.size()));
		}
	}

	void AroundSave(bool a_before)
	{
		if (a_before) {
			Open();
			seenGeneration = 0;  // closed again on the next update
		}
	}
}
