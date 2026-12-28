// The dug blocks and what GTA's surfaces dig into (SkyCraft's Dig.cpp).
#include "Dig.h"

#include <bit>
#include <shared_mutex>

#include "enums/eSurfaceType.h"

namespace gtacraft::Dig
{
	namespace
	{
		using Bits = std::array<std::uint64_t, 64>;  // bit x + 16z + 256y

		std::unordered_map<std::uint64_t, Bits> sections;
		std::shared_mutex                        lock;
		std::atomic<std::uint32_t>               dugCount{ 0 };
		std::atomic<std::uint64_t>               generation{ 0 };
		std::atomic<std::uint32_t>               world{ 0 };
		std::mutex                               changedLock;
		std::vector<Clip::Cube>                  changed;
		constexpr std::size_t                    kMaxChanged = 65536;

		std::unordered_map<std::uint64_t, Bits> solids;  // main thread only
		std::unordered_map<std::uint64_t, Bits> hard;    // main thread only: the solids nothing breaks (bedrock)
		std::unordered_map<std::uint64_t, std::array<std::uint8_t, 4096>> topLight;  // main thread: section -> sky << 4 | block, 0xFF: no top face

		std::uint64_t SectionKey(std::int32_t a_x, std::int32_t a_y, std::int32_t a_z)
		{
			return (std::uint64_t(std::uint32_t(a_x) & 0x3FFFFF) << 42) | (std::uint64_t(std::uint32_t(a_z) & 0x3FFFFF) << 20) |
			       (std::uint64_t(std::uint32_t(a_y) & 0xFFFFF));
		}

		std::array<int, 3> UnpackKey(std::uint64_t a_key)
		{
			auto sext = [](std::uint64_t v, int bits) { return int(std::int64_t(v << (64 - bits)) >> (64 - bits)); };
			return { sext(a_key >> 42, 22), sext(a_key & 0xFFFFF, 20), sext((a_key >> 20) & 0x3FFFFF, 22) };
		}

		// Every block of a section whose bit differs between a_old and a_new (null: all clear).
		void NoteChanged(int a_sx, int a_sy, int a_sz, const Bits* a_old, const Bits* a_new)
		{
			++generation;
			std::scoped_lock guard(changedLock);
			for (int word = 0; word < 64; ++word) {
				std::uint64_t diff = (a_old ? (*a_old)[word] : 0) ^ (a_new ? (*a_new)[word] : 0);
				while (diff && changed.size() < kMaxChanged) {
					const int bit = word * 64 + std::countr_zero(diff);
					diff &= diff - 1;
					changed.push_back({ a_sx * 16 + (bit & 15), a_sy * 16 + (bit >> 8), a_sz * 16 + ((bit >> 4) & 15) });
				}
			}
		}

		void DropAll()
		{
			std::unique_lock guard(lock);
			for (const auto& [key, bits] : sections) {
				const auto s = UnpackKey(key);
				NoteChanged(s[0], s[1], s[2], &bits, nullptr);
			}
			sections.clear();
			dugCount = 0;
		}
	}

	void OnDug(const std::uint8_t* a_data, std::uint32_t a_bytes)
	{
		if (a_bytes < sizeof(proto::RenDug)) {
			return;
		}
		proto::RenDug hdr;
		std::memcpy(&hdr, a_data, sizeof(hdr));
		if (hdr.worldId != world.load()) {
			return;  // sent for the world GTA just left
		}
		const auto       key = SectionKey(hdr.sx, hdr.sy, hdr.sz);
		std::unique_lock guard(lock);
		const auto       it = sections.find(key);
		if (hdr.count == 0 || a_bytes < sizeof(proto::RenDug) + 512) {
			if (it == sections.end()) {
				return;
			}
			Log("dig: section (%d %d %d) no longer dug", hdr.sx, hdr.sy, hdr.sz);
			for (auto word : it->second) {
				dugCount -= std::uint32_t(std::popcount(word));
			}
			NoteChanged(hdr.sx, hdr.sy, hdr.sz, &it->second, nullptr);
			sections.erase(it);
			return;
		}
		Bits bits;
		std::memcpy(bits.data(), a_data + sizeof(proto::RenDug), 512);
		if (it != sections.end()) {
			if (it->second == bits) {
				return;
			}
			for (auto word : it->second) {
				dugCount -= std::uint32_t(std::popcount(word));
			}
		}
		for (auto word : bits) {
			dugCount += std::uint32_t(std::popcount(word));
		}
		static bool logged = false;
		if (!std::exchange(logged, true)) {
			Log("dig: first dug section (%d %d %d)", hdr.sx, hdr.sy, hdr.sz);
		}
		NoteChanged(hdr.sx, hdr.sy, hdr.sz, it != sections.end() ? &it->second : nullptr, &bits);
		sections[key] = bits;
	}

	void OnSolids(const std::uint8_t* a_data, std::uint32_t a_bytes)
	{
		if (a_bytes < sizeof(proto::RenSolids)) {
			return;
		}
		proto::RenSolids hdr;
		std::memcpy(&hdr, a_data, sizeof(hdr));
		const auto key = SectionKey(hdr.sx, hdr.sy, hdr.sz);
		NoteSolidsChanged(hdr.sx, hdr.sy, hdr.sz);
		if (hdr.count == 0 || a_bytes < sizeof(proto::RenSolids) + 512) {
			solids.erase(key);
			hard.erase(key);
			return;
		}
		std::memcpy(solids[key].data(), a_data + sizeof(proto::RenSolids), 512);
		if (a_bytes >= sizeof(proto::RenSolids) + 1024) {
			Bits bits;
			std::memcpy(bits.data(), a_data + sizeof(proto::RenSolids) + 512, 512);
			if (std::any_of(bits.begin(), bits.end(), [](std::uint64_t w) { return w != 0; })) {
				hard[key] = bits;
				return;
			}
		}
		hard.erase(key);
	}

	void SetWorld(std::uint32_t a_worldId)
	{
		if (world.exchange(a_worldId) != a_worldId) {
			Log("dig: world %08X: dug blocks dropped", a_worldId);
			DropAll();
		}
	}

	void Clear()
	{
		if (Any()) {
			Log("dig: Minecraft sends everything again: dug blocks dropped");
		}
		DropAll();
		solids.clear();
		hard.clear();
		topLight.clear();
		ClearBlockBodies();
	}

	bool Any() { return dugCount.load(std::memory_order_relaxed) != 0; }

	std::uint64_t Generation() { return generation.load(); }

	bool IsDug(std::int32_t a_x, std::int32_t a_y, std::int32_t a_z)
	{
		if (!Any()) {
			return false;
		}
		std::shared_lock guard(lock);
		const auto       it = sections.find(SectionKey(a_x >> 4, a_y >> 4, a_z >> 4));
		if (it == sections.end()) {
			return false;
		}
		const int bit = (a_x & 15) + 16 * (a_z & 15) + 256 * (a_y & 15);
		return (it->second[bit >> 6] >> (bit & 63)) & 1;
	}

	void Collect(const float a_lo[3], const float a_hi[3], std::vector<Clip::Cube>& a_out)
	{
		if (!Any()) {
			return;
		}
		int lo[3], hi[3];
		for (int i = 0; i < 3; ++i) {
			lo[i] = int(std::floor(a_lo[i] - Clip::kSlop));
			hi[i] = int(std::floor(a_hi[i] + Clip::kSlop));
		}
		auto collect = [&](int sx, int sy, int sz, const Bits& bits) {
			const int y0 = std::max(lo[1], sy * 16), y1 = std::min(hi[1], sy * 16 + 15);
			const int z0 = std::max(lo[2], sz * 16), z1 = std::min(hi[2], sz * 16 + 15);
			const int x0 = std::max(lo[0], sx * 16), x1 = std::min(hi[0], sx * 16 + 15);
			for (int y = y0; y <= y1; ++y) {
				for (int z = z0; z <= z1; ++z) {
					for (int x = x0; x <= x1; ++x) {
						const int bit = (x & 15) + 16 * (z & 15) + 256 * (y & 15);
						if ((bits[bit >> 6] >> (bit & 63)) & 1) {
							a_out.push_back({ x, y, z });
						}
					}
				}
			}
		};
		std::shared_lock guard(lock);
		const std::int64_t span = std::int64_t((hi[0] >> 4) - (lo[0] >> 4) + 1) * ((hi[1] >> 4) - (lo[1] >> 4) + 1) * ((hi[2] >> 4) - (lo[2] >> 4) + 1);
		if (span > std::int64_t(sections.size())) {
			// A big box (a whole building): the few dug sections there are, not every section in it.
			for (const auto& [key, bits] : sections) {
				const auto s = UnpackKey(key);
				if (s[0] >= lo[0] >> 4 && s[0] <= hi[0] >> 4 && s[1] >= lo[1] >> 4 && s[1] <= hi[1] >> 4 && s[2] >= lo[2] >> 4 && s[2] <= hi[2] >> 4) {
					collect(s[0], s[1], s[2], bits);
				}
			}
			return;
		}
		for (int sy = lo[1] >> 4; sy <= hi[1] >> 4; ++sy) {
			for (int sz = lo[2] >> 4; sz <= hi[2] >> 4; ++sz) {
				for (int sx = lo[0] >> 4; sx <= hi[0] >> 4; ++sx) {
					const auto it = sections.find(SectionKey(sx, sy, sz));
					if (it != sections.end()) {
						collect(sx, sy, sz, it->second);
					}
				}
			}
		}
	}

	void TakeChanged(std::vector<Clip::Cube>& a_out)
	{
		std::scoped_lock guard(changedLock);
		a_out.insert(a_out.end(), changed.begin(), changed.end());
		changed.clear();
	}

	unsigned SolidSections()
	{
		return unsigned(solids.size());
	}

	namespace
	{
		std::unordered_map<std::uint64_t, std::array<std::uint64_t, 8>> groundBlocks;  // region -> 512 bits
		std::shared_mutex                                               groundLock;
		std::atomic<std::uint64_t>                                      groundGeneration{ 0 };

		int FloorDiv8(int a_v) { return a_v >> 3; }
	}

	void NoteGroundBlocks(int a_rx, int a_ry, int a_rz, const std::array<std::uint64_t, 8>& a_bits)
	{
		std::unique_lock guard(groundLock);
		if (groundBlocks.size() > 8192) {
			groundBlocks.clear();
		}
		auto& slot = groundBlocks[SectionKey(a_rx, a_ry, a_rz)];
		if (slot != a_bits) {
			slot = a_bits;
			++groundGeneration;
		}
	}

	std::uint64_t GroundGeneration() { return groundGeneration.load(); }

	bool HadGround(std::int32_t a_x, std::int32_t a_y, std::int32_t a_z)
	{
		std::shared_lock guard(groundLock);
		const auto       it = groundBlocks.find(SectionKey(FloorDiv8(a_x), FloorDiv8(a_y), FloorDiv8(a_z)));
		if (it == groundBlocks.end()) {
			return true;
		}
		const int bit = (a_x & 7) + 8 * (a_z & 7) + 64 * (a_y & 7);
		return (it->second[bit >> 6] >> (bit & 63)) & 1;
	}

	bool IsDugAt(float a_x, float a_y, float a_z)
	{
		const std::int32_t x = std::int32_t(std::floor(a_x)), y = std::int32_t(std::floor(a_y)), z = std::int32_t(std::floor(a_z));
		return (IsDug(x, y, z) && HadGround(x, y, z)) || (a_y - float(y) < kReachUp && IsDug(x, y - 1, z) && HadGround(x, y - 1, z));
	}

	namespace
	{
		struct GroundLight
		{
			float        top;
			std::uint8_t lighting;
		};
		std::unordered_map<std::uint64_t, GroundLight>                  groundLight;  // column (x, z) -> highest GTA ground there
		std::uint64_t                                                   groundLightGeneration = 0;

		std::uint64_t ColumnKey(std::int32_t a_x, std::int32_t a_z) { return (std::uint64_t(std::uint32_t(a_x)) << 32) | std::uint32_t(a_z); }
	}

	void NoteGroundLight(const float a_lo[3], const float a_hi[3], const float a_regionLo[3], const float a_regionHi[3], std::uint8_t a_lighting)
	{
		const int x0 = int(std::floor(std::max(a_lo[0], a_regionLo[0]))), x1 = int(std::floor(std::min(a_hi[0], a_regionHi[0])));
		const int z0 = int(std::floor(std::max(a_lo[2], a_regionLo[2]))), z1 = int(std::floor(std::min(a_hi[2], a_regionHi[2])));
		if (x1 - x0 > 64 || z1 - z0 > 64) {
			return;
		}
		if (groundLight.size() > (1u << 20)) {
			groundLight.clear();
		}
		for (int z = z0; z <= z1; ++z) {
			for (int x = x0; x <= x1; ++x) {
				auto [it, added] = groundLight.try_emplace(ColumnKey(x, z), GroundLight{ a_hi[1], a_lighting });
				if (!added && a_hi[1] >= it->second.top) {
					it->second.top = a_hi[1];
					if (it->second.lighting != a_lighting) {
						it->second.lighting = a_lighting;
						++groundLightGeneration;
					}
				} else if (added) {
					++groundLightGeneration;
				}
			}
		}
	}

	bool GroundLightAt(std::int32_t a_x, std::int32_t a_z, std::uint8_t& a_lighting)
	{
		const auto it = groundLight.find(ColumnKey(a_x, a_z));
		if (it == groundLight.end()) {
			return false;
		}
		a_lighting = it->second.lighting;
		return true;
	}

	std::uint64_t GroundLightGeneration() { return groundLightGeneration; }

	void OnSectionLight(std::int32_t a_sx, std::int32_t a_sy, std::int32_t a_sz, const proto::RenVertex* a_verts, std::uint32_t a_count)
	{
		const auto key = SectionKey(a_sx, a_sy, a_sz);
		if (a_count < 3) {
			topLight.erase(key);
			return;
		}
		auto& light = topLight[key];
		light.fill(0xFF);
		for (std::uint32_t i = 0; i + 2 < a_count; i += 3) {
			const auto* t = a_verts + i;
			if (((t[0].flags >> 4) & 7) != 2) {
				continue;  // not facing up (Direction.UP + 1)
			}
			// The block under the face: a full block's top lies on its upper edge, a slab's halfway.
			const int x = int(std::floor((t[0].x + t[1].x + t[2].x) / 3.0f));
			const int y = int(std::floor((t[0].y + t[1].y + t[2].y) / 3.0f - 0.01f));
			const int z = int(std::floor((t[0].z + t[1].z + t[2].z) / 3.0f));
			if (x < 0 || x > 15 || y < 0 || y > 15 || z < 0 || z > 15) {
				continue;
			}
			std::uint32_t sky = 0, block = 0;
			for (int k = 0; k < 3; ++k) {
				block = std::max(block, std::min<std::uint32_t>(t[k].light & 0xFF, 15));
				sky = std::max(sky, std::min<std::uint32_t>((t[k].light >> 8) & 0xFF, 15));
			}
			auto& slot = light[x + 16 * z + 256 * y];
			if (slot != 0xFF) {
				sky = std::max<std::uint32_t>(sky, slot >> 4);
				block = std::max<std::uint32_t>(block, slot & 15);
			}
			slot = std::uint8_t(sky << 4 | block);
		}
	}

	int TopLightAt(std::int32_t a_x, std::int32_t a_y, std::int32_t a_z)
	{
		const auto it = topLight.find(SectionKey(a_x >> 4, a_y >> 4, a_z >> 4));
		if (it == topLight.end()) {
			return -1;
		}
		const std::uint8_t v = it->second[(a_x & 15) + 16 * (a_z & 15) + 256 * (a_y & 15)];
		return v == 0xFF ? -1 : int(v);
	}

	bool SolidAt(std::int32_t a_x, std::int32_t a_y, std::int32_t a_z)
	{
		const auto it = solids.find(SectionKey(a_x >> 4, a_y >> 4, a_z >> 4));
		if (it == solids.end()) {
			return false;
		}
		const int bit = (a_x & 15) + 16 * (a_z & 15) + 256 * (a_y & 15);
		return (it->second[bit >> 6] >> (bit & 63)) & 1;
	}

	bool HardAt(std::int32_t a_x, std::int32_t a_y, std::int32_t a_z)
	{
		const auto it = hard.find(SectionKey(a_x >> 4, a_y >> 4, a_z >> 4));
		if (it == hard.end()) {
			return false;
		}
		const int bit = (a_x & 15) + 16 * (a_z & 15) + 256 * (a_y & 15);
		return (it->second[bit >> 6] >> (bit & 63)) & 1;
	}

	std::uint8_t MaterialFor(std::uint8_t a_surface)
	{
		switch (a_surface) {
		case SURFACE_GRASS_SHORT_LUSH:
		case SURFACE_GRASS_MEDIUM_LUSH:
		case SURFACE_GRASS_LONG_LUSH:
		case SURFACE_GRASS_SHORT_DRY:
		case SURFACE_GRASS_MEDIUM_DRY:
		case SURFACE_GRASS_LONG_DRY:
		case SURFACE_GOLFGRASS_ROUGH:
		case SURFACE_GOLFGRASS_SMOOTH:
		case SURFACE_STEEP_SLIDYGRASS:
		case SURFACE_FLOWERBED:
		case SURFACE_MEADOW:
		case SURFACE_VEGETATION:
		case SURFACE_CORNFIELD:
		case SURFACE_PARKGRASS:
			return proto::kDigGrass;
		case SURFACE_WASTEGROUND:
		case SURFACE_WOODLANDGROUND:
		case SURFACE_DIRT:
		case SURFACE_DIRTTRACK:
			return proto::kDigDirt;
		case SURFACE_MUD_WET:
		case SURFACE_MUD_DRY:
		case SURFACE_WATER_RIVERBED:
		case SURFACE_WATER_SHALLOW:
			return proto::kDigMud;
		case SURFACE_SAND_DEEP:
		case SURFACE_SAND_MEDIUM:
		case SURFACE_SAND_COMPACT:
		case SURFACE_SAND_ARID:
		case SURFACE_SAND_MORE:
		case SURFACE_SAND_BEACH:
			return proto::kDigSand;
		case SURFACE_GRAVEL:
		case SURFACE_RAILTRACK:
			return proto::kDigGravel;
		case SURFACE_STEEP_CLIFF:
		case SURFACE_ROCK_DRY:
		case SURFACE_ROCK_WET:
		case SURFACE_ROCK_CLIFF:
		case SURFACE_STAIRSSTONE:
			return proto::kDigStone;
		case SURFACE_TARMAC:
		case SURFACE_TARMAC_FUCKED:
		case SURFACE_TARMAC_REALLYFUCKED:
		case SURFACE_PAVEMENT:
		case SURFACE_PAVEMENT_FUCKED:
		case SURFACE_FUCKED_CONCRETE:
		case SURFACE_PAINTED_GROUND:
		case SURFACE_CONCRETE_BEACH:
		case SURFACE_FLOORCONCRETE:
			return proto::kDigCobble;
		case SURFACE_HEDGE:
		case SURFACE_HAY_BALE:
			return proto::kDigOrganic;
		case SURFACE_WOOD_CRATES:
		case SURFACE_WOOD_SOLID:
		case SURFACE_WOOD_THIN:
		case SURFACE_WOOD_BENCH:
		case SURFACE_FLOORBOARD:
		case SURFACE_STAIRSWOOD:
		case SURFACE_WOOD_PICKET_FENCE:
		case SURFACE_WOOD_SLATTED_FENCE:
		case SURFACE_WOOD_RANCH_FENCE:
		case SURFACE_DOOR:
			return proto::kDigPlanks;
		case SURFACE_GLASS:
		case SURFACE_GLASS_WINDOWS_LARGE:
		case SURFACE_GLASS_WINDOWS_SMALL:
		case SURFACE_UNBREAKABLE_GLASS:
			return proto::kDigGlass;
		case SURFACE_GARAGE_DOOR:
		case SURFACE_THICK_METAL_PLATE:
		case SURFACE_SCAFFOLD_POLE:
		case SURFACE_LAMP_POST:
		case SURFACE_METAL_GATE:
		case SURFACE_METAL_CHAIN_FENCE:
		case SURFACE_GIRDER:
		case SURFACE_CONTAINER:
		case SURFACE_STAIRSMETAL:
		case SURFACE_FLOORMETAL:
		case SURFACE_THIN_METAL_SHEET:
		case SURFACE_METAL_BARREL:
		case SURFACE_METAL_DUMPSTER:
			return proto::kDigMetal;
		case SURFACE_CARPET:
		case SURFACE_STAIRSCARPET:
		case SURFACE_TRANSPARENT_CLOTH:
			return proto::kDigCloth;
		default:
			break;
		}
		// Procedural surfaces (SURFACE_P_*): mostly ground of some kind.
		if (a_surface >= SURFACE_P_SAND && a_surface <= SURFACE_P_SANDBEACH) {
			return proto::kDigSand;
		}
		if ((a_surface >= SURFACE_P_GRASS_SHORT && a_surface <= SURFACE_P_FLOWERBED) || (a_surface >= SURFACE_P_MARSH && a_surface <= SURFACE_P_GRASSSMALLTREES) ||
			a_surface == SURFACE_P_GRASSWEEDS || (a_surface >= SURFACE_P_FORESTSTUMPS && a_surface <= SURFACE_P_FORRESTLEAVES) || a_surface == SURFACE_P_FORRESTDRY ||
			a_surface == SURFACE_P_SPARSEFLOWERS || a_surface == SURFACE_P_CORNFIELD || (a_surface >= SURFACE_P_GRASSLIGHT && a_surface <= SURFACE_P_GRASSDIRTMIX)) {
			return proto::kDigGrass;
		}
		if (a_surface == SURFACE_P_WASTEGROUND || a_surface == SURFACE_P_DIRTROCKY || a_surface == SURFACE_P_DIRTWEEDS || a_surface == SURFACE_P_RIVEREDGE ||
			a_surface == SURFACE_P_JUNKYARDGRND || a_surface == SURFACE_P_DUMP || a_surface == SURFACE_P_BUILDINGSITE) {
			return proto::kDigDirt;
		}
		if (a_surface == SURFACE_P_MOUNTAIN || a_surface == SURFACE_P_DESERTROCKS || a_surface == SURFACE_P_RIVERBEDSTONE || a_surface == SURFACE_P_RUBBLE) {
			return proto::kDigStone;
		}
		if (a_surface >= SURFACE_P_UNDERWATERLUSH && a_surface <= SURFACE_P_RIVERBED) {
			return proto::kDigSand;
		}
		if (a_surface == SURFACE_P_RIVERBEDSHALLOW || a_surface == SURFACE_P_RIVERBEDWEEDS || a_surface == SURFACE_P_SEAWEED) {
			return proto::kDigMud;
		}
		if (a_surface == SURFACE_P_CONCRETE || a_surface == SURFACE_P_ROADSIDE || a_surface == SURFACE_P_ROADSIDEDES || a_surface == SURFACE_P_DOCKLANDS ||
			a_surface == SURFACE_P_INDUSTRIAL || a_surface == SURFACE_P_CONCRETELITTER || a_surface == SURFACE_P_ALLEYRUBISH || a_surface == SURFACE_P_AIRPORTGRND ||
			a_surface == SURFACE_P_POOLSIDE) {
			return proto::kDigCobble;
		}
		if (a_surface == SURFACE_P_INDUSTJETTY || (a_surface >= SURFACE_P_BEDROOMFLOOR && a_surface <= SURFACE_P_SKANKYFLOOR)) {
			return proto::kDigPlanks;
		}
		return proto::kDigStone;
	}

	bool IsLand(std::uint8_t a_surface)
	{
		switch (MaterialFor(a_surface)) {
		case proto::kDigGrass:
		case proto::kDigDirt:
		case proto::kDigMud:
		case proto::kDigSand:
		case proto::kDigGravel:
			return true;
		default:
			return a_surface == SURFACE_ROCK_DRY || a_surface == SURFACE_ROCK_WET || a_surface == SURFACE_STEEP_CLIFF || a_surface == SURFACE_ROCK_CLIFF ||
			       a_surface == SURFACE_P_MOUNTAIN || a_surface == SURFACE_P_DESERTROCKS;
		}
	}

	bool IsGround(std::uint8_t a_surface)
	{
		if (IsLand(a_surface)) {
			return true;
		}
		switch (a_surface) {
		case SURFACE_TARMAC:
		case SURFACE_TARMAC_FUCKED:
		case SURFACE_TARMAC_REALLYFUCKED:
		case SURFACE_PAVEMENT:
		case SURFACE_PAVEMENT_FUCKED:
		case SURFACE_PAINTED_GROUND:
		case SURFACE_CONCRETE_BEACH:
		case SURFACE_RAILTRACK:
		case SURFACE_P_ROADSIDE:
		case SURFACE_P_ROADSIDEDES:
		case SURFACE_P_DOCKLANDS:
		case SURFACE_P_INDUSTRIAL:
		case SURFACE_P_CONCRETELITTER:
		case SURFACE_P_ALLEYRUBISH:
		case SURFACE_P_AIRPORTGRND:
		case SURFACE_P_JUNKYARDPILES:
			return true;
		default:
			return false;
		}
	}

	void Install()
	{
		InstallPhysics();
		InstallMeshes();
	}

	void Update(const Vec3& a_playerMc, bool a_active)
	{
		UpdateBlockBodies(a_playerMc, a_active);
		UpdateMeshes(a_playerMc, a_active);
	}
}
