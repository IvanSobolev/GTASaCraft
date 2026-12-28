// GTA's trains and Minecraft's blocks (Trains.h). No SKSE counterpart.
#include "Trains.h"

#include "Dig.h"
#include "Link.h"

#include "plugin.h"
#include "CColModel.h"
#include "CPools.h"
#include "CTimer.h"
#include "CTrain.h"
#include "game_sa/common.h"

namespace gtacraft::Trains
{
	namespace
	{
		constexpr float kRange = 150.0f;        // metres from the player: Minecraft's blocks and dug blocks are known there
		constexpr float kBrake = 5.0f;          // m/s^2: how hard a train brakes for bedrock
		constexpr float kStopShort = 0.4f;      // metres left between the nose and the bedrock
		constexpr float kHalfWidth = 1.3f;      // the train's sides, from the track
		constexpr float kHeight = 4.2f;         // its roof, over the rails
		constexpr float kStep = 0.5f;           // sampling along, across and up
		constexpr DWORD kBreakCooldownMs = 400; // one break request per block while Minecraft takes it away

		std::unordered_map<std::uint64_t, DWORD> breaking;  // block -> when the break was sent

		std::uint64_t CellKey(int a_x, int a_y, int a_z)
		{
			return (std::uint64_t(std::uint32_t(a_x) & 0x1FFFFF) << 42) | (std::uint64_t(std::uint32_t(a_z) & 0x1FFFFF) << 21) | (std::uint32_t(a_y) & 0x1FFFFF);
		}

		struct Cell
		{
			int x, y, z;
		};

		Cell CellAt(const CVector& a_gta)
		{
			const Vec3 m = GtaToMc(a_gta.x, a_gta.y, a_gta.z);
			return { int(std::floor(m.x)), int(std::floor(m.y)), int(std::floor(m.z)) };
		}

		// GTA's own derailment (CTrain::ProcessControl, 0x6F8DE5, when a train takes a bend too fast):
		// every carriage from the front leaves its rails and becomes an ordinary physical body.
		void Derail(CTrain* a_front)
		{
			int n = 0;
			for (CTrain* c = a_front; c && n < 32; c = c->m_pNextCarriage, ++n) {
				*reinterpret_cast<std::uint32_t*>(reinterpret_cast<std::uint8_t*>(c) + 0x40) &= 0xFFFDFFFBu;  // physical flags, as GTA clears them
				c->m_nTrainFlags.bNotOnARailRoad = 1;
				c->SetIsStatic(false);
			}
			plugin::CallMethod<0x5485E0, CEntity*>(a_front);
		}

		// The rails under (and just ahead of) the nose were dug out.
		bool RailsGone(const CVector& a_nose, const CVector& a_dir, const CVector& a_right, float a_toBase)
		{
			for (float t = -0.5f; t <= 1.0f; t += kStep) {
				int hits = 0;
				for (float side = -0.7f; side <= 0.71f; side += 0.7f) {
					const CVector p = a_nose + a_dir * t + a_right * side;
					for (float below : { 0.1f, 0.45f }) {
						const Vec3 m = GtaToMc(p.x, p.y, p.z - a_toBase - below);
						if (Dig::IsDugAt(float(m.x), float(m.y), float(m.z))) {
							++hits;
							break;
						}
					}
				}
				if (hits >= 2) {
					return true;  // both rails, or a rail and the middle: not a nick at the edge of the bed
				}
			}
			return false;
		}

		void LookAhead(CTrain* a_front, CTrain* a_lead, const CVector& a_dir, float a_speed, DWORD a_now)
		{
			const CColModel* col = a_lead->GetColModel();
			if (!col) {
				return;
			}
			const bool    ahead = a_lead->GetForward().Dot(a_dir) >= 0.0f;
			const float   front = ahead ? col->m_boundBox.m_vecMax.y : -col->m_boundBox.m_vecMin.y;
			const CVector nose = a_lead->GetPosition() + a_dir * front;
			const float   toBase = a_lead->GetDistanceFromCentreOfMassToBaseOfModel();
			const CVector right = CVector(a_dir.y, -a_dir.x, 0.0f).Normalized();

			if (Dig::Any() && RailsGone(nose, a_dir, right, toBase)) {
				const CVector at = a_lead->GetPosition();
				Log("trains: rails dug out ahead of train %p at (%.1f %.1f %.1f), %.1f m/s: derailed", static_cast<void*>(a_front), at.x, at.y, at.z, a_speed);
				Derail(a_front);
				return;
			}
			if (Dig::SolidSections() == 0) {
				return;
			}

			// Minecraft's blocks in the train's way: broken as the nose reaches them, bedrock stops it.
			const float look = std::min(60.0f, 1.5f + a_speed * a_speed / (2.0f * kBrake) + a_speed * 0.3f);
			const float reach = 0.5f + a_speed * 0.1f;
			float       hardAt = -1.0f;
			auto&       link = Link::Get();
			for (float t = 0.0f; t <= look && hardAt < 0.0f; t += kStep) {
				for (float side = -kHalfWidth; side <= kHalfWidth + 0.01f && hardAt < 0.0f; side += kStep) {
					for (float up = 0.5f; up <= kHeight; up += kStep) {
						const CVector p = nose + a_dir * t + right * side;
						const Cell    c = CellAt(CVector(p.x, p.y, p.z - toBase + up));
						if (!Dig::SolidAt(c.x, c.y, c.z)) {
							continue;
						}
						if (Dig::HardAt(c.x, c.y, c.z)) {
							hardAt = t;
							break;
						}
						if (t > reach) {
							continue;
						}
						auto [it, added] = breaking.try_emplace(CellKey(c.x, c.y, c.z), a_now);
						if (!added && a_now - it->second < kBreakCooldownMs) {
							continue;
						}
						it->second = a_now;
						link.PushInput(proto::kInTrainBreak, 0, c.x, c.y, c.z);
					}
				}
			}
			if (hardAt < 0.0f) {
				return;
			}
			// As fast as it can go and still stop short of it.
			const float allowed = std::sqrt(2.0f * kBrake * std::max(hardAt - kStopShort, 0.0f));
			if (a_speed <= allowed) {
				return;
			}
			const float scale = allowed / a_speed;
			static int  logged = 0;
			if (scale == 0.0f && logged < 10) {
				++logged;
				Log("trains: train %p stopped by an unbreakable block %.1f m ahead", static_cast<void*>(a_front), hardAt);
			}
			a_front->m_fTrainSpeed *= scale;  // the carriages behind take the front's speed
			int n = 0;
			for (CTrain* c = a_front; c && n < 32; c = c->m_pNextCarriage, ++n) {
				c->m_vecMoveSpeed *= scale;
			}
		}

		// GTA's railway near a place, as straight pieces between its track nodes.
		struct Segment
		{
			float ax, ay, az, bx, by, bz;
		};

		void SegmentsNear(const CVector& a_at, float a_within, std::vector<Segment>& a_out)
		{
			a_out.clear();
			for (int track = 0; track < 4; ++track) {
				const CTrainNode* nodes = pTrackNodes[track];
				const int         count = int(NumTrackNodes[track]);
				if (!nodes || count < 2) {
					continue;
				}
				for (int i = 0; i < count; ++i) {
					const CTrainNode& a = nodes[i];
					const CTrainNode& b = nodes[(i + 1) % count];
					const Segment     seg{ a.x / 8.0f, a.y / 8.0f, a.z / 8.0f, b.x / 8.0f, b.y / 8.0f, b.z / 8.0f };
					const float       dx = seg.bx - seg.ax, dy = seg.by - seg.ay;
					if (dx * dx + dy * dy > 2500.0f) {
						continue;  // the loop's seam, or no real segment
					}
					const float mx = (seg.ax + seg.bx) * 0.5f - a_at.x, my = (seg.ay + seg.by) * 0.5f - a_at.y;
					if (mx * mx + my * my <= (a_within + 25.0f) * (a_within + 25.0f)) {
						a_out.push_back(seg);
					}
				}
			}
		}

		// The nearest point of those to a_at, horizontally: its distance and the rails' height there.
		bool NearestTrack(const std::vector<Segment>& a_segments, const CVector& a_at, float a_within, float& a_dist, float& a_z)
		{
			float best = a_within * a_within;
			bool  found = false;
			for (const auto& seg : a_segments) {
				const float dx = seg.bx - seg.ax, dy = seg.by - seg.ay;
				const float len2 = dx * dx + dy * dy;
				float       s = len2 > 1e-4f ? ((a_at.x - seg.ax) * dx + (a_at.y - seg.ay) * dy) / len2 : 0.0f;
				s = std::clamp(s, 0.0f, 1.0f);
				const float px = seg.ax + dx * s - a_at.x, py = seg.ay + dy * s - a_at.y;
				const float d2 = px * px + py * py;
				if (d2 < best) {
					best = d2;
					a_z = seg.az + (seg.bz - seg.az) * s;
					found = true;
				}
			}
			a_dist = std::sqrt(best);
			return found;
		}
	}

	void Update(bool a_active)
	{
		auto* pool = CPools::ms_pVehiclePool;
		if (!a_active || !pool || !Link::Get().Valid() || CTimer::m_UserPause || CTimer::m_CodePause) {
			return;
		}
		const DWORD now = ::GetTickCount();
		if (breaking.size() > 4096) {
			breaking.clear();
		}
		std::erase_if(breaking, [&](const auto& b) { return now - b.second > 5000; });
		const CVector player = FindPlayerCoors(-1);
		for (int i = 0; i < pool->m_nSize; ++i) {
			CVehicle* vehicle = pool->GetAt(i);
			if (!vehicle || !vehicle->m_matrix || vehicle->m_nVehicleSubClass != VEHICLE_TRAIN) {
				continue;
			}
			auto* front = static_cast<CTrain*>(vehicle);
			if (front->m_pPrevCarriage || front->m_nTrainFlags.bNotOnARailRoad || !front->m_nTrainFlags.bIsFrontCarriage) {
				continue;  // each train once, from its front carriage (the one GTA moves)
			}
			if (front->GetPosition().Distance(player) > kRange) {
				continue;
			}
			const float speed = front->m_vecMoveSpeed.Magnitude() * 50.0f;  // GTA's move speed is per 1/50 s
			if (speed < 0.01f) {
				continue;
			}
			const CVector dir = front->m_vecMoveSpeed.Normalized();
			// The carriage at the end it's going towards.
			CTrain* last = front;
			for (int n = 0; last->m_pNextCarriage && n < 32; ++n) {
				last = last->m_pNextCarriage;
			}
			CTrain* lead = (front->GetPosition() - last->GetPosition()).Dot(dir) >= 0.0f ? front : last;
			LookAhead(front, lead, dir, speed, now);
		}
	}

	void RailPlaced(std::int32_t a_x, std::int32_t a_y, std::int32_t a_z)
	{
		// How far from GTA's track line its railway reaches: both lines of a double track and their bed.
		constexpr float kWidth = 6.0f;
		constexpr int   kReach = 32;      // blocks from the rail, any way
		constexpr int   kMaxCells = 2048;  // half the input ring

		const Vec3    g = McToGta(a_x + 0.5, a_y + 0.5, a_z + 0.5);
		const CVector at(float(g.x), float(g.y), float(g.z));
		static std::vector<Segment> segments;
		SegmentsNear(at, float(kReach) + kWidth, segments);
		float dist = 0.0f, railZ = 0.0f;
		if (!NearestTrack(segments, at, kWidth, dist, railZ) || std::abs(at.z - railZ) > 3.5f) {
			return;  // not GTA's railway: an ordinary Minecraft rail
		}

		// Every dug block of the railway joined to the rail's hole: the hole is filled back in whole,
		// under both lines, however it was dug (mined, blown up).
		auto onRailway = [&](int x, int y, int z, int& railY) {
			const Vec3 c = McToGta(x + 0.5, y + 0.5, z + 0.5);
			float      d = 0.0f, cz = 0.0f;
			if (!NearestTrack(segments, CVector(float(c.x), float(c.y), float(c.z)), kWidth, d, cz)) {
				return false;
			}
			railY = int(std::floor(cz - 0.05f));  // the Minecraft y of the block the rails lie in
			return y >= railY - 6 && y <= railY + 2;
		};
		std::unordered_map<std::uint64_t, int> seen;  // block -> the rails' y over it
		std::vector<Cell>                      open;
		auto visit = [&](int x, int y, int z) {
			if (std::abs(x - a_x) > kReach || std::abs(y - a_y) > kReach || std::abs(z - a_z) > kReach || seen.size() >= kMaxCells) {
				return;
			}
			const auto key = CellKey(x, y, z);
			int        railY = 0;
			if (seen.contains(key) || !Dig::IsDug(x, y, z) || !onRailway(x, y, z, railY)) {
				return;
			}
			seen.emplace(key, railY);
			open.push_back({ x, y, z });
		};
		for (int dy = -1; dy <= 1; ++dy) {
			for (int dz = -1; dz <= 1; ++dz) {
				for (int dx = -1; dx <= 1; ++dx) {
					visit(a_x + dx, a_y + dy, a_z + dz);  // the rail's own block, or the hole it stands on or beside
				}
			}
		}
		auto& link = Link::Get();
		int   mended = 0;
		while (!open.empty()) {
			const Cell c = open.back();
			open.pop_back();
			if (!(c.x == a_x && c.y == a_y && c.z == a_z)) {
				// The rails' bed and up: what Minecraft put there goes; deeper down it's only GTA's again.
				const int  railY = seen[CellKey(c.x, c.y, c.z)];
				const auto kind = c.y >= railY - 1 ? proto::kRestoreClear : proto::kRestoreUndig;
				link.PushInput(proto::kInRestoreGround, kind, c.x, c.y, c.z);
				++mended;
			}
			visit(c.x + 1, c.y, c.z);
			visit(c.x - 1, c.y, c.z);
			visit(c.x, c.y + 1, c.z);
			visit(c.x, c.y - 1, c.z);
			visit(c.x, c.y, c.z + 1);
			visit(c.x, c.y, c.z - 1);
		}
		if (mended == 0 && !Dig::IsDug(a_x, a_y, a_z)) {
			return;  // nothing of the railway dug out here
		}
		link.PushInput(proto::kInRestoreGround, proto::kRestoreRail, a_x, a_y, a_z);
		Log("trains: rail placed at (%d %d %d) on GTA's railway (%.1f m from the track): %d dug blocks mended", a_x, a_y, a_z, dist, mended + 1);
	}
}
