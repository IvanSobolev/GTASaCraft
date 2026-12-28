#include "Collision.h"

#include "Dig.h"
#include "Link.h"

#include "plugin.h"
#include "CBuilding.h"
#include "CColModel.h"
#include "CGame.h"
#include "CModelInfo.h"
#include "CObject.h"
#include "CPools.h"
#include "eSurfaceType.h"

namespace gtacraft
{
	namespace
	{
		constexpr int   kRadius = 5;   // regions around the player horizontally
		constexpr int   kBelow = 3;    // regions below the player
		constexpr int   kAbove = 4;    // regions above the player (the land over a deep hole)
		constexpr int   kGrid = Collision::kRegionSize * 8;  // voxels per region edge (64)
		constexpr DWORD kRefreshNearMs = 1000;  // re-send regions next to the player (doors, moved objects)
		constexpr int   kMaxHarvestsPerFrame = 3;
		constexpr float kSteepMin = 0.1f;    // |n.y| below this is a wall: keep it fine-grained
		constexpr float kSteepMax = 0.643f;  // |n.y| below this (steeper than ~50 deg) gets block-coarsened
		constexpr float kPrimMargin = 0.5f;  // voxels; lets thin primitives still register
		constexpr int   kAllAreas = 13;      // GTA's "visible in every interior" area code
		constexpr float kFloorReach = 2.0f;  // blocks: a floor this near the ground's height is ground
		constexpr int   kGroundSpread = 4;   // columns: the ground is the lowest floor this near
		constexpr float kFloorGap = 1.5f;    // blocks: a floor this far under another makes it a roof or deck
		constexpr float kFloorUp = 0.3f;     // a surface facing up at least this much can be a floor
		constexpr float kFloorBelow = 16.0f;  // blocks under a region whose floors tell its ground's height
		constexpr float kLandAbove = 32.0f;   // blocks over a region whose land makes it underground (Java's BEDROCK_DEPTH, and more)
		constexpr float kDeckThick = 5.0f;    // blocks: a surface facing down this near under the ground is its underside
		                                      // (Los Santos' overpasses are ~3.7 thick: Ganton's, by Grove Street)
		constexpr std::uint32_t kTriBuilding = 1u << 30;  // ours, never sent: from a building's mesh

		inline void Sub(const float* a, const float* b, float* o) { o[0] = a[0] - b[0], o[1] = a[1] - b[1], o[2] = a[2] - b[2]; }
		inline void Cross(const float* a, const float* b, float* o)
		{
			o[0] = a[1] * b[2] - a[2] * b[1];
			o[1] = a[2] * b[0] - a[0] * b[2];
			o[2] = a[0] * b[1] - a[1] * b[0];
		}
		inline float Dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

		bool Finite(const float* a_v, int a_n)
		{
			for (int i = 0; i < a_n; ++i) {
				if (!std::isfinite(a_v[i]) || std::fabs(a_v[i]) > 1.0e6f) {
					return false;
				}
			}
			return true;
		}

		bool IsStairs(std::uint8_t a_surface)
		{
			return a_surface == SURFACE_STAIRSWOOD || a_surface == SURFACE_STAIRSSTONE || a_surface == SURFACE_STAIRSMETAL || a_surface == SURFACE_STAIRSCARPET;
		}

		bool Overlaps(const float* a_lo, const float* a_hi, const float* b_lo, const float* b_hi)
		{
			return a_lo[0] <= b_hi[0] && a_hi[0] >= b_lo[0] && a_lo[1] <= b_hi[1] && a_hi[1] >= b_lo[1] && a_lo[2] <= b_hi[2] && a_hi[2] >= b_lo[2];
		}

		// GTA world point/direction -> Minecraft space.
		inline void ToMc(const float* a_g, float* a_out)
		{
			a_out[0] = a_g[0];
			a_out[1] = a_g[2];
			a_out[2] = -a_g[1];
		}

		// m: right, forward, up, position (GTA's CMatrix columns: right, "up" = forward, "at" = up).
		inline void Xf(const float* m, float x, float y, float z, float* a_out)
		{
			for (int i = 0; i < 3; ++i) {
				a_out[i] = m[i] * x + m[3 + i] * y + m[6 + i] * z + m[9 + i];
			}
		}

		bool AxisTest(const float* v0, const float* v1, const float* v2, const float* axis, float h)
		{
			const float p0 = Dot(v0, axis), p1 = Dot(v1, axis), p2 = Dot(v2, axis);
			const float mn = std::min({ p0, p1, p2 }), mx = std::max({ p0, p1, p2 });
			const float r = h * (std::fabs(axis[0]) + std::fabs(axis[1]) + std::fabs(axis[2]));
			return !(mn > r || mx < -r);
		}

		// Box centred at c with half-size h (all axes) vs triangle a/b/c with face normal n
		// (Akenine-Moller separating axis test), voxel units.
		bool TriBoxOverlap(const float* c, float h, const float* ta, const float* tb, const float* tc, const float* n)
		{
			float v0[3], v1[3], v2[3];
			Sub(ta, c, v0);
			Sub(tb, c, v1);
			Sub(tc, c, v2);
			for (int i = 0; i < 3; ++i) {
				const float mn = std::min({ v0[i], v1[i], v2[i] }), mx = std::max({ v0[i], v1[i], v2[i] });
				if (mn > h || mx < -h) {
					return false;
				}
			}
			const float d = Dot(n, v0);
			const float r = h * (std::fabs(n[0]) + std::fabs(n[1]) + std::fabs(n[2]));
			if (std::fabs(d) > r) {
				return false;
			}
			float e[3][3];
			Sub(v1, v0, e[0]);
			Sub(v2, v1, e[1]);
			Sub(v0, v2, e[2]);
			static constexpr float kAxes[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
			for (auto& edge : e) {
				for (auto& unit : kAxes) {
					float axis[3];
					Cross(edge, unit, axis);
					if (!AxisTest(v0, v1, v2, axis, h)) {
						return false;
					}
				}
			}
			return true;
		}

		// The height of a triangle (Minecraft coords) at (x, z), or NaN outside it.
		float HeightAt(const float* a_v, float a_x, float a_z)
		{
			const float* a = a_v;
			const float* b = a_v + 3;
			const float* c = a_v + 6;
			const float  det = (b[0] - a[0]) * (c[2] - a[2]) - (c[0] - a[0]) * (b[2] - a[2]);
			if (std::fabs(det) < 1e-9f) {
				return NAN;
			}
			const float u = ((a_x - a[0]) * (c[2] - a[2]) - (c[0] - a[0]) * (a_z - a[2])) / det;
			const float v = ((b[0] - a[0]) * (a_z - a[2]) - (a_x - a[0]) * (b[2] - a[2])) / det;
			if (u < -1e-4f || v < -1e-4f || u + v > 1.0001f) {
				return NAN;
			}
			return a[1] + u * (b[1] - a[1]) + v * (c[1] - a[1]);
		}

		std::uint64_t RegionKey(int a_x, int a_y, int a_z)
		{
			return (std::uint64_t(std::uint32_t(a_x) & 0x1FFFFF) << 42) | (std::uint64_t(std::uint32_t(a_y) & 0x1FFFFF) << 21) | (std::uint32_t(a_z) & 0x1FFFFF);
		}

	}

	Collision& Collision::Get()
	{
		static Collision instance;
		return instance;
	}

	void Collision::Start()
	{
		for (int dx = -kRadius; dx <= kRadius; ++dx) {
			for (int dz = -kRadius; dz <= kRadius; ++dz) {
				for (int dy = -kBelow; dy <= kAbove; ++dy) {
					offsets_.push_back({ dx, dy, dz });
				}
			}
		}
		std::sort(offsets_.begin(), offsets_.end(), [](const auto& a, const auto& b) {
			return a[0] * a[0] + a[2] * a[2] + a[1] * a[1] * 2 < b[0] * b[0] + b[2] * b[2] + b[1] * b[1] * 2;
		});
		worker_ = std::thread([this] { WorkerLoop(); });
		worker_.detach();
	}

	void Collision::Reset(std::uint32_t a_epoch)
	{
		epoch_ = a_epoch;
		harvested_.clear();
		std::scoped_lock lock(mutex_);
		queue_.clear();
		Job job{};
		job.clear = true;
		job.epoch = a_epoch;
		queue_.push_back(std::move(job));
		cv_.notify_one();
	}

	bool Collision::Ready(const Vec3& a_mc) const
	{
		const int rx = static_cast<int>(std::floor(a_mc.x / kRegionSize));
		const int ry = static_cast<int>(std::floor(a_mc.y / kRegionSize));
		const int rz = static_cast<int>(std::floor(a_mc.z / kRegionSize));
		return harvested_.contains(RegionKey(rx, ry, rz)) && harvested_.contains(RegionKey(rx, ry - 1, rz));
	}

	void Collision::Update(const Vec3& a_playerMc)
	{
		const int  prx = static_cast<int>(std::floor(a_playerMc.x / kRegionSize));
		const int  pry = static_cast<int>(std::floor(a_playerMc.y / kRegionSize));
		const int  prz = static_cast<int>(std::floor(a_playerMc.z / kRegionSize));
		const DWORD now = ::GetTickCount();

		int  done = 0;
		bool gathered = false;
		// Regions around blocks just dug: their collision changed.
		while (!urgent_.empty() && done < kMaxHarvestsPerFrame * 2) {
			const auto r = urgent_.back();
			urgent_.pop_back();
			if (std::abs(r[0] - prx) > kRadius + 1 || std::abs(r[2] - prz) > kRadius + 1 || r[1] - pry < -kBelow - 1 || r[1] - pry > kAbove + 1) {
				harvested_.erase(RegionKey(r[0], r[1], r[2]));  // far away: sent again whenever it's needed
				continue;
			}
			if (!gathered) {
				GatherBodies(a_playerMc);
				gathered = true;
			}
			Harvest(r[0], r[1], r[2]);
			harvested_[RegionKey(r[0], r[1], r[2])] = now;
			++done;
		}
		for (const auto& o : offsets_) {
			const int  rx = prx + o[0], ry = pry + o[1], rz = prz + o[2];
			const auto key = RegionKey(rx, ry, rz);
			const auto it = harvested_.find(key);
			const bool isNear = std::abs(o[0]) <= 1 && std::abs(o[2]) <= 1 && o[1] >= -1 && o[1] <= 0;
			if (it != harvested_.end() && !(isNear && now - it->second > kRefreshNearMs)) {
				continue;
			}
			if (!gathered) {
				GatherBodies(a_playerMc);
				gathered = true;
			}
			Harvest(rx, ry, rz);
			harvested_[key] = now;
			if (++done >= kMaxHarvestsPerFrame) {
				break;
			}
		}
		if (harvested_.size() > offsets_.size() * 4) {
			harvested_.clear();  // bound memory: far regions are sent again whenever they're needed
		}
	}

	void Collision::DigChanged(const std::vector<std::array<int, 3>>& a_blocks)
	{
		auto floorDiv = [](int v) { return v >= 0 ? v / kRegionSize : -((-v + kRegionSize - 1) / kRegionSize); };
		std::unordered_set<std::uint64_t> queued;
		for (const auto& r : urgent_) {
			queued.insert(RegionKey(r[0], r[1], r[2]));
		}
		for (const auto& b : a_blocks) {
			// Triangles are sent with every region they come within half a block of.
			for (int rx = floorDiv(b[0] - 1); rx <= floorDiv(b[0] + 1); ++rx) {
				for (int ry = floorDiv(b[1] - 1); ry <= floorDiv(b[1] + 1); ++ry) {
					for (int rz = floorDiv(b[2] - 1); rz <= floorDiv(b[2] + 1); ++rz) {
						if (queued.insert(RegionKey(rx, ry, rz)).second) {
							urgent_.push_back({ rx, ry, rz });
						}
					}
				}
			}
		}
	}

	void Collision::GatherBodies(const Vec3& a_center)
	{
		bodies_.clear();
		std::vector<const void*> diggable;
		const float reach = float((kRadius + 1) * kRegionSize);
		const float cx = static_cast<float>(a_center.x), cy = static_cast<float>(-a_center.z);  // GTA x/y of the centre
		const int   area = CGame::currArea;

		auto add = [&](CEntity* a_entity, bool a_diggable) {
			if (!a_entity || !a_entity->bUsesCollision) {
				return;
			}
			if (a_entity->m_nAreaCode != area && a_entity->m_nAreaCode != kAllAreas) {
				return;
			}
			const int index = a_entity->m_nModelIndex;
			if (index < 0) {
				return;
			}
			auto* info = CModelInfo::ms_modelInfoPtrs[index];
			auto* model = info ? info->m_pColModel : nullptr;
			auto* data = model ? model->m_pColData : nullptr;
			if (!data) {
				return;
			}
			Body body{};
			body.colData = data;
			body.diggable = a_diggable;
			if (a_entity->m_matrix) {
				const CMatrix& m = *a_entity->m_matrix;
				const float    xf[12] = { m.right.x, m.right.y, m.right.z, m.up.x, m.up.y, m.up.z, m.at.x, m.at.y, m.at.z, m.pos.x, m.pos.y, m.pos.z };
				std::memcpy(body.m, xf, sizeof(xf));
			} else {
				const auto& p = a_entity->m_placement;
				const float c = std::cos(p.m_fHeading), s = std::sin(p.m_fHeading);
				const float xf[12] = { c, s, 0.0f, -s, c, 0.0f, 0.0f, 0.0f, 1.0f, p.m_vPosn.x, p.m_vPosn.y, p.m_vPosn.z };
				std::memcpy(body.m, xf, sizeof(xf));
			}
			if (!Finite(body.m, 12)) {
				return;
			}
			const float radius = model->m_boundSphere.m_fRadius;
			const float dx = body.m[9] - cx, dy = body.m[10] - cy;
			if (std::fabs(dx) > reach + radius || std::fabs(dy) > reach + radius) {
				return;
			}
			// World AABB from the model's bounding box corners.
			const auto& bb = model->m_boundBox;
			float       lo[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, hi[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
			for (int i = 0; i < 8; ++i) {
				float g[3], mc[3];
				Xf(body.m, (i & 1) ? bb.m_vecMax.x : bb.m_vecMin.x, (i & 2) ? bb.m_vecMax.y : bb.m_vecMin.y, (i & 4) ? bb.m_vecMax.z : bb.m_vecMin.z, g);
				ToMc(g, mc);
				for (int k = 0; k < 3; ++k) {
					lo[k] = std::min(lo[k], mc[k]);
					hi[k] = std::max(hi[k], mc[k]);
				}
			}
			if (!Finite(lo, 3) || !Finite(hi, 3)) {
				return;
			}
			std::memcpy(body.lo, lo, sizeof(lo));
			std::memcpy(body.hi, hi, sizeof(hi));
			bodies_.push_back(body);
			if (a_diggable) {
				diggable.push_back(model);
			}
		};

		if (auto* pool = CPools::ms_pBuildingPool) {
			for (int i = 0; i < pool->m_nSize; ++i) {
				CBuilding* building = pool->GetAt(i);
				// Minecraft's own blocks as GTA collision (DigPhysics.cpp): Minecraft has them already.
				if (building && !Dig::IsBlockBody(building)) {
					add(building, true);
				}
			}
		}
		// Objects (lamp posts, fences, bins) move and break in GTA: they stay. Not those GTA doesn't
		// draw (switched invisible, no model loaded, broken): for Minecraft they'd be invisible
		// blocks in the open, walked into and stood on.
		if (auto* pool = CPools::ms_pObjectPool) {
			for (int i = 0; i < pool->m_nSize; ++i) {
				CObject* object = pool->GetAt(i);
				if (object && object->bIsVisible && object->m_pRwObject && !object->m_nObjectFlags.bIsBroken) {
					add(object, false);
				}
			}
		}
		Dig::SetDiggableModels(std::move(diggable));
	}

	void Collision::Harvest(int a_rx, int a_ry, int a_rz)
	{
		Job job{};
		job.rx = a_rx;
		job.ry = a_ry;
		job.rz = a_rz;
		job.epoch = epoch_;
		const float lo[3] = { float(a_rx * kRegionSize) - 0.5f, float(a_ry * kRegionSize) - 0.5f, float(a_rz * kRegionSize) - 0.5f };
		const float hi[3] = { lo[0] + kRegionSize + 1.0f, lo[1] + kRegionSize + 1.0f, lo[2] + kRegionSize + 1.0f };
		// Triangles come from further down too: whether a floor has another under it (PromoteFloors).
		const float glo[3] = { lo[0], lo[1] - kFloorBelow, lo[2] };
		// ...and further up: the land over a region below it (Voxelize).
		const float ghi[3] = { hi[0], hi[1] + kLandAbove, hi[2] };

		for (const auto& body : bodies_) {
			if (!Overlaps(body.lo, body.hi, glo, ghi)) {
				continue;
			}
			const auto* data = static_cast<const CCollisionData*>(body.colData);
			// Triangles (most of GTA's world: terrain, buildings).
			if (data->m_pTriangles && data->m_pVertices) {
				for (int i = 0; i < data->m_nNumTriangles; ++i) {
					const auto& t = data->m_pTriangles[i];
					// GTA's triangles face out of their solid side clockwise (CColTrianglePlane: normal =
					// (c - a) x (b - a)); Minecraft's face out counter-clockwise, so b and c swap.
					const std::uint16_t idx[3] = { t.m_nVertA, t.m_nVertC, t.m_nVertB };
					Tri         tri{};
					float       tlo[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, thi[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
					for (int k = 0; k < 3; ++k) {
						const auto& cv = data->m_pVertices[idx[k]];
						float       g[3];
						Xf(body.m, cv.x / 128.0f, cv.y / 128.0f, cv.z / 128.0f, g);
						ToMc(g, tri.v + k * 3);
						for (int a = 0; a < 3; ++a) {
							tlo[a] = std::min(tlo[a], tri.v[k * 3 + a]);
							thi[a] = std::max(thi[a], tri.v[k * 3 + a]);
						}
					}
					if (Overlaps(tlo, thi, glo, ghi)) {
						// Only the ground: GTA's walls, fences and props are one-sided shells with nothing
						// behind them, so Minecraft would find "inside" in the open air behind them.
						// (Other floors of buildings at ground level join them on the worker: PromoteFloors.)
						if (body.diggable) {
							tri.flags = kTriBuilding | (std::uint32_t(Dig::MaterialFor(t.m_nMaterial)) << proto::kTriMaterialShift);
						}
						if (body.diggable && Dig::IsGround(t.m_nMaterial)) {
							tri.flags |= proto::kTriDiggable;
							float e1[3], e2[3], n[3];
							Sub(tri.v + 3, tri.v, e1);
							Sub(tri.v + 6, tri.v, e2);
							Cross(e1, e2, n);
							const float len = std::sqrt(Dot(n, n));
							if (len > 1e-9f && n[1] / len > 0.3f) {
								tri.flags |= proto::kTriTerrain;
								Dig::NoteGroundLight(tlo, thi, lo, hi, t.m_nLight);  // for Minecraft's blocks dug into it
							}
						}
						// A flight of stairs is one ramp in GTA's collision (its steps are only drawn), often
						// steeper than Minecraft walks up: walkable, never a wall (SkyCraft's Collision.cpp's
						// stair helpers). Unlike Skyrim's invisible ramps it's the only thing there, so it's
						// voxelized too: arrows and placed blocks still meet it.
						if (IsStairs(t.m_nMaterial)) {
							float e1[3], e2[3], n[3];
							Sub(tri.v + 3, tri.v, e1);
							Sub(tri.v + 6, tri.v, e2);
							Cross(e1, e2, n);
							const float len = std::sqrt(Dot(n, n));
							if (len > 1e-9f && n[1] / len > kFloorUp) {
								tri.flags |= proto::kTriStairHelper;
							}
						}
						job.tris.push_back(tri);
					}
				}
			}
			// Boxes: oriented by the entity's matrix.
			if (data->m_pBoxes) {
				float axes[3][3];
				for (int a = 0; a < 3; ++a) {
					ToMc(body.m + a * 3, axes[a]);
				}
				for (int i = 0; i < data->m_nNumBoxes; ++i) {
					const auto& b = data->m_pBoxes[i];
					Obb         obb{};
					obb.flags = body.diggable && Dig::IsGround(b.m_nMaterial) ? proto::kTriDiggable | (std::uint32_t(Dig::MaterialFor(b.m_nMaterial)) << proto::kTriMaterialShift) : 0;
					float       g[3];
					Xf(body.m, (b.m_vecMin.x + b.m_vecMax.x) * 0.5f, (b.m_vecMin.y + b.m_vecMax.y) * 0.5f, (b.m_vecMin.z + b.m_vecMax.z) * 0.5f, g);
					ToMc(g, obb.c);
					obb.half[0] = std::fabs(b.m_vecMax.x - b.m_vecMin.x) * 0.5f;
					obb.half[1] = std::fabs(b.m_vecMax.y - b.m_vecMin.y) * 0.5f;
					obb.half[2] = std::fabs(b.m_vecMax.z - b.m_vecMin.z) * 0.5f;
					std::memcpy(obb.axis, axes, sizeof(axes));
					float olo[3], ohi[3];
					for (int k = 0; k < 3; ++k) {
						const float ext = std::fabs(axes[0][k]) * obb.half[0] + std::fabs(axes[1][k]) * obb.half[1] + std::fabs(axes[2][k]) * obb.half[2];
						olo[k] = obb.c[k] - ext;
						ohi[k] = obb.c[k] + ext;
					}
					if (Finite(obb.c, 3) && obb.half[0] < 500.0f && obb.half[1] < 500.0f && obb.half[2] < 500.0f && Overlaps(olo, ohi, lo, hi)) {
						job.boxes.push_back(obb);
					}
				}
			}
			// Spheres (poles, bollards, rounded props).
			if (data->m_pSpheres) {
				for (int i = 0; i < data->m_nNumSpheres; ++i) {
					const auto& s = data->m_pSpheres[i];
					Sphere      sph{};
					sph.flags = body.diggable && Dig::IsGround(s.m_nMaterial) ? proto::kTriDiggable | (std::uint32_t(Dig::MaterialFor(s.m_nMaterial)) << proto::kTriMaterialShift) : 0;
					float       g[3];
					Xf(body.m, s.m_vecCenter.x, s.m_vecCenter.y, s.m_vecCenter.z, g);
					ToMc(g, sph.c);
					sph.r = s.m_fRadius;
					const float slo[3] = { sph.c[0] - sph.r, sph.c[1] - sph.r, sph.c[2] - sph.r };
					const float shi[3] = { sph.c[0] + sph.r, sph.c[1] + sph.r, sph.c[2] + sph.r };
					if (Finite(sph.c, 3) && sph.r > 0.0f && sph.r < 500.0f && Overlaps(slo, shi, lo, hi)) {
						job.spheres.push_back(sph);
					}
				}
			}
		}

		std::scoped_lock lock(mutex_);
		queue_.push_back(std::move(job));
		cv_.notify_one();
	}

	// ---- worker -----------------------------------------------------------------------------

	void Collision::WorkerLoop()
	{
		while (true) {
			Job job;
			{
				std::unique_lock lock(mutex_);
				cv_.wait(lock, [this] { return !queue_.empty(); });
				job = std::move(queue_.front());
				queue_.pop_front();
			}
			try {
				if (job.clear) {
					std::vector<std::uint8_t> payload(4);
					std::memcpy(payload.data(), &job.epoch, 4);
					Send(payload, proto::kColClear);
				} else if (job.epoch == epoch_.load()) {
					PromoteFloors(job);
					SendTriangles(job);
					Voxelize(job);
				}
			} catch (const std::exception& e) {
				Log("collision worker: %s", e.what());
			}
		}
	}

	void Collision::Send(const std::vector<std::uint8_t>& a_payload, proto::ColType a_type)
	{
		auto& link = Link::Get();
		for (int attempt = 0; attempt < 2000; ++attempt) {
			if (link.WriteCollision(a_type, a_payload.data(), static_cast<std::uint32_t>(a_payload.size()))) {
				return;
			}
			::Sleep(1);  // ring full: Minecraft is behind (or not running)
		}
		Log("collision ring stayed full; dropped a message");
	}

	// Boxes and spheres (as boxes) -> outward-facing triangles, plus the job's own triangles.
	void Collision::Triangulate(const Job& a_src, std::vector<Tri>& a_out)
	{
		a_out.insert(a_out.end(), a_src.tris.begin(), a_src.tris.end());
		std::uint32_t flags = 0;
		const float*  centre = nullptr;
		auto emit = [&](const float* a, const float* b, const float* c) {
			Tri   t{ { a[0], a[1], a[2], b[0], b[1], b[2], c[0], c[1], c[2] }, flags };
			float e1[3], e2[3], n[3], dir[3];
			Sub(b, a, e1);
			Sub(c, a, e2);
			Cross(e1, e2, n);
			for (int i = 0; i < 3; ++i) {
				dir[i] = (a[i] + b[i] + c[i]) / 3.0f - centre[i];
			}
			if (Dot(n, dir) < 0.0f) {
				std::swap_ranges(t.v + 3, t.v + 6, t.v + 6);
			}
			a_out.push_back(t);
		};
		auto quad = [&](const float* a, const float* b, const float* c, const float* d) {
			emit(a, b, c);
			emit(a, c, d);
		};
		auto box = [&](const float* c, const float (*axis)[3], const float* half) {
			float corner[8][3];
			for (int i = 0; i < 8; ++i) {
				const float sx = (i & 1) ? 1.0f : -1.0f, sy = (i & 2) ? 1.0f : -1.0f, sz = (i & 4) ? 1.0f : -1.0f;
				for (int k = 0; k < 3; ++k) {
					corner[i][k] = c[k] + axis[0][k] * half[0] * sx + axis[1][k] * half[1] * sy + axis[2][k] * half[2] * sz;
				}
			}
			quad(corner[0], corner[1], corner[3], corner[2]);
			quad(corner[4], corner[5], corner[7], corner[6]);
			quad(corner[0], corner[1], corner[5], corner[4]);
			quad(corner[2], corner[3], corner[7], corner[6]);
			quad(corner[0], corner[2], corner[6], corner[4]);
			quad(corner[1], corner[3], corner[7], corner[5]);
		};
		for (const auto& b : a_src.boxes) {
			flags = b.flags;
			centre = b.c;
			box(b.c, b.axis, b.half);
		}
		static constexpr float kUnit[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
		for (const auto& s : a_src.spheres) {
			flags = s.flags;
			centre = s.c;
			// The box inscribed in the sphere's horizontal circle, full height: round props are
			// thin, so this sits between the sphere's inner and outer box.
			const float half[3] = { s.r * 0.8f, s.r, s.r * 0.8f };
			box(s.c, kUnit, half);
		}
	}

	// GTA's ground is a single surface with gaps where buildings, walls and props stand on it, and
	// nothing under it. Minecraft fills a hole's sides and floor with blocks only where it finds land
	// above (kTriTerrain), so next to a wall it would leave the cells under the ground open, down to
	// the void. The gaps get land of their own: ghost terrain (no collision, only "what's under the
	// ground") at the height of the ground around them.
	bool Collision::GroundHeights(const Job& a_job, const std::vector<Tri>& a_tris, Heights& a_out)
	{
		constexpr int N = Heights::N;
		const int     x0 = a_job.rx * kRegionSize - 1, z0 = a_job.rz * kRegionSize - 1;
		auto&         height = a_out.height;
		auto&         known = a_out.known;
		auto&         filled = a_out.filled;
		std::memset(known, 0, sizeof(known));
		std::memset(filled, 0, sizeof(filled));
		bool any = false;
		for (const auto& t : a_tris) {
			if (!(t.flags & proto::kTriTerrain)) {
				continue;
			}
			const float* a = t.v;
			const float* b = t.v + 3;
			const float* c = t.v + 6;
			const float  det = (b[0] - a[0]) * (c[2] - a[2]) - (c[0] - a[0]) * (b[2] - a[2]);
			if (std::fabs(det) < 1e-9f) {
				continue;
			}
			const int cx0 = std::max(0, int(std::floor(std::min({ a[0], b[0], c[0] }))) - x0);
			const int cx1 = std::min(N - 1, int(std::floor(std::max({ a[0], b[0], c[0] }))) - x0);
			const int cz0 = std::max(0, int(std::floor(std::min({ a[2], b[2], c[2] }))) - z0);
			const int cz1 = std::min(N - 1, int(std::floor(std::max({ a[2], b[2], c[2] }))) - z0);
			for (int cx = cx0; cx <= cx1; ++cx) {
				for (int cz = cz0; cz <= cz1; ++cz) {
					const float px = float(x0 + cx) + 0.5f, pz = float(z0 + cz) + 0.5f;
					const float u = ((px - a[0]) * (c[2] - a[2]) - (c[0] - a[0]) * (pz - a[2])) / det;
					const float v = ((b[0] - a[0]) * (pz - a[2]) - (px - a[0]) * (b[2] - a[2])) / det;
					if (u < -1e-4f || v < -1e-4f || u + v > 1.0001f) {
						continue;
					}
					const float h = a[1] + u * (b[1] - a[1]) + v * (c[1] - a[1]);
					if (!known[cx][cz] || h > height[cx][cz]) {
						height[cx][cz] = h;
						known[cx][cz] = true;
						any = true;
					}
				}
			}
		}
		if (!any) {
			return false;  // no ground here at all (open air, deep underground, interiors)
		}
		// Spread the ground's height into the gaps, a column per step, keeping the lowest neighbour
		// (the ground at a wall's foot, not a kerb or a step up).
		for (int step = 0; step < kRegionSize; ++step) {
			bool  grew = false;
			float next[N][N];
			bool  nextKnown[N][N];
			std::memcpy(next, height, sizeof(next));
			std::memcpy(nextKnown, known, sizeof(nextKnown));
			for (int cx = 0; cx < N; ++cx) {
				for (int cz = 0; cz < N; ++cz) {
					if (known[cx][cz]) {
						continue;
					}
					float best = FLT_MAX;
					for (const auto& d : { std::array<int, 2>{ 1, 0 }, std::array<int, 2>{ -1, 0 }, std::array<int, 2>{ 0, 1 }, std::array<int, 2>{ 0, -1 } }) {
						const int nx = cx + d[0], nz = cz + d[1];
						if (nx >= 0 && nz >= 0 && nx < N && nz < N && known[nx][nz]) {
							best = std::min(best, height[nx][nz]);
						}
					}
					if (best < FLT_MAX) {
						next[cx][cz] = best;
						nextKnown[cx][cz] = true;
						filled[cx][cz] = true;
						grew = true;
					}
				}
			}
			std::memcpy(height, next, sizeof(height));
			std::memcpy(known, nextKnown, sizeof(known));
			if (!grew) {
				break;
			}
		}
		return true;
	}

	// A building's surface facing up (a road, a yard, a car park, a canal's bank: any surface type)
	// is ground too when it touches the ground: digging under it would otherwise leave it hanging
	// over the void. Roofs, upper floors and wall tops stay.
	void Collision::PromoteFloors(Job& a_job)
	{
		struct Up
		{
			const Tri* t;
			float      lo[2], hi[2];  // x, z
		};
		std::vector<Up> ups;
		auto upness = [](const Tri& a_t) {
			float e1[3], e2[3], n[3];
			Sub(a_t.v + 3, a_t.v, e1);
			Sub(a_t.v + 6, a_t.v, e2);
			Cross(e1, e2, n);
			const float len = std::sqrt(Dot(n, n));
			return len < 1e-9f ? 0.0f : n[1] / len;
		};
		for (const auto& t : a_job.tris) {
			if (upness(t) > kFloorUp) {
				ups.push_back({ &t, { std::min({ t.v[0], t.v[3], t.v[6] }), std::min({ t.v[2], t.v[5], t.v[8] }) },
										{ std::max({ t.v[0], t.v[3], t.v[6] }), std::max({ t.v[2], t.v[5], t.v[8] }) } });
			}
		}
		// The height of a triangle at (x, z), or NaN outside it.
		auto heightAt = [](const Tri& a_t, float a_x, float a_z) {
			const float* a = a_t.v;
			const float* b = a_t.v + 3;
			const float* c = a_t.v + 6;
			const float  det = (b[0] - a[0]) * (c[2] - a[2]) - (c[0] - a[0]) * (b[2] - a[2]);
			if (std::fabs(det) < 1e-9f) {
				return NAN;
			}
			const float u = ((a_x - a[0]) * (c[2] - a[2]) - (c[0] - a[0]) * (a_z - a[2])) / det;
			const float v = ((b[0] - a[0]) * (a_z - a[2]) - (a_x - a[0]) * (b[2] - a[2])) / det;
			if (u < -1e-4f || v < -1e-4f || u + v > 1.0001f) {
				return NAN;
			}
			return a[1] + u * (b[1] - a[1]) + v * (c[1] - a[1]);
		};
		// The ground's height per column: the lowest surface facing up there or within a few columns
		// (the street beside a building, not its roof; the alley, not the yards above it).
		constexpr int N = Heights::N;
		const int     x0 = a_job.rx * kRegionSize - 1, z0 = a_job.rz * kRegionSize - 1;
		float         lowest[N][N];
		bool          have[N][N]{};
		for (const auto& u : ups) {
			if (!(u.t->flags & (kTriBuilding | proto::kTriTerrain))) {
				continue;  // an object (a crate, a bench): not the ground
			}
			const int cx0 = std::max(0, int(std::floor(u.lo[0])) - x0), cx1 = std::min(N - 1, int(std::floor(u.hi[0])) - x0);
			const int cz0 = std::max(0, int(std::floor(u.lo[1])) - z0), cz1 = std::min(N - 1, int(std::floor(u.hi[1])) - z0);
			for (int cx = cx0; cx <= cx1; ++cx) {
				for (int cz = cz0; cz <= cz1; ++cz) {
					const float y = heightAt(*u.t, float(x0 + cx) + 0.5f, float(z0 + cz) + 0.5f);
					if (!std::isnan(y) && (!have[cx][cz] || y < lowest[cx][cz])) {
						lowest[cx][cz] = y;
						have[cx][cz] = true;
					}
				}
			}
		}
		float ground[N][N];
		bool  haveGround[N][N]{};
		for (int cx = 0; cx < N; ++cx) {
			for (int cz = 0; cz < N; ++cz) {
				for (int dx = -kGroundSpread; dx <= kGroundSpread; ++dx) {
					for (int dz = -kGroundSpread; dz <= kGroundSpread; ++dz) {
						const int nx = cx + dx, nz = cz + dz;
						if (nx >= 0 && nz >= 0 && nx < N && nz < N && have[nx][nz] && (!haveGround[cx][cz] || lowest[nx][nz] < ground[cx][cz])) {
							ground[cx][cz] = lowest[nx][nz];
							haveGround[cx][cz] = true;
						}
					}
				}
			}
		}
		// Another floor under a surface: a bridge's deck has the road it crosses under it.
		auto floorUnder = [&](const Tri& a_t) {
			const float c[3] = { (a_t.v[0] + a_t.v[3] + a_t.v[6]) / 3.0f, (a_t.v[1] + a_t.v[4] + a_t.v[7]) / 3.0f, (a_t.v[2] + a_t.v[5] + a_t.v[8]) / 3.0f };
			for (int k = -1; k < 3; ++k) {
				// The centre, and halfway from it to each corner.
				const float px = k < 0 ? c[0] : (c[0] + a_t.v[k * 3]) * 0.5f, py = k < 0 ? c[1] : (c[1] + a_t.v[k * 3 + 1]) * 0.5f;
				const float pz = k < 0 ? c[2] : (c[2] + a_t.v[k * 3 + 2]) * 0.5f;
				for (const auto& u : ups) {
					if (u.t == &a_t || px < u.lo[0] || px > u.hi[0] || pz < u.lo[1] || pz > u.hi[1] || !(u.t->flags & (kTriBuilding | proto::kTriTerrain))) {
						continue;
					}
					const float below = heightAt(*u.t, px, pz);
					if (!std::isnan(below) && below < py - kFloorGap && below > py - kFloorBelow) {
						return true;
					}
				}
			}
			return false;
		};
		// A floor or slope is ground when it touches the ground: a corner at its height (roads,
		// yards, ramps, a canal's banks), and has nothing under it. Roofs and wall tops are well
		// above the ground; decks have floors under them.
		std::vector<Tri*> promote, demote;
		for (auto& t : a_job.tris) {
			if ((t.flags & proto::kTriTerrain) && floorUnder(t)) {
				demote.push_back(&t);  // a tarmac bridge: dug into, but no land with earth under it
				continue;
			}
			if (!(t.flags & kTriBuilding) || (t.flags & proto::kTriDiggable) || upness(t) <= kFloorUp) {
				continue;
			}
			bool isGround = false;
			for (int k = 0; k < 3 && !isGround; ++k) {
				const int ix = std::clamp(int(std::floor(t.v[k * 3])) - x0, 0, N - 1), iz = std::clamp(int(std::floor(t.v[k * 3 + 2])) - z0, 0, N - 1);
				isGround = haveGround[ix][iz] && t.v[k * 3 + 1] <= ground[ix][iz] + kFloorReach;
			}
			if (isGround && !floorUnder(t)) {
				promote.push_back(&t);
			}
		}
		for (auto* t : promote) {
			t->flags |= proto::kTriDiggable | proto::kTriTerrain;
		}
		for (auto* t : demote) {
			t->flags = (t->flags & ~proto::kTriTerrain) | proto::kTriDeck;
		}
		// A bridge's deck (or a slab of ground over an overhang or a tunnel) has an underside: a
		// surface facing down a little way under it, of whatever material. It digs with the ground
		// over it, or a hole would stop on it, and its cells would stay GTA's: never dug, never a
		// block, nothing drawn but GTA's underside seen from behind.
		//
		// An underside is often one big triangle under the whole bridge, its pavements and parapets
		// too (Ganton's overpass: 16 blocks wide, tarmac only in a strip over it), so it's cut into
		// the region's block columns and each piece digs where the deck over it does. Judged for the
		// triangle as a whole, a hole through the tarmac stopped on the underside: Minecraft kept
		// those cells as GTA's (undiggable), and whoever fell in stood inside the bridge.
		constexpr std::uint32_t kMaterialMask = 0xFFu << proto::kTriMaterialShift;
		auto deckOver = [&](float a_x, float a_y, float a_z, std::uint32_t& a_material) {
			for (const auto& u : ups) {
				if (!(u.t->flags & proto::kTriDiggable) || a_x < u.lo[0] || a_x > u.hi[0] || a_z < u.lo[1] || a_z > u.hi[1]) {
					continue;
				}
				const float above = heightAt(*u.t, a_x, a_z);
				if (!std::isnan(above) && above > a_y && above < a_y + kDeckThick) {
					a_material = u.t->flags & kMaterialMask;
					return true;
				}
			}
			return false;
		};
		struct Piece
		{
			Clip::Poly    poly;
			bool          digs;
			std::uint32_t material;
		};
		std::vector<Tri>   added;
		std::vector<bool>  replaced(a_job.tris.size(), false);
		std::vector<Piece> parts;
		const float        colsLo[2] = { float(x0), float(z0) }, colsHi[2] = { float(x0 + N), float(z0 + N) };
		for (std::size_t i = 0; i < a_job.tris.size(); ++i) {
			Tri& t = a_job.tris[i];
			if (!(t.flags & kTriBuilding) || (t.flags & proto::kTriDiggable) || upness(t) >= -kFloorUp) {
				continue;
			}
			const float tlo[2] = { std::min({ t.v[0], t.v[3], t.v[6] }), std::min({ t.v[2], t.v[5], t.v[8] }) };
			const float thi[2] = { std::max({ t.v[0], t.v[3], t.v[6] }), std::max({ t.v[2], t.v[5], t.v[8] }) };
			const int   cx0 = std::max(0, int(std::floor(tlo[0])) - x0), cx1 = std::min(N - 1, int(std::floor(thi[0])) - x0);
			const int   cz0 = std::max(0, int(std::floor(tlo[1])) - z0), cz1 = std::min(N - 1, int(std::floor(thi[1])) - z0);
			if (cx0 > cx1 || cz0 > cz1) {
				continue;
			}
			const Clip::Poly whole = Clip::FromTriangle(t.v, t.v + 3, t.v + 6);
			parts.clear();
			std::size_t digging = 0;
			for (int cx = cx0; cx <= cx1; ++cx) {
				for (int cz = cz0; cz <= cz1; ++cz) {
					const Clip::Box column{ { float(x0 + cx), -1.0e6f, float(z0 + cz) }, { float(x0 + cx + 1), 1.0e6f, float(z0 + cz + 1) } };
					Clip::Poly      poly = Clip::Inside(whole, column);
					if (poly.size() < 3 || Clip::Area2(poly) < 1.0e-6f) {
						continue;
					}
					float c[3] = { 0, 0, 0 };
					for (const auto& v : poly) {
						for (int k = 0; k < 3; ++k) {
							c[k] += v.p[k] / float(poly.size());
						}
					}
					std::uint32_t material = 0;
					const bool    digs = deckOver(c[0], c[1], c[2], material);
					digging += digs ? 1 : 0;
					parts.push_back({ std::move(poly), digs, material });
				}
			}
			if (digging == 0) {
				continue;
			}
			const bool within = tlo[0] >= colsLo[0] && tlo[1] >= colsLo[1] && thi[0] <= colsHi[0] && thi[1] <= colsHi[1];
			if (digging == parts.size() && within) {
				t.flags = (t.flags & ~kMaterialMask) | proto::kTriDiggable | parts.front().material;
				continue;
			}
			// Pieces, each with its own say; what's outside the region's columns stays as it was.
			auto emit = [&](const Clip::Poly& a_poly, std::uint32_t a_flags) {
				for (std::size_t v = 1; v + 1 < a_poly.size(); ++v) {
					added.push_back(Tri{ { a_poly[0].p[0], a_poly[0].p[1], a_poly[0].p[2], a_poly[v].p[0], a_poly[v].p[1], a_poly[v].p[2], a_poly[v + 1].p[0],
											 a_poly[v + 1].p[1], a_poly[v + 1].p[2] },
						a_flags });
				}
			};
			for (const auto& part : parts) {
				emit(part.poly, part.digs ? (t.flags & ~kMaterialMask) | proto::kTriDiggable | part.material : t.flags);
			}
			if (!within) {
				std::vector<Clip::Poly> rest;
				const std::vector<Clip::Box> cols{ { { colsLo[0], -1.0e6f, colsLo[1] }, { colsHi[0], 1.0e6f, colsHi[1] } } };
				Clip::Subtract(whole, cols, rest);
				for (const auto& poly : rest) {
					emit(poly, t.flags);
				}
			}
			replaced[i] = true;
		}
		if (!added.empty()) {
			std::size_t keep = 0;
			for (std::size_t i = 0; i < a_job.tris.size(); ++i) {
				if (!replaced[i]) {
					a_job.tris[keep++] = a_job.tris[i];
				}
			}
			a_job.tris.resize(keep);
			a_job.tris.insert(a_job.tris.end(), added.begin(), added.end());
		}
	}

	template <class Add>
	void Collision::AddLandUnderlay(const Job& a_job, const std::vector<Tri>& a_tris, Add&& a_add)
	{
		Heights h;
		if (!GroundHeights(a_job, a_tris, h)) {
			return;
		}
		constexpr int N = Heights::N;
		const int     x0 = a_job.rx * kRegionSize - 1, z0 = a_job.rz * kRegionSize - 1;
		const float   ylo = float(a_job.ry * kRegionSize) - 0.5f, yhi = ylo + kRegionSize + 1.0f;
		const auto&   height = h.height;
		const auto&   filled = h.filled;
		const std::uint32_t flags = proto::kTriGhost | proto::kTriTerrain | proto::kTriDiggable | (std::uint32_t(proto::kDigDirt) << proto::kTriMaterialShift);
		for (int cx = 0; cx < N; ++cx) {
			for (int cz = 0; cz < N; ++cz) {
				const float h = height[cx][cz];
				if (!filled[cx][cz] || h < ylo || h > yhi) {
					continue;
				}
				const float x = float(x0 + cx), z = float(z0 + cz);
				// A floor well under it (a canal's bed, the road under a ledge): open air here, not earth.
				bool open = false;
				for (const auto& t : a_tris) {
					const float below = (t.flags & kTriBuilding) ? HeightAt(t.v, x + 0.5f, z + 0.5f) : NAN;
					if (!std::isnan(below) && below < h - kFloorGap && below > h - kFloorBelow) {
						float e1[3], e2[3], n[3];
						Sub(t.v + 3, t.v, e1);
						Sub(t.v + 6, t.v, e2);
						Cross(e1, e2, n);
						const float len = std::sqrt(Dot(n, n));
						if (len > 1e-9f && n[1] / len > kFloorUp) {
							open = true;
							break;
						}
					}
				}
				if (open) {
					continue;
				}
				// Facing up (counter-clockwise seen from above, in Minecraft's axes).
				a_add(Tri{ { x, h, z, x, h, z + 1.0f, x + 1.0f, h, z + 1.0f }, flags }, flags);
				a_add(Tri{ { x, h, z, x + 1.0f, h, z + 1.0f, x + 1.0f, h, z }, flags }, flags);
			}
		}
	}

	void Collision::SendTriangles(const Job& a_job)
	{
		std::vector<Tri> solid;
		Triangulate(a_job, solid);
		const float lo[3] = { float(a_job.rx * kRegionSize) - 0.5f, float(a_job.ry * kRegionSize) - 0.5f, float(a_job.rz * kRegionSize) - 0.5f };
		const float hi[3] = { lo[0] + kRegionSize + 1.0f, lo[1] + kRegionSize + 1.0f, lo[2] + kRegionSize + 1.0f };
		std::vector<proto::ColTri> out;
		out.reserve(solid.size());
		auto add = [&](const Tri& a_tri, std::uint32_t a_flags) {
			float tlo[3], thi[3];
			for (int k = 0; k < 3; ++k) {
				tlo[k] = std::min({ a_tri.v[k], a_tri.v[3 + k], a_tri.v[6 + k] });
				thi[k] = std::max({ a_tri.v[k], a_tri.v[3 + k], a_tri.v[6 + k] });
			}
			if (Overlaps(tlo, thi, lo, hi) && Finite(a_tri.v, 9)) {
				proto::ColTri ct{};
				std::memcpy(ct.v, a_tri.v, sizeof(ct.v));
				ct.flags = a_flags & ~kTriBuilding;
				out.push_back(ct);
			}
		};
		// The dug blocks around this region's diggable triangles, merged into boxes once.
		std::vector<Clip::Box> boxes, slabs;
		if (Dig::Any()) {
			float dlo[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, dhi[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
			for (const auto& t : solid) {
				if (t.flags & proto::kTriDiggable) {
					for (int k = 0; k < 3; ++k) {
						dlo[k] = std::min({ dlo[k], t.v[k], t.v[3 + k], t.v[6 + k] });
						dhi[k] = std::max({ dhi[k], t.v[k], t.v[3 + k], t.v[6 + k] });
					}
				}
			}
			for (int k = 0; k < 3; ++k) {
				dlo[k] = std::max(dlo[k], lo[k] - 1.0f);
				dhi[k] = std::min(dhi[k], hi[k] + 1.0f);
			}
			if (dlo[0] <= dhi[0] && dlo[1] <= dhi[1] && dlo[2] <= dhi[2]) {
				std::vector<Clip::Cube> cubes;
				dlo[1] -= 1.0f;  // a dug block under a surface lying just over its top (Dig::kReachUp)
				Dig::Collect(dlo, dhi, cubes);
				boxes = Clip::Merge(cubes, Dig::kReachUp);
				// The film of ground lying just over a dug block's top is laid down onto that top in the
				// surface as it was: Minecraft then sees the block over the hole as air, not as a sliver
				// of ground (which it would wall in, and which nothing would be left to dig), and still
				// sees land over the hole's column (without it, the column reads as deep in the rock).
				for (const auto& b : Clip::Merge(cubes)) {
					slabs.push_back({ { b.lo[0], b.hi[1], b.lo[2] }, { b.hi[0], b.hi[1] + Dig::kReachUp, b.hi[2] } });
				}
			}
		}
		AddLandUnderlay(a_job, solid, add);
		std::vector<Clip::Box>  nearBoxes, nearSlabs;
		std::vector<Clip::Poly> pieces;
		for (const auto& t : solid) {
			if ((t.flags & proto::kTriDiggable) && !boxes.empty()) {
				float tlo[3], thi[3];
				for (int k = 0; k < 3; ++k) {
					tlo[k] = std::min({ t.v[k], t.v[3 + k], t.v[6 + k] });
					thi[k] = std::max({ t.v[k], t.v[3 + k], t.v[6 + k] });
				}
				nearBoxes.clear();
				for (const auto& b : boxes) {
					if (thi[0] >= b.lo[0] && tlo[0] <= b.hi[0] && thi[1] >= b.lo[1] && tlo[1] <= b.hi[1] && thi[2] >= b.lo[2] && tlo[2] <= b.hi[2]) {
						nearBoxes.push_back(b);
					}
				}
				if (!nearBoxes.empty()) {
					// The surface as it was (what's behind it is solid), less the film over dug blocks.
					nearSlabs.clear();
					for (const auto& b : slabs) {
						if (thi[0] >= b.lo[0] && tlo[0] <= b.hi[0] && thi[1] >= b.lo[1] && tlo[1] <= b.hi[1] && thi[2] >= b.lo[2] && tlo[2] <= b.hi[2]) {
							nearSlabs.push_back(b);
						}
					}
					pieces.clear();
					const Clip::Poly whole = Clip::FromTriangle(t.v, t.v + 3, t.v + 6);
					if (nearSlabs.empty() || !Clip::Subtract(whole, nearSlabs, pieces)) {
						add(t, t.flags | proto::kTriGhost);
					} else {
						for (const auto& slab : nearSlabs) {
							Clip::Poly film = Clip::Inside(whole, slab);
							if (film.size() >= 3) {
								for (auto& v : film) {
									v.p[1] = slab.lo[1];
								}
								pieces.push_back(std::move(film));
							}
						}
						for (const auto& piece : pieces) {
							for (std::size_t v = 1; v + 1 < piece.size(); ++v) {
								const Tri part{ { piece[0].p[0], piece[0].p[1], piece[0].p[2], piece[v].p[0], piece[v].p[1], piece[v].p[2], piece[v + 1].p[0],
													piece[v + 1].p[1], piece[v + 1].p[2] },
									t.flags };
								add(part, part.flags | proto::kTriGhost);
							}
						}
					}
					pieces.clear();
					Clip::Subtract(Clip::FromTriangle(t.v, t.v + 3, t.v + 6), nearBoxes, pieces);
					for (const auto& piece : pieces) {
						for (std::size_t v = 1; v + 1 < piece.size(); ++v) {
							const Tri part{ { piece[0].p[0], piece[0].p[1], piece[0].p[2], piece[v].p[0], piece[v].p[1], piece[v].p[2], piece[v + 1].p[0], piece[v + 1].p[1],
												piece[v + 1].p[2] },
								t.flags };
							add(part, part.flags);
						}
					}
					continue;
				}
			}
			add(t, t.flags);
		}
		proto::ColRegion header{};
		header.minX = a_job.rx * kRegionSize;
		header.minY = a_job.ry * kRegionSize;
		header.minZ = a_job.rz * kRegionSize;
		header.maxX = header.minX + kRegionSize - 1;
		header.maxY = header.minY + kRegionSize - 1;
		header.maxZ = header.minZ + kRegionSize - 1;
		header.epoch = a_job.epoch;
		header.count = static_cast<std::uint32_t>(out.size());
		std::vector<std::uint8_t> payload(sizeof(header) + out.size() * sizeof(proto::ColTri));
		std::memcpy(payload.data(), &header, sizeof(header));
		if (!out.empty()) {
			std::memcpy(payload.data() + sizeof(header), out.data(), out.size() * sizeof(proto::ColTri));
		}
		Send(payload, proto::kColTris);
	}

	void Collision::Voxelize(const Job& a_job)
	{
		constexpr int              G = kGrid;
		std::vector<std::uint64_t> solid(G * G, 0), steep(G * G, 0);
		std::vector<std::uint64_t> digSolid(G * G, 0), digSteep(G * G, 0);  // diggable geometry
		auto set = [&](std::vector<std::uint64_t>& a_grid, int x, int y, int z) { a_grid[y * G + z] |= 1ull << x; };

		const float ox = float(a_job.rx * kRegionSize), oy = float(a_job.ry * kRegionSize), oz = float(a_job.rz * kRegionSize);
		auto toVoxel = [&](const float* a_mc, float* a_out) {
			a_out[0] = (a_mc[0] - ox) * 8.0f;
			a_out[1] = (a_mc[1] - oy) * 8.0f;
			a_out[2] = (a_mc[2] - oz) * 8.0f;
		};
		auto clampLo = [](float v) { return std::clamp(static_cast<int>(std::floor(v)), 0, G - 1); };
		auto clampHi = [](float v) { return std::clamp(static_cast<int>(std::ceil(v)) - 1, 0, G - 1); };

		// Triangles: plane-guided SAT test so big triangles cost O(area) instead of O(volume).
		for (const auto& tri : a_job.tris) {
			float a[3], b[3], c[3];
			toVoxel(tri.v, a);
			toVoxel(tri.v + 3, b);
			toVoxel(tri.v + 6, c);
			float lo[3], hi[3];
			for (int i = 0; i < 3; ++i) {
				lo[i] = std::min({ a[i], b[i], c[i] });
				hi[i] = std::max({ a[i], b[i], c[i] });
			}
			if (hi[0] < 0 || hi[1] < 0 || hi[2] < 0 || lo[0] > G || lo[1] > G || lo[2] > G) {
				continue;
			}
			float e1[3], e2[3], n[3];
			Sub(b, a, e1);
			Sub(c, a, e2);
			Cross(e1, e2, n);
			const float len = std::sqrt(Dot(n, n));
			if (len < 1e-9f) {
				continue;
			}
			n[0] /= len, n[1] /= len, n[2] /= len;
			const float ny = std::fabs(n[1]);
			const bool  flat = ny >= kSteepMax || ny < kSteepMin;
			auto&       grid = (tri.flags & proto::kTriDiggable) ? (flat ? digSolid : digSteep) : (flat ? solid : steep);

			int dom = 0;
			if (std::fabs(n[1]) > std::fabs(n[dom])) dom = 1;
			if (std::fabs(n[2]) > std::fabs(n[dom])) dom = 2;
			const int   u = (dom + 1) % 3, v = (dom + 2) % 3;
			const float d = Dot(n, a);
			const float r = 0.5f * (std::fabs(n[0]) + std::fabs(n[1]) + std::fabs(n[2]));
			const int   iu0 = clampLo(lo[u]), iu1 = clampHi(hi[u]), iv0 = clampLo(lo[v]), iv1 = clampHi(hi[v]);
			const int   id0 = clampLo(lo[dom]), id1 = clampHi(hi[dom]);
			for (int iu = iu0; iu <= iu1; ++iu) {
				for (int iv = iv0; iv <= iv1; ++iv) {
					const float cu = iu + 0.5f, cv = iv + 0.5f;
					const float s0 = (d - r - n[u] * cu - n[v] * cv) / n[dom];
					const float s1 = (d + r - n[u] * cu - n[v] * cv) / n[dom];
					const int   a0 = std::max(id0, static_cast<int>(std::floor(std::min(s0, s1) - 0.5f)));
					const int   a1 = std::min(id1, static_cast<int>(std::ceil(std::max(s0, s1) - 0.5f)));
					for (int id = a0; id <= a1; ++id) {
						float cen[3];
						cen[dom] = id + 0.5f;
						cen[u] = cu;
						cen[v] = cv;
						if (TriBoxOverlap(cen, 0.5f, a, b, c, n)) {
							int p[3];
							p[dom] = id, p[u] = iu, p[v] = iv;
							set(grid, p[0], p[1], p[2]);
						}
					}
				}
			}
		}

		// Primitives: voxel-centre containment with a small margin.
		auto fillPrimitive = [&](const float* a_lo, const float* a_hi, std::uint32_t a_flags, auto&& a_inside) {
			auto& grid = (a_flags & proto::kTriDiggable) ? digSolid : solid;
			float lo[3], hi[3];
			toVoxel(a_lo, lo);
			toVoxel(a_hi, hi);
			if (hi[0] < 0 || hi[1] < 0 || hi[2] < 0 || lo[0] > G || lo[1] > G || lo[2] > G) {
				return;
			}
			for (int y = clampLo(lo[1] - 1); y <= clampHi(hi[1] + 1); ++y) {
				for (int z = clampLo(lo[2] - 1); z <= clampHi(hi[2] + 1); ++z) {
					for (int x = clampLo(lo[0] - 1); x <= clampHi(hi[0] + 1); ++x) {
						const float p[3] = { ox + (x + 0.5f) / 8.0f, oy + (y + 0.5f) / 8.0f, oz + (z + 0.5f) / 8.0f };
						if (a_inside(p)) {
							set(grid, x, y, z);
						}
					}
				}
			}
		};
		constexpr float m = kPrimMargin / 8.0f;
		for (const auto& box : a_job.boxes) {
			float lo[3], hi[3];
			for (int i = 0; i < 3; ++i) {
				const float ext = std::fabs(box.axis[0][i]) * box.half[0] + std::fabs(box.axis[1][i]) * box.half[1] + std::fabs(box.axis[2][i]) * box.half[2];
				lo[i] = box.c[i] - ext;
				hi[i] = box.c[i] + ext;
			}
			fillPrimitive(lo, hi, box.flags, [&](const float* p) {
				const float d[3] = { p[0] - box.c[0], p[1] - box.c[1], p[2] - box.c[2] };
				for (int i = 0; i < 3; ++i) {
					if (std::fabs(Dot(d, box.axis[i])) > box.half[i] + m) {
						return false;
					}
				}
				return true;
			});
		}
		for (const auto& s : a_job.spheres) {
			const float lo[3] = { s.c[0] - s.r, s.c[1] - s.r, s.c[2] - s.r };
			const float hi[3] = { s.c[0] + s.r, s.c[1] + s.r, s.c[2] + s.r };
			fillPrimitive(lo, hi, s.flags, [&](const float* p) {
				const float d[3] = { p[0] - s.c[0], p[1] - s.c[1], p[2] - s.c[2] };
				return Dot(d, d) <= (s.r + m) * (s.r + m);
			});
		}

		// Steep (50-84 degree) surfaces: snap to whole-block footprints so the risers between
		// neighbouring columns exceed MC's 0.6 step height. Minecraft's own step-up and jump rules
		// then decide what is climbable, like a cliff made of blocks.
		auto coarsen = [&](const std::vector<std::uint64_t>& a_steep, std::vector<std::uint64_t>& a_solid) {
			for (int by = 0; by < kRegionSize; ++by) {
				for (int bz = 0; bz < kRegionSize; ++bz) {
					for (int bx = 0; bx < kRegionSize; ++bx) {
						const std::uint64_t xmask = 0xFFull << (bx * 8);
						int                 minY = 99, maxY = -1;
						for (int y = by * 8; y < by * 8 + 8; ++y) {
							for (int z = bz * 8; z < bz * 8 + 8; ++z) {
								if (a_steep[y * G + z] & xmask) {
									minY = std::min(minY, y);
									maxY = std::max(maxY, y);
								}
							}
						}
						for (int y = minY; y <= maxY; ++y) {
							for (int z = bz * 8; z < bz * 8 + 8; ++z) {
								a_solid[y * G + z] |= xmask;
							}
						}
					}
				}
			}
		};
		coarsen(steep, solid);
		coarsen(digSteep, digSolid);

		// Under the land, down to the next surface below it (a tunnel's roof, a basement): solid, as
		// the earth there would be. Minecraft's sand and gravel rest on it instead of falling into the
		// void under GTA's ground, and nothing walks under the map. Dug blocks take it out with the rest.
		for (int bz = 0; bz < kRegionSize; ++bz) {
			for (int bx = 0; bx < kRegionSize; ++bx) {
				const float px = ox + bx + 0.5f, pz = oz + bz + 0.5f;
				float       land = -FLT_MAX;
				for (const auto& t : a_job.tris) {
					if (t.flags & proto::kTriTerrain) {
						const float h = HeightAt(t.v, px, pz);
						if (!std::isnan(h) && h > land && h <= oy + kRegionSize + kLandAbove) {
							land = h;
						}
					}
				}
				if (land < oy) {
					continue;  // no land over this column (or it's below the region)
				}
				float stop = -FLT_MAX;
				for (const auto& t : a_job.tris) {
					const float h = HeightAt(t.v, px, pz);
					if (!std::isnan(h) && h < land - 0.25f && h > stop) {
						stop = h;
					}
				}
				const int y0 = std::max(0, int(std::ceil((std::max(stop, oy - 1.0f) - oy) * 8.0f - 0.5f)));
				const int y1 = std::min(G - 1, int(std::ceil((land - oy) * 8.0f - 0.5f)) - 1);
				const std::uint64_t xmask = 0xFFull << (bx * 8);
				for (int y = y0; y <= y1; ++y) {
					for (int z = bz * 8; z < bz * 8 + 8; ++z) {
						digSolid[y * G + z] |= xmask;
					}
				}
			}
		}

		// Which blocks hold GTA ground at all (before anything is dug out of them): only those dug
		// lose something of GTA's (drawn, physics).
		{
			std::array<std::uint64_t, 8> ground{};
			for (int by = 0; by < kRegionSize; ++by) {
				for (int bz = 0; bz < kRegionSize; ++bz) {
					for (int bx = 0; bx < kRegionSize; ++bx) {
						const std::uint64_t xmask = 0xFFull << (bx * 8);
						bool                any = false;
						for (int y = by * 8; y < by * 8 + 8 && !any; ++y) {
							for (int z = bz * 8; z < bz * 8 + 8 && !any; ++z) {
								any = (digSolid[y * G + z] & xmask) != 0;
							}
						}
						if (any) {
							const int bit = bx + 8 * bz + 64 * by;
							ground[bit >> 6] |= 1ull << (bit & 63);
						}
					}
				}
			}
			Dig::NoteGroundBlocks(a_job.rx, a_job.ry, a_job.rz, ground);
		}

		// Dug blocks: the diggable geometry in them is gone.
		if (Dig::Any()) {
			const float             rlo[3] = { ox + 0.5f, oy - 0.5f, oz + 0.5f };  // and the layer under: Dig::kReachUp
			const float             rhi[3] = { ox + kRegionSize - 0.5f, oy + kRegionSize - 0.5f, oz + kRegionSize - 0.5f };
			std::vector<Clip::Cube> dug;
			Dig::Collect(rlo, rhi, dug);
			for (const auto& cube : dug) {
				const int bx = cube[0] - int(ox), by = cube[1] - int(oy), bz = cube[2] - int(oz);
				if (bx < 0 || by < -1 || bz < 0 || bx >= kRegionSize || by >= kRegionSize || bz >= kRegionSize) {
					continue;
				}
				const std::uint64_t keep = ~(0xFFull << (bx * 8));
				const int           top = std::min(G, by * 8 + 8 + int(Dig::kReachUp * 8.0f));
				for (int y = std::max(0, by * 8); y < top; ++y) {
					for (int z = bz * 8; z < bz * 8 + 8; ++z) {
						digSolid[y * G + z] &= keep;
					}
				}
			}
		}
		for (std::size_t i = 0; i < solid.size(); ++i) {
			solid[i] |= digSolid[i];
		}

		std::vector<proto::ColBlock> blocks;
		blocks.reserve(64);
		for (int by = 0; by < kRegionSize; ++by) {
			for (int bz = 0; bz < kRegionSize; ++bz) {
				for (int bx = 0; bx < kRegionSize; ++bx) {
					proto::ColBlock blk{};
					bool            any = false;
					for (int sy = 0; sy < 8; ++sy) {
						std::uint64_t layer = 0;
						for (int sz = 0; sz < 8; ++sz) {
							const auto row = (solid[(by * 8 + sy) * G + (bz * 8 + sz)] >> (bx * 8)) & 0xFF;
							layer |= row << (sz * 8);
						}
						blk.bits[sy] = layer;
						any |= layer != 0;
					}
					if (any) {
						blk.x = a_job.rx * kRegionSize + bx;
						blk.y = a_job.ry * kRegionSize + by;
						blk.z = a_job.rz * kRegionSize + bz;
						blocks.push_back(blk);
					}
				}
			}
		}

		proto::ColRegion header{};
		header.minX = a_job.rx * kRegionSize;
		header.minY = a_job.ry * kRegionSize;
		header.minZ = a_job.rz * kRegionSize;
		header.maxX = header.minX + kRegionSize - 1;
		header.maxY = header.minY + kRegionSize - 1;
		header.maxZ = header.minZ + kRegionSize - 1;
		header.epoch = a_job.epoch;
		header.count = static_cast<std::uint32_t>(blocks.size());
		std::vector<std::uint8_t> payload(sizeof(header) + blocks.size() * sizeof(proto::ColBlock));
		std::memcpy(payload.data(), &header, sizeof(header));
		if (!blocks.empty()) {
			std::memcpy(payload.data() + sizeof(header), blocks.data(), blocks.size() * sizeof(proto::ColBlock));
		}
		Send(payload, proto::kColRegion);
	}
}
