// Minecraft's light-emitting blocks as GTA lights (SkyCraft's BlockLights.cpp).
#include "BlockLights.h"

#include "plugin.h"
#include "CPointLights.h"
#include "CShadows.h"

namespace gtacraft::BlockLights
{
	namespace
	{
		struct Emitter
		{
			std::int32_t  x, y, z;  // Minecraft block coords
			std::uint8_t  level;    // 1-15
			std::uint8_t  kind;     // proto::LightKind
			std::uint8_t  hazard;   // proto::BlockHazard
			std::uint32_t rgb;
		};

		std::unordered_map<std::uint64_t, std::vector<Emitter>> bySection;
		std::unordered_map<std::uint64_t, std::uint8_t>         hazards;  // block -> proto::BlockHazard

		std::uint64_t BlockKey(std::int32_t a_x, std::int32_t a_y, std::int32_t a_z)
		{
			return (std::uint64_t(std::uint32_t(a_x) & 0x3FFFFFF) << 38) | (std::uint64_t(std::uint32_t(a_z) & 0x3FFFFFF) << 12) |
			       (std::uint64_t(std::uint32_t(a_y) & 0xFFF));
		}

		std::uint64_t SectionKey(std::int32_t a_x, std::int32_t a_y, std::int32_t a_z)
		{
			return (std::uint64_t(std::uint32_t(a_x) & 0x3FFFFF) << 42) | (std::uint64_t(std::uint32_t(a_z) & 0x3FFFFF) << 20) |
			       (std::uint64_t(std::uint32_t(a_y) & 0xFFFFF));
		}

		// Nearby emitters merge into one light per cell (a lava lake would otherwise be hundreds).
		constexpr int   kCellBlocks = 3;
		constexpr int   kMaxPointLights = 8;   // of GTA's 32 a frame: headlights, fires and the rest keep theirs
		constexpr int   kMaxGlows = 12;        // of GTA's 48 static shadows
		constexpr float kRangeBlocks = 64.0f;  // further from the player stays dark
		constexpr float kUpdateSeconds = 0.25f;
		constexpr unsigned kGlowId = 0x5C4A0000;  // our static shadows' ids

		struct Cluster
		{
			std::uint64_t cell = 0;
			double        sx = 0, sy = 0, sz = 0, weight = 0;  // weighted Minecraft position
			float         r = 0, g = 0, b = 0;
			int           level = 0, count = 0;
			std::uint8_t  kind = proto::kLightSteady;
			float         radius = 0, score = 0;  // GTA units (= blocks)
			CVector       pos;                    // GTA world
			float         phase = 0;
		};
		std::vector<Cluster> chosen;  // nearest first
		float                updateTimer = 0.0f;
		float                clock = 0.0f;

		void Rebuild(const Vec3& a_player)
		{
			static std::unordered_map<std::uint64_t, Cluster> cells;
			cells.clear();
			const double range2 = double(kRangeBlocks) * kRangeBlocks;
			auto         floorDiv = [](std::int32_t a_v) { return a_v >= 0 ? a_v / kCellBlocks : (a_v - kCellBlocks + 1) / kCellBlocks; };
			for (const auto& [key, list] : bySection) {
				for (const auto& e : list) {
					const double dx = e.x + 0.5 - a_player.x, dy = e.y + 0.5 - a_player.y, dz = e.z + 0.5 - a_player.z;
					if (dx * dx + dy * dy + dz * dz > range2) {
						continue;
					}
					const auto cell = SectionKey(floorDiv(e.x), floorDiv(e.y), floorDiv(e.z));
					auto&      c = cells[cell];
					c.cell = cell;
					const double w = double(e.level) * e.level;
					c.sx += (e.x + 0.5) * w;
					c.sy += (e.y + 0.5) * w;
					c.sz += (e.z + 0.5) * w;
					c.weight += w;
					c.r += float(e.rgb & 0xFF) / 255.0f * float(w);
					c.g += float((e.rgb >> 8) & 0xFF) / 255.0f * float(w);
					c.b += float((e.rgb >> 16) & 0xFF) / 255.0f * float(w);
					c.level = std::max<int>(c.level, e.level);
					c.kind = std::max<std::uint8_t>(c.kind, e.kind);
					++c.count;
				}
			}
			chosen.clear();
			for (auto& [cell, c] : cells) {
				const float w = float(c.weight);
				c.r /= w, c.g /= w, c.b /= w;
				// A light level reaches that many blocks in Minecraft; a cluster of many reaches a bit further.
				const float blocks = float(c.level + 1) * (1.0f + 0.12f * std::log2(float(c.count)));
				c.radius = std::min(blocks, 20.0f) * 0.8f;
				// A little above the blocks' centre (lava lights its surface). Minecraft -> GTA: (x, -z, y).
				const double mx = c.sx / c.weight, my = c.sy / c.weight + 0.3, mz = c.sz / c.weight;
				c.pos = CVector(float(mx), float(-mz), float(my));
				const double dx = mx - a_player.x, dy = my - a_player.y, dz = mz - a_player.z;
				c.score = float(std::sqrt(dx * dx + dy * dy + dz * dz)) - c.radius;
				c.phase = float(c.cell % 997) * 0.37f;
				chosen.push_back(c);
			}
			const auto keep = std::min<std::size_t>(chosen.size(), std::max(kMaxPointLights, kMaxGlows));
			std::partial_sort(chosen.begin(), chosen.begin() + keep, chosen.end(), [](const Cluster& a, const Cluster& b) { return a.score < b.score; });
			chosen.resize(keep);
		}

		// Flames flicker, lava glows slowly; steady lights stay put.
		float Flicker(const Cluster& a_c)
		{
			const float t = clock + a_c.phase;
			if (a_c.kind == proto::kLightFlame) {
				return 1.0f + 0.07f * std::sin(t * 9.1f) + 0.05f * std::sin(t * 23.7f + 1.3f) + 0.03f * std::sin(t * 4.3f + 0.7f);
			}
			if (a_c.kind == proto::kLightLava) {
				return 1.0f + 0.08f * std::sin(t * 1.3f) + 0.03f * std::sin(t * 3.1f + 2.0f);
			}
			return 1.0f;
		}
	}

	void OnLights(const std::uint8_t* a_data, std::uint32_t a_bytes)
	{
		if (a_bytes < sizeof(proto::RenLights)) {
			return;
		}
		proto::RenLights hdr;
		std::memcpy(&hdr, a_data, sizeof(hdr));
		const auto key = SectionKey(hdr.sx, hdr.sy, hdr.sz);
		const auto count = std::min<std::uint64_t>(hdr.count, (a_bytes - sizeof(proto::RenLights)) / sizeof(proto::RenLight));
		if (auto it = bySection.find(key); it != bySection.end()) {
			for (const auto& e : it->second) {
				if (e.hazard) {
					hazards.erase(BlockKey(e.x, e.y, e.z));
				}
			}
		}
		if (count == 0) {
			bySection.erase(key);
			return;
		}
		auto& list = bySection[key];
		list.clear();
		for (std::uint64_t i = 0; i < count; ++i) {
			proto::RenLight l;
			std::memcpy(&l, a_data + sizeof(proto::RenLights) + i * sizeof(proto::RenLight), sizeof(l));
			const Emitter e{ hdr.sx * 16 + l.x, hdr.sy * 16 + l.y, hdr.sz * 16 + l.z, l.level, std::uint8_t((l.color >> 24) & 0x0F),
				std::uint8_t((l.color >> 28) & 0x0F), l.color & 0xFFFFFF };
			list.push_back(e);
			if (e.hazard) {
				hazards[BlockKey(e.x, e.y, e.z)] = e.hazard;
			}
		}
		updateTimer = 0.0f;  // show a new torch at once
	}

	std::uint8_t HazardAt(std::int32_t a_x, std::int32_t a_y, std::int32_t a_z)
	{
		const auto it = hazards.find(BlockKey(a_x, a_y, a_z));
		return it != hazards.end() ? it->second : std::uint8_t(proto::kHazardNone);
	}

	bool IsOurs(const CVector& a_pos)
	{
		for (std::size_t i = 0; i < chosen.size() && int(i) < kMaxPointLights; ++i) {
			const CVector d = chosen[i].pos - a_pos;
			if (d.x * d.x + d.y * d.y + d.z * d.z < 1e-4f) {
				return true;
			}
		}
		return false;
	}

	bool AnyHazards()
	{
		return !hazards.empty();
	}

	void Clear()
	{
		bySection.clear();
		hazards.clear();
		chosen.clear();
		updateTimer = 0.0f;
	}

	void Update(const Vec3* a_player, float a_delta, float a_dayLight)
	{
		clock += a_delta;
		if (!a_player) {
			chosen.clear();  // GTA drops point lights every frame and static shadows nobody refreshes
			return;
		}
		updateTimer -= a_delta;
		if (updateTimer <= 0.0f) {
			updateTimer = kUpdateSeconds;
			Rebuild(*a_player);
		}
		// In daylight a torch's glow on the street hardly shows, as in Minecraft.
		const float glowScale = 1.0f - 0.6f * std::clamp(a_dayLight, 0.0f, 1.0f);
		for (std::size_t i = 0; i < chosen.size(); ++i) {
			const auto& c = chosen[i];
			const float k = Flicker(c);
			const float bright = (0.55f + 0.45f * float(c.level) / 15.0f) * k;
			if (int(i) < kMaxPointLights) {
				// Peds, cars and objects (the way CFire lights them).
				CPointLights::AddLight(PLTYPE_POINTLIGHT, c.pos, CVector(0.0f, 0.0f, 0.0f), c.radius * k, std::min(c.r * bright, 1.0f), std::min(c.g * bright, 1.0f),
					std::min(c.b * bright, 1.0f), 0, false, nullptr);
			}
			if (int(i) < kMaxGlows && glowScale > 0.0f) {
				// GTA's ground and buildings' floors: an additive light pool projected down onto them.
				const float  size = c.radius * 0.7f;
				const float  g = bright * glowScale * 0.6f;
				CVector      at = c.pos;
				auto channel = [&](float a_v) { return static_cast<unsigned char>(std::clamp(a_v * g * 255.0f, 0.0f, 255.0f)); };
				CShadows::StoreStaticShadow(kGlowId + unsigned(c.cell % 0xFFFF), SHADOW_ADDITIVE, gpShadowExplosionTex, &at, size, 0.0f, 0.0f, -size, 0, channel(c.r),
					channel(c.g), channel(c.b), std::min(c.radius, 8.0f), 1.0f, 60.0f, false, 1.0f);
			}
		}
	}
}
