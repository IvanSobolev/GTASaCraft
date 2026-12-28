// GTA's peds, cars and bullets in a dug-up world (SkyCraft's DigPhysics.cpp, SkyCraft's NpcBlocks.cpp).
//  - Contacts with a building's collision inside a dug block are dropped (CCollision's col model,
//    line of sight and vertical line tests), so the ground that was dug away holds nobody up any
//    more: peds and cars fall into holes, shots go through.
//  - Minecraft's solid blocks (proto::kRenSolids) near the player are GTA collision: one invisible
//    building per 16-block section, its col model the section's blocks merged into boxes. GTA's own
//    physics then stands peds and cars on them and stops them at them.
#include "Dig.h"

#include "safetyhook.hpp"

#include "plugin.h"
#include "CBuilding.h"
#include "CColModel.h"
#include "CCollision.h"
#include "CGame.h"
#include "CAtomicModelInfo.h"
#include "CModelInfo.h"
#include "CWorld.h"
#include "enums/eModelInfoType.h"
#include "enums/eSurfaceType.h"

#include <map>
#include <unordered_set>

namespace gtacraft::Dig
{
	namespace
	{
		constexpr float kIntoSurface = 0.05f;  // blocks: a contact point belongs to the block behind it

		std::unordered_set<const void*> diggableModels;  // CColModel* of buildings near the player

		safetyhook::InlineHook colModelsHook, lineOfSightHook, verticalLineHook, storedPolyHook;

		// A contact on a building's surface (normal out of it) inside a dug block?
		bool InDug(const CColPoint& a_point, float a_sign)
		{
			const CVector& p = a_point.m_vecPoint;
			const CVector& n = a_point.m_vecNormal;
			const float    gx = p.x - n.x * kIntoSurface * a_sign, gy = p.y - n.y * kIntoSurface * a_sign, gz = p.z - n.z * kIntoSurface * a_sign;
			// GTA (x, y, z up) -> Minecraft (x, y = z, z = -y).
			return IsDugAt(gx, gz, -gy);
		}

		bool Diggable(const CColModel& a_model)
		{
			return Any() && diggableModels.contains(&a_model);
		}

		int __cdecl ProcessColModels(const CMatrix& a_m1, CColModel& a_c1, const CMatrix& a_m2, CColModel& a_c2, CColPoint* a_points, CColPoint* a_linePoints,
			float* a_lineDists, bool a_arg7)
		{
			const bool dig2 = Diggable(a_c2), dig1 = !dig2 && Diggable(a_c1);
			if (!dig1 && !dig2) {
				return colModelsHook.ccall<int>(&a_m1, &a_c1, &a_m2, &a_c2, a_points, a_linePoints, a_lineDists, a_arg7);
			}
			// The normals point out of the second model, towards the first.
			const float sign = dig2 ? 1.0f : -1.0f;
			const int   lines = a_c1.m_pColData ? a_c1.m_pColData->m_nNumLines : 0;
			float       before[256];
			const int   saved = std::min(lines, 256);
			if (a_lineDists) {
				std::memcpy(before, a_lineDists, sizeof(float) * saved);
			}
			int count = colModelsHook.ccall<int>(&a_m1, &a_c1, &a_m2, &a_c2, a_points, a_linePoints, a_lineDists, a_arg7);
			int kept = 0;
			for (int i = 0; i < count; ++i) {
				if (!InDug(a_points[i], sign)) {
					if (kept != i) {
						a_points[kept] = a_points[i];
					}
					++kept;
				}
			}
			if (a_lineDists && a_linePoints) {
				for (int i = 0; i < saved; ++i) {
					if (a_lineDists[i] < before[i] && InDug(a_linePoints[i], sign)) {
						a_lineDists[i] = before[i];  // nothing hit along this line after all
					}
				}
			}
			return kept;
		}

		bool __cdecl ProcessLineOfSight(const CColLine& a_line, const CMatrix& a_m, CColModel& a_c, CColPoint& a_point, float& a_dist, bool a_seeThrough, bool a_shootThrough)
		{
			if (!Diggable(a_c)) {
				return lineOfSightHook.ccall<bool>(&a_line, &a_m, &a_c, &a_point, &a_dist, a_seeThrough, a_shootThrough);
			}
			const CColPoint point = a_point;
			const float     dist = a_dist;
			if (lineOfSightHook.ccall<bool>(&a_line, &a_m, &a_c, &a_point, &a_dist, a_seeThrough, a_shootThrough) && !InDug(a_point, 1.0f)) {
				return true;
			}
			a_point = point;
			a_dist = dist;
			return false;
		}

		bool __cdecl ProcessVerticalLine(const CColLine& a_line, const CMatrix& a_m, CColModel& a_c, CColPoint& a_point, float& a_dist, bool a_seeThrough, bool a_shootThrough,
			CStoredCollPoly* a_poly)
		{
			if (!Diggable(a_c)) {
				return verticalLineHook.ccall<bool>(&a_line, &a_m, &a_c, &a_point, &a_dist, a_seeThrough, a_shootThrough, a_poly);
			}
			const CColPoint point = a_point;
			const float     dist = a_dist;
			CStoredCollPoly poly{};
			if (a_poly) {
				poly = *a_poly;
			}
			if (verticalLineHook.ccall<bool>(&a_line, &a_m, &a_c, &a_point, &a_dist, a_seeThrough, a_shootThrough, a_poly) && !InDug(a_point, 1.0f)) {
				return true;
			}
			a_point = point;
			a_dist = dist;
			if (a_poly) {
				*a_poly = poly;
			}
			return false;
		}

		// A ped's remembered ground triangle (it skips the full test while it still stands on it).
		bool __cdecl IsStoredPolyStillValidVerticalLine(const CVector& a_origin, float a_dist, CColPoint& a_point, CStoredCollPoly* a_poly)
		{
			if (!storedPolyHook.ccall<bool>(&a_origin, a_dist, &a_point, a_poly)) {
				return false;
			}
			if (Any() && InDug(a_point, 1.0f)) {
				if (a_poly) {
					a_poly->m_bIsActual = false;
				}
				return false;
			}
			return true;
		}

		// ---- Minecraft's blocks as GTA collision ------------------------------------------------

		constexpr int kMaxBodies = 96;
		constexpr int kRangeSections = 4;  // horizontally around the player
		constexpr int kRangeBelow = 2, kRangeAbove = 2;

		struct BlockBody
		{
			int                  modelId{ -1 };
			CColModel*           col{ nullptr };
			CCollisionData*      data{ nullptr };
			std::vector<CColBox> boxes;
			CBuilding*           building{ nullptr };
			std::uint64_t        key{ 0 };
			std::uint32_t        version{ 0 };
			std::uint64_t        lightGeneration{ 0 };  // GroundLightGeneration when placed
			bool                 lightGuessed{ false };  // some of its columns had no GTA ground seen yet
			int                  relit{ 0 };             // rebuilt since for that
			bool                 used{ false };
		};
		std::vector<BlockBody>                     bodies;
		std::unordered_set<const void*>            bodyEntities;
		std::unordered_map<std::uint64_t, std::uint32_t> sectionVersion;  // bumped by OnSolids
		bool                                       bodiesReady = false;
		int                                        bodiesArea = -1;
		std::uint64_t                              bodiesGeneration = 1;  // bumped whenever a body is placed or taken away

		std::uint64_t Key(int a_x, int a_y, int a_z)
		{
			return (std::uint64_t(std::uint32_t(a_x) & 0x3FFFFF) << 42) | (std::uint64_t(std::uint32_t(a_z) & 0x3FFFFF) << 20) | (std::uint64_t(std::uint32_t(a_y) & 0xFFFFF));
		}

		bool SetUpBodies()
		{
			// GTA's own store of atomic model infos is full (CModelInfo::AddAtomicModel crashes), so
			// ours live in our memory: copies of one of the game's plain atomic models (its vtable),
			// emptied, on model ids nothing uses (from the top: the game's own end well below). The
			// game never frees them: it only shuts down what's in its stores.
			const CBaseModelInfo* model = nullptr;
			for (int id = 0; id < CModelInfo::ms_modelInfoCount && !model; ++id) {
				auto* info = CModelInfo::ms_modelInfoPtrs[id];
				if (info && info->GetModelType() == MODEL_INFO_ATOMIC) {
					model = info;
				}
			}
			if (!model) {
				Log("dig: no atomic model info to copy; Minecraft's blocks aren't GTA collision");
				return false;
			}
			for (int id = CModelInfo::ms_modelInfoCount - 1; id > 15000 && int(bodies.size()) < kMaxBodies; --id) {
				if (CModelInfo::ms_modelInfoPtrs[id]) {
					continue;
				}
				auto* info = static_cast<CBaseModelInfo*>(::operator new(sizeof(CAtomicModelInfo)));
				std::memcpy(static_cast<void*>(info), model, sizeof(CAtomicModelInfo));
				info->m_nKey = 0;
				info->m_nRefCount = 0;
				info->m_nTxdIndex = -1;
				info->m_nAlpha = 255;
				info->m_nNum2dEffects = 0;
				info->m_n2dEffectIndex = -1;
				info->m_nObjectInfoIndex = -1;
				info->m_nFlags = 0;
				info->m_pRwObject = nullptr;
				CModelInfo::ms_modelInfoPtrs[id] = info;
				BlockBody body;
				body.modelId = id;
				body.col = static_cast<CColModel*>(::operator new(sizeof(CColModel)));
				std::memset(static_cast<void*>(body.col), 0, sizeof(CColModel));
				body.data = static_cast<CCollisionData*>(::operator new(sizeof(CCollisionData)));
				std::memset(static_cast<void*>(body.data), 0, sizeof(CCollisionData));
				body.col->m_pColData = body.data;
				body.col->m_nColSlot = 0;
				info->m_pColModel = body.col;
				info->bDoWeOwnTheColModel = false;
				info->m_fDrawDistance = 0.0f;  // never streamed (there is nothing to stream)
				bodies.push_back(std::move(body));
			}
			Log("dig: %u model ids for Minecraft's blocks as GTA collision", unsigned(bodies.size()));
			return !bodies.empty();
		}

		void Unplace(BlockBody& a_body)
		{
			if (a_body.building) {
				++bodiesGeneration;
				CWorld::Remove(a_body.building);
				bodyEntities.erase(a_body.building);
				delete a_body.building;
				a_body.building = nullptr;
			}
			a_body.used = false;
		}

		// The light GTA gives what stands on a block (tColLighting: day | night << 4): the GTA ground
		// once over its column, dimmed by Minecraft's sky light on top of it, at least its block light.
		std::uint8_t BlockLighting(int a_x, int a_z, int a_top, bool& a_guessed)
		{
			static std::uint8_t lastGround = 0x7C;  // until any GTA ground was seen: day 12, night 7
			std::uint8_t ground = lastGround;
			if (GroundLightAt(a_x, a_z, ground)) {
				lastGround = ground;
			} else {
				a_guessed = true;
			}
			const float sky = a_top >= 0 ? float(a_top >> 4) / 15.0f : 1.0f;
			const int   block = a_top >= 0 ? (a_top & 15) : 0;
			const int   day = std::max(int(std::lround(float(ground & 15) * sky)), block);
			const int   night = std::max(int(std::lround(float(ground >> 4) * sky)), block);
			return std::uint8_t(std::min(day, 15) | std::min(night, 15) << 4);
		}

		// The section's solid blocks, merged into boxes, as this body's col model; placed in the world.
		void Place(BlockBody& a_body, int a_sx, int a_sy, int a_sz, std::uint32_t a_version)
		{
			Unplace(a_body);
			// Blocks grouped by the light on top of their stack: boxes only merge within one light.
			std::map<std::uint8_t, std::vector<Clip::Cube>> cubes;
			bool guessed = false;
			for (int z = 0; z < 16; ++z) {
				for (int x = 0; x < 16; ++x) {
					const int wx = a_sx * 16 + x, wz = a_sz * 16 + z;
					int top = -2;  // -2: not known yet for this stack
					for (int y = 15; y >= 0; --y) {
						const int wy = a_sy * 16 + y;
						if (!SolidAt(wx, wy, wz)) {
							top = -2;
							continue;
						}
						if (const int t = TopLightAt(wx, wy, wz); t >= 0) {
							top = t;
						} else if (top == -2) {
							// The stack goes on up into the section above: the light on its top there.
							top = -1;
							for (int up = wy + 1; up < wy + 32 && SolidAt(wx, up, wz); ++up) {
								if (const int t2 = TopLightAt(wx, up, wz); t2 >= 0) {
									top = t2;
									break;
								}
							}
						}
						cubes[BlockLighting(wx, wz, top, guessed)].push_back({ x, y, z });
					}
				}
			}
			a_body.key = Key(a_sx, a_sy, a_sz);
			a_body.version = a_version;
			a_body.lightGuessed = guessed;
			a_body.lightGeneration = GroundLightGeneration();
			a_body.used = true;
			if (cubes.empty()) {
				return;
			}
			std::vector<std::pair<Clip::Box, std::uint8_t>> merged;
			for (const auto& [lighting, group] : cubes) {
				for (const auto& box : Clip::Merge(group)) {
					merged.emplace_back(box, lighting);
				}
			}
			a_body.boxes.assign(std::min<std::size_t>(merged.size(), 0xFFFF), CColBox{});
			CVector lo(FLT_MAX, FLT_MAX, FLT_MAX), hi(-FLT_MAX, -FLT_MAX, -FLT_MAX);
			for (std::size_t i = 0; i < a_body.boxes.size(); ++i) {
				const auto& m = merged[i].first;
				auto&       b = a_body.boxes[i];
				// Section-local Minecraft -> GTA, relative to the section's corner (x, -z, y).
				b.m_vecMin = CVector(m.lo[0] + Clip::kSlop, -(m.hi[2] - Clip::kSlop), m.lo[1] + Clip::kSlop);
				b.m_vecMax = CVector(m.hi[0] - Clip::kSlop, -(m.lo[2] + Clip::kSlop), m.hi[1] - Clip::kSlop);
				b.m_nMaterial = SURFACE_ROCK_DRY;
				b.m_nFlags = 0;
				b.m_nLighting = merged[i].second;  // was 0: peds standing on it were lit as in a pitch-black cellar
				b.m_nLight = 0;
				lo.x = std::min(lo.x, b.m_vecMin.x), lo.y = std::min(lo.y, b.m_vecMin.y), lo.z = std::min(lo.z, b.m_vecMin.z);
				hi.x = std::max(hi.x, b.m_vecMax.x), hi.y = std::max(hi.y, b.m_vecMax.y), hi.z = std::max(hi.z, b.m_vecMax.z);
			}
			auto* data = a_body.data;
			data->m_nNumBoxes = static_cast<unsigned short>(a_body.boxes.size());
			data->m_pBoxes = a_body.boxes.data();
			data->m_nFlags.bNotEmpty = 1;
			auto* col = a_body.col;
			col->m_boundBox.m_vecMin = lo;
			col->m_boundBox.m_vecMax = hi;
			col->m_boundSphere.m_vecCenter = CVector((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f);
			col->m_boundSphere.m_fRadius = std::sqrt((hi.x - lo.x) * (hi.x - lo.x) + (hi.y - lo.y) * (hi.y - lo.y) + (hi.z - lo.z) * (hi.z - lo.z)) * 0.5f;
			col->m_bHasCollisionVolumes = 1;

			auto* building = new CBuilding();
			building->SetModelIndexNoCreate(a_body.modelId);
			building->m_placement.m_vPosn = CVector(float(a_sx * 16), float(-a_sz * 16), float(a_sy * 16));
			building->m_placement.m_fHeading = 0.0f;
			building->m_nAreaCode = static_cast<unsigned char>(CGame::currArea);
			building->bUsesCollision = true;
			building->bIsVisible = false;
			building->bDontStream = true;
			building->bStreamingDontDelete = true;
			CWorld::Add(building);
			a_body.building = building;
			++bodiesGeneration;
			bodyEntities.insert(building);
		}

		// ---- Minecraft's blocks in GTA's lines of sight --------------------------------------------
		// The bodies above only cover the sections nearest the player, so a ped further off (a cop
		// down the street) looked at CJ and mobs straight through a wall of blocks. GTA's world line
		// tests (peds seeing and aiming, bullets) also walk Minecraft's blocks themselves.

		safetyhook::InlineHook losClearHook, worldLosHook;

		// The first solid Minecraft block along a_from -> a_to (GTA coords), as a fraction of the line,
		// with its face's normal (GTA). The blocks the ends are in don't count (an eye or a target
		// sunk a little into one).
		bool BlockOnLine(const CVector& a_from, const CVector& a_to, float& a_t, CVector& a_normal, int a_cell[3])
		{
			if (SolidSections() == 0) {
				return false;
			}
			// GTA (x, y, z up) -> Minecraft (x, y = z, z = -y).
			const float p[3] = { a_from.x, a_from.z, -a_from.y };
			const float q[3] = { a_to.x, a_to.z, -a_to.y };
			int         cell[3], end[3], step[3];
			float       tMax[3], tDelta[3];
			for (int k = 0; k < 3; ++k) {
				const float d = q[k] - p[k];
				cell[k] = int(std::floor(p[k]));
				end[k] = int(std::floor(q[k]));
				step[k] = d > 0.0f ? 1 : d < 0.0f ? -1 : 0;
				tDelta[k] = step[k] ? 1.0f / std::fabs(d) : FLT_MAX;
				tMax[k] = step[k] > 0 ? (float(cell[k] + 1) - p[k]) / d : step[k] < 0 ? (p[k] - float(cell[k])) / -d : FLT_MAX;
			}
			for (int i = 0; i < 1024; ++i) {
				const int axis = tMax[0] < tMax[1] ? (tMax[0] < tMax[2] ? 0 : 2) : (tMax[1] < tMax[2] ? 1 : 2);
				if (tMax[axis] > 1.0f) {
					return false;
				}
				cell[axis] += step[axis];
				a_t = tMax[axis];
				tMax[axis] += tDelta[axis];
				if (cell[0] == end[0] && cell[1] == end[1] && cell[2] == end[2]) {
					return false;
				}
				if (SolidAt(cell[0], cell[1], cell[2])) {
					float n[3] = { 0.0f, 0.0f, 0.0f };
					n[axis] = float(-step[axis]);
					a_normal = CVector(n[0], -n[2], n[1]);
					std::memcpy(a_cell, cell, sizeof(cell));
					return true;
				}
			}
			return false;
		}

		bool __cdecl WorldLineOfSightClear(const CVector& a_origin, const CVector& a_target, bool a_buildings, bool a_vehicles, bool a_peds, bool a_objects, bool a_dummies,
			bool a_seeThrough, bool a_cameraIgnore)
		{
			if (!losClearHook.ccall<bool>(&a_origin, &a_target, a_buildings, a_vehicles, a_peds, a_objects, a_dummies, a_seeThrough, a_cameraIgnore)) {
				return false;
			}
			float   t;
			CVector normal;
			int     cell[3];
			return !(a_buildings && BlockOnLine(a_origin, a_target, t, normal, cell));
		}

		bool __cdecl WorldProcessLineOfSight(const CVector& a_origin, const CVector& a_target, CColPoint& a_point, CEntity*& a_entity, bool a_buildings, bool a_vehicles, bool a_peds,
			bool a_objects, bool a_dummies, bool a_seeThrough, bool a_cameraIgnore, bool a_shootThrough)
		{
			const bool hit = worldLosHook.ccall<bool>(&a_origin, &a_target, &a_point, &a_entity, a_buildings, a_vehicles, a_peds, a_objects, a_dummies, a_seeThrough,
				a_cameraIgnore, a_shootThrough);
			float   t;
			CVector normal;
			int     cell[3];
			if (!a_buildings || !BlockOnLine(a_origin, a_target, t, normal, cell)) {
				return hit;
			}
			const CVector at = a_origin + (a_target - a_origin) * t;
			if (hit && (a_point.m_vecPoint - a_origin).Magnitude() <= (at - a_origin).Magnitude() + 0.01f) {
				return true;  // GTA's hit is nearer
			}
			// The hit's entity: the block's body, else any body (callers expect one); none placed at all
			// (no blocks near the player): GTA's own answer.
			CEntity* body = nullptr;
			const std::uint64_t key = Key(cell[0] >> 4, cell[1] >> 4, cell[2] >> 4);
			for (const auto& b : bodies) {
				if (b.used && b.building) {
					body = b.building;
					if (b.key == key) {
						break;
					}
				}
			}
			if (!body) {
				return hit;
			}
			a_point = CColPoint{};
			a_point.m_vecPoint = at;
			a_point.m_vecNormal = normal;
			a_point.m_nSurfaceTypeA = SURFACE_DEFAULT;
			a_point.m_nSurfaceTypeB = SURFACE_ROCK_DRY;
			a_entity = body;
			return true;
		}
	}

	std::uint64_t BlockBodiesGeneration()
	{
		return bodiesGeneration;
	}

	void CollectBlockBoxes(std::vector<BlockBox>& a_out)
	{
		a_out.clear();
		for (const auto& body : bodies) {
			if (!body.used || !body.building) {
				continue;
			}
			const CVector at = body.building->m_placement.m_vPosn;
			for (const auto& b : body.boxes) {
				a_out.push_back({ { at.x + b.m_vecMin.x, at.y + b.m_vecMin.y, at.z + b.m_vecMin.z }, { at.x + b.m_vecMax.x, at.y + b.m_vecMax.y, at.z + b.m_vecMax.z } });
			}
		}
	}

	bool IsBlockBody(const void* a_entity)
	{
		return !bodyEntities.empty() && bodyEntities.contains(a_entity);
	}

	void SetDiggableModels(std::vector<const void*>&& a_colModels)
	{
		diggableModels.clear();
		diggableModels.insert(a_colModels.begin(), a_colModels.end());
	}

	void NoteSolidsChanged(std::int32_t a_sx, std::int32_t a_sy, std::int32_t a_sz)
	{
		++sectionVersion[Key(a_sx, a_sy, a_sz)];
	}

	void ClearBlockBodies()
	{
		for (auto& body : bodies) {
			Unplace(body);
		}
		sectionVersion.clear();
	}

	void InstallPhysics()
	{
		colModelsHook = safetyhook::create_inline(reinterpret_cast<void*>(0x4185C0), reinterpret_cast<void*>(&ProcessColModels));
		lineOfSightHook = safetyhook::create_inline(reinterpret_cast<void*>(0x417950), reinterpret_cast<void*>(&ProcessLineOfSight));
		verticalLineHook = safetyhook::create_inline(reinterpret_cast<void*>(0x417BF0), reinterpret_cast<void*>(&ProcessVerticalLine));
		storedPolyHook = safetyhook::create_inline(reinterpret_cast<void*>(0x414D70), reinterpret_cast<void*>(&IsStoredPolyStillValidVerticalLine));
		losClearHook = safetyhook::create_inline(reinterpret_cast<void*>(0x56A490), reinterpret_cast<void*>(&WorldLineOfSightClear));
		worldLosHook = safetyhook::create_inline(reinterpret_cast<void*>(0x56BA00), reinterpret_cast<void*>(&WorldProcessLineOfSight));
		Log("dig: collision hooks %s %s %s %s, block sight %s %s", colModelsHook ? "ok" : "FAILED", lineOfSightHook ? "ok" : "FAILED", verticalLineHook ? "ok" : "FAILED",
			storedPolyHook ? "ok" : "FAILED", losClearHook ? "ok" : "FAILED", worldLosHook ? "ok" : "FAILED");
	}

	void UpdateBlockBodies(const Vec3& a_playerMc, bool a_active)
	{
		if (!a_active || CGame::currArea != bodiesArea) {
			ClearBlockBodies();
			bodiesArea = CGame::currArea;
			if (!a_active) {
				return;
			}
		}
		if (!bodiesReady) {
			bodiesReady = true;
			if (!SetUpBodies()) {
				return;
			}
		}
		if (bodies.empty()) {
			return;
		}
		const int psx = int(std::floor(a_playerMc.x)) >> 4, psy = int(std::floor(a_playerMc.y)) >> 4, psz = int(std::floor(a_playerMc.z)) >> 4;
		// The sections around the player with blocks in them, nearest first.
		struct Want
		{
			int           sx, sy, sz, dist;
			std::uint32_t version;
		};
		std::vector<Want> wants;
		for (int dy = -kRangeBelow; dy <= kRangeAbove; ++dy) {
			for (int dz = -kRangeSections; dz <= kRangeSections; ++dz) {
				for (int dx = -kRangeSections; dx <= kRangeSections; ++dx) {
					const int sx = psx + dx, sy = psy + dy, sz = psz + dz;
					const auto it = sectionVersion.find(Key(sx, sy, sz));
					if (it == sectionVersion.end()) {
						continue;
					}
					bool any = false;
					for (int y = 0; y < 16 && !any; ++y) {
						for (int z = 0; z < 16 && !any; ++z) {
							for (int x = 0; x < 16 && !any; ++x) {
								any = SolidAt(sx * 16 + x, sy * 16 + y, sz * 16 + z);
							}
						}
					}
					if (any) {
						wants.push_back({ sx, sy, sz, dx * dx + dz * dz + dy * dy * 2, it->second });
					}
				}
			}
		}
		std::sort(wants.begin(), wants.end(), [](const Want& a, const Want& b) { return a.dist < b.dist; });
		if (wants.size() > bodies.size()) {
			wants.resize(bodies.size());
		}
		std::unordered_map<std::uint64_t, const Want*> wanted;
		for (const auto& w : wants) {
			wanted[Key(w.sx, w.sy, w.sz)] = &w;
		}
		// Keep bodies still wanted (rebuilt if their section changed), free the rest.
		int relit = 0;  // rebuilt only for GTA ground light seen since: a couple a frame
		for (auto& body : bodies) {
			if (!body.used) {
				continue;
			}
			const auto it = wanted.find(body.key);
			if (it == wanted.end()) {
				Unplace(body);
				continue;
			}
			const Want* w = it->second;
			if (w->version != body.version) {
				Place(body, w->sx, w->sy, w->sz, w->version);
				body.relit = 0;
			} else if (body.lightGuessed && body.lightGeneration != GroundLightGeneration() && body.relit < 3 && relit < 2) {
				// A few tries, not forever: columns over water or air never get GTA ground.
				++relit;
				Place(body, w->sx, w->sy, w->sz, w->version);
				++body.relit;
			}
			wanted.erase(it);
		}
		int placed = 0;
		for (auto& [key, w] : wanted) {
			for (auto& body : bodies) {
				if (!body.used) {
					Place(body, w->sx, w->sy, w->sz, w->version);
					body.relit = 0;
					break;
				}
			}
			if (++placed >= 8) {
				break;  // a few a frame
			}
		}
	}
}
