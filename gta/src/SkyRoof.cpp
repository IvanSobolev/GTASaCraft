// GTA's world as a roof over Minecraft's sky light (see SkyRoof.h).
#include "SkyRoof.h"

#include "Dig.h"

#include "plugin.h"
#include "CColPoint.h"
#include "CWorld.h"

#include <unordered_set>

namespace gtacraft::SkyRoof
{
	namespace
	{
		constexpr float kNone = -1.0e9f;      // nothing of GTA's over the column
		constexpr int   kSpread = 4;          // blocks Minecraft's sky light reaches in under a roof
		constexpr int   kLossPerBlock = 3;    // of its 15 levels, per block (15, 12, 9, 6, 3, then dark)
		constexpr float kRangeBlocks = 112.0f;  // columns further from the player aren't asked (open)
		constexpr float kAbove = 96.0f;       // how high over the player a roof still counts
		constexpr float kBelow = 192.0f;      // and how far under it the line goes
		constexpr int   kNewPerFrame = 768;   // columns asked for the first time
		constexpr int   kRefreshPerFrame = 192;  // columns asked again (GTA streamed, Minecraft dug)

		struct Column
		{
			float top = kNone;   // Minecraft y of GTA's highest surface over it
			float ref = 0.0f;    // where the line started
			bool  asked = false;
			bool  stale = false;  // dug since: asked again first chance
		};

		std::unordered_map<std::uint64_t, Column> columns;
		std::vector<std::uint64_t>                order;  // columns' keys, for the round-robin refresh
		std::size_t                               cursor = 0;
		std::unordered_set<std::uint64_t>         changed;  // section columns
		Vec3                                      player{};
		bool                                      havePlayer = false;
		int                                       budget = 0;

		std::uint64_t Key(std::int32_t a_x, std::int32_t a_z) { return (std::uint64_t(std::uint32_t(a_x)) << 32) | std::uint32_t(a_z); }
		std::int32_t  KeyX(std::uint64_t a_key) { return std::int32_t(std::uint32_t(a_key >> 32)); }
		std::int32_t  KeyZ(std::uint64_t a_key) { return std::int32_t(std::uint32_t(a_key)); }

		bool Active() { return havePlayer && St().mcAmbient < 0.0f; }  // in GTA's world

		bool Near(std::int32_t a_x, std::int32_t a_z)
		{
			return std::fabs(double(a_x) + 0.5 - player.x) <= kRangeBlocks && std::fabs(double(a_z) + 0.5 - player.z) <= kRangeBlocks;
		}

		// Steps of 16 so the lines don't all change with every step the player takes up or down.
		float RefY() { return float(std::floor(player.y / 16.0) * 16.0) + kAbove; }

		// GTA's highest building surface over the column's centre, as its peds would find it: dug
		// blocks are left out by DigPhysics' hook, Minecraft's own blocks (our invisible buildings)
		// here, see-through surfaces (glass, fences) by GTA.
		float Ask(std::int32_t a_x, std::int32_t a_z, float a_ref)
		{
			CVector     from(float(a_x) + 0.5f, -(float(a_z) + 0.5f), a_ref);
			const float end = a_ref - kAbove - kBelow;
			for (int i = 0; i < 6 && from.z > end; ++i) {
				CColPoint point{};
				CEntity*  hit = nullptr;
				if (!CWorld::ProcessVerticalLine(from, end, point, hit, true, false, false, false, false, true, nullptr)) {
					return kNone;
				}
				if (!hit || !Dig::IsBlockBody(hit)) {
					return point.m_vecPoint.z;
				}
				from.z = point.m_vecPoint.z - 0.02f;
			}
			return kNone;
		}

		// The sections whose blocks a column's roof lights (its own and those within kSpread).
		void NoteChanged(std::int32_t a_x, std::int32_t a_z)
		{
			for (std::int32_t sz = (a_z - kSpread) >> 4; sz <= (a_z + kSpread) >> 4; ++sz) {
				for (std::int32_t sx = (a_x - kSpread) >> 4; sx <= (a_x + kSpread) >> 4; ++sx) {
					changed.insert(Key(sx, sz));
				}
			}
		}

		void Refresh(std::uint64_t a_key, Column& a_c)
		{
			const float ref = RefY();
			const float top = Ask(KeyX(a_key), KeyZ(a_key), ref);
			const bool  moved = (top == kNone) != (a_c.top == kNone) || (top != kNone && std::fabs(top - a_c.top) > 0.2f);
			if (moved && (a_c.asked || top != kNone)) {
				NoteChanged(KeyX(a_key), KeyZ(a_key));
			}
			a_c.top = top;
			a_c.ref = ref;
			a_c.asked = true;
			a_c.stale = false;
		}

		float Top(std::int32_t a_x, std::int32_t a_z)
		{
			const auto key = Key(a_x, a_z);
			auto [it, added] = columns.try_emplace(key);
			if (added) {
				order.push_back(key);
			}
			Column& c = it->second;
			if ((!c.asked || c.stale) && budget > 0 && Near(a_x, a_z)) {
				--budget;
				Refresh(key, c);
			}
			return c.top;
		}

		// Is a cell at height a_y open to the sky in column (x, z)? GTA's ground within a hair of
		// its top (Dig::kReachUp) is that cell's own floor, not a roof.
		bool Open(std::int32_t a_x, std::int32_t a_z, float a_cellTop)
		{
			return Top(a_x, a_z) < a_cellTop;
		}
	}

	void Update(const Vec3* a_player)
	{
		havePlayer = a_player != nullptr;
		if (!a_player) {
			return;
		}
		player = *a_player;
		budget = kNewPerFrame;
		if (!Active() || order.empty()) {
			return;
		}
		if (columns.size() > (1u << 18)) {
			Clear();
			havePlayer = true;
			return;
		}
		for (int n = 0, seen = 0; n < kRefreshPerFrame && seen < 4096 && !order.empty(); ++seen) {
			if (cursor >= order.size()) {
				cursor = 0;
			}
			const auto key = order[cursor];
			const auto it = columns.find(key);
			if (it == columns.end()) {
				order[cursor] = order.back();
				order.pop_back();
				continue;
			}
			++cursor;
			if (!Near(KeyX(key), KeyZ(key))) {
				continue;
			}
			// Each one now and then: GTA streams its buildings in, the player moves up or down.
			Refresh(key, it->second);
			++n;
		}
	}

	int Cap(std::int32_t a_x, std::int32_t a_y, std::int32_t a_z)
	{
		if (!Active()) {
			return 15;
		}
		const float cellTop = float(a_y) + 1.0f + Dig::kReachUp;
		if (Open(a_x, a_z, cellTop)) {
			return 15;
		}
		for (int d = 1; d <= kSpread; ++d) {
			for (int i = -d; i <= d; ++i) {
				if (Open(a_x + i, a_z - d, cellTop) || Open(a_x + i, a_z + d, cellTop) || (i > -d && i < d && (Open(a_x - d, a_z + i, cellTop) || Open(a_x + d, a_z + i, cellTop)))) {
					return 15 - kLossPerBlock * d;
				}
			}
		}
		return 0;
	}

	bool MayRoof(std::int32_t a_sx, std::int32_t a_sy, std::int32_t a_sz)
	{
		if (!Active()) {
			return false;
		}
		// The lowest cells' top (a face's cell can be one outside the section).
		const float lowest = float(a_sy * 16 - 1) + 1.0f + Dig::kReachUp;
		for (std::int32_t z = a_sz * 16 - 1; z <= a_sz * 16 + 16; ++z) {
			for (std::int32_t x = a_sx * 16 - 1; x <= a_sx * 16 + 16; ++x) {
				if (Top(x, z) >= lowest) {
					return true;
				}
			}
		}
		return false;
	}

	void Invalidate(std::int32_t a_sx, std::int32_t a_sz)
	{
		for (std::int32_t z = a_sz * 16; z < a_sz * 16 + 16; ++z) {
			for (std::int32_t x = a_sx * 16; x < a_sx * 16 + 16; ++x) {
				if (auto it = columns.find(Key(x, z)); it != columns.end()) {
					it->second.stale = true;
				}
			}
		}
		changed.insert(Key(a_sx, a_sz));
	}

	void TakeChanged(std::vector<std::pair<std::int32_t, std::int32_t>>& a_out)
	{
		a_out.clear();
		for (const auto key : changed) {
			a_out.emplace_back(KeyX(key), KeyZ(key));
		}
		changed.clear();
	}

	void Clear()
	{
		columns.clear();
		order.clear();
		cursor = 0;
		changed.clear();
	}
}
