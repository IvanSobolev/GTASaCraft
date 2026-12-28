#include "Arrows.h"

#include "Combat.h"
#include "Link.h"

#include <bit>

#include "plugin.h"
#include "CColPoint.h"
#include "CObject.h"
#include "CPlayerPed.h"
#include "CPools.h"
#include "CWeapon.h"
#include "CWorld.h"
#include "game_sa/common.h"

namespace gtacraft::Arrows
{
	namespace
	{
		constexpr std::size_t kMaxPerTarget = 16;
		constexpr std::size_t kMaxArrows = 160;
		// From the arrow model's origin to its head (Render.cpp's arrow: 4/16 of 0.9, made 0.55 as
		// big), and how far the head goes in.
		constexpr float kHeadReach = 4.0f * 0.9f / 16.0f * 0.55f;
		constexpr float kHeadIn = 0.04f;

		struct V
		{
			float x{ 0 }, y{ 0 }, z{ 0 };
		};
		V operator+(V a, V b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
		V operator-(V a, V b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
		V operator*(V a, float s) { return { a.x * s, a.y * s, a.z * s }; }
		float Dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

		// A rigid frame (RenderWare's and GTA's matrix layout): p' = x * r + y * u + z * a + p.
		struct Frame
		{
			V r, u, a, p;
			V Dir(V v) const { return r * v.x + u * v.y + a * v.z; }
			V Pt(V v) const { return Dir(v) + p; }
			// The inverse, for orthonormal r, u, a.
			V LocalDir(V v) const { return { Dot(v, r), Dot(v, u), Dot(v, a) }; }
			V LocalPt(V v) const { return LocalDir(v - p); }
		};
		V        Of(const RwV3d& v) { return { v.x, v.y, v.z }; }
		Frame    Of(const RwMatrix& m) { return { Of(m.right), Of(m.up), Of(m.at), Of(m.pos) }; }

		struct Stuck
		{
			std::uint32_t     target;  // the actor id (ped handle, or vehicle id)
			RpHAnimHierarchy* hier;    // a ped's skeleton it was pinned in (replaced = drop)
			int               node;    // its bone, or -1: the vehicle's body
			V                 localPos, localDir;
		};
		std::deque<Stuck> stuck;

		// Arrows in flight (by Minecraft entity id): where each was last frame, and what of GTA's
		// it last struck (struck once: it may fly on through a bottle that broke).
		struct Flying
		{
			V           pos;
			DWORD       seen{ 0 };
			const void* struck{ nullptr };
		};
		std::unordered_map<std::uint32_t, Flying> flying;
		constexpr float kReachPast = 0.4f;  // blocks past an arrow's origin its path is looked along (its head)
		constexpr DWORD kFlyingForgetMs = 1000;

		// Vehicles Stick put an arrow through GTA's bullet impact for (handle, when).
		std::vector<std::pair<int, DWORD>> vehicleImpacts;
		constexpr DWORD kImpactMs = 1000;  // Minecraft's hit for it comes at the end of the same tick

		// GTA's own bullet hit: what a pistol round would do there (dents, tyres, the petrol tank,
		// glass and bottles breaking, the crime of it).
		void BulletImpact(CPlayerPed* a_player, CEntity* a_victim, const V& a_from, const V& a_to, CColPoint& a_point)
		{
			CWeapon weapon(WEAPONTYPE_PISTOL, 1);
			CVector start(a_from.x, a_from.y, a_from.z), end(a_to.x, a_to.y, a_to.z);
			weapon.DoBulletImpact(a_player, a_victim, &start, &end, &a_point, 0);
		}

		// A ped's bone in GTA's world. The hierarchy's matrices are world space or (flag) relative
		// to the frame above its root, as Steve.cpp works out.
		bool BoneFrame(CPed* a_ped, RpHAnimHierarchy* a_hier, int a_node, Frame& a_out)
		{
			if (!a_hier || !a_hier->pMatrixArray || a_node < 0 || a_node >= a_hier->numNodes) {
				return false;
			}
			const Frame bone = Of(a_hier->pMatrixArray[a_node]);
			if ((a_hier->flags & rpHANIMHIERARCHYLOCALSPACEMATRICES) == 0) {
				a_out = bone;
				return true;
			}
			RwFrame* root = a_hier->parentFrame ? RwFrameGetParent(a_hier->parentFrame) : nullptr;
			if (!root) {
				root = RpClumpGetFrame(a_ped->m_pRwClump);
			}
			const Frame toWorld = Of(*RwFrameGetLTM(root));
			a_out = { toWorld.Dir(bone.r), toWorld.Dir(bone.u), toWorld.Dir(bone.a), toWorld.Pt(bone.p) };
			return true;
		}

		RpHAnimHierarchy* Skeleton(CPed* a_ped)
		{
			RpClump* clump = a_ped->m_pRwClump;
			if (!clump || !a_ped->m_pRwObject || a_ped->m_pRwObject->type != rpCLUMP) {
				return nullptr;
			}
			RpHAnimHierarchy* hier = GetAnimHierarchyFromSkinClump(clump);
			return hier && hier->pMatrixArray && hier->numNodes > 0 ? hier : nullptr;
		}

		Frame VehicleFrame(CVehicle* a_vehicle)
		{
			if (!a_vehicle->m_matrix) {
				const CVector p = a_vehicle->GetPosition();
				return { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, { p.x, p.y, p.z } };
			}
			const CMatrix& m = *a_vehicle->m_matrix;
			return { { m.right.x, m.right.y, m.right.z }, { m.up.x, m.up.y, m.up.z }, { m.at.x, m.at.y, m.at.z }, { m.pos.x, m.pos.y, m.pos.z } };
		}

		void Add(const Stuck& a_arrow)
		{
			std::size_t mine = 0;
			for (const auto& s : stuck) {
				mine += s.target == a_arrow.target;
			}
			for (auto it = stuck.begin(); it != stuck.end() && mine >= kMaxPerTarget;) {
				if (it->target == a_arrow.target) {
					it = stuck.erase(it);
					--mine;
				} else {
					++it;
				}
			}
			stuck.push_back(a_arrow);
			while (stuck.size() > kMaxArrows) {
				stuck.pop_front();
			}
		}
	}

	void Stick(const proto::McEvent& a_event)
	{
		const Vec3  g = McToGta(a_event.a, a_event.b, a_event.c);
		const V     hit{ float(g.x), float(g.y), float(g.z) };
		const float yaw = a_event.d * (3.14159265f / 180.0f), pitch = std::bit_cast<float>(a_event.flags) * (3.14159265f / 180.0f);
		// Minecraft arrows fly along (sin yaw, sin pitch, cos yaw); MC -> GTA axes: (x, -z, y).
		const V d{ std::sin(yaw) * std::cos(pitch), -std::cos(yaw) * std::cos(pitch), std::sin(pitch) };

		if (Combat::IsObjectId(a_event.formId)) {
			return;  // a bin or a lamp post: it may fly off or break, nothing to keep the arrow on
		}
		if (Combat::IsVehicleId(a_event.formId)) {
			// The stand-ins are boxes around the car: where the path meets its real body.
			CVehicle* vehicle = CPools::GetVehicle(Combat::VehicleHandle(a_event.formId));
			if (!vehicle) {
				return;
			}
			const V   from = hit - d * 2.0f, to = hit + d * 8.0f;
			CColPoint point{};
			CEntity*  entity = nullptr;
			if (!CWorld::ProcessLineOfSight(CVector(from.x, from.y, from.z), CVector(to.x, to.y, to.z), point, entity, false, true, false, false, false, false, false, false) ||
				entity != vehicle) {
				return;  // passed beside the body, through the box's empty corner
			}
			const V     surface{ point.m_vecPoint.x, point.m_vecPoint.y, point.m_vecPoint.z };
			// The player's arrow strikes there as GTA's bullets do (a monster's goes through its hit).
			CPlayerPed* player = FindPlayerPed(-1);
			if (player && (a_event.weapon & proto::kArrowByPlayer) && vehicle->m_fHealth > 0.0f) {
				BulletImpact(player, vehicle, from, to, point);
				vehicleImpacts.emplace_back(Combat::VehicleHandle(a_event.formId), ::GetTickCount());
			}
			const Frame body = VehicleFrame(vehicle);
			Add({ a_event.formId & ~7u, nullptr, -1, body.LocalPt(surface - d * (kHeadReach - kHeadIn)), body.LocalDir(d) });
			return;
		}

		CPed* ped = CPools::GetPed(static_cast<int>(a_event.formId));
		RpHAnimHierarchy* hier = ped ? Skeleton(ped) : nullptr;
		if (!hier) {
			return;
		}
		// The bone the arrow's path passes closest to.
		int   best = -1;
		float bestDist = 1e9f;
		V     bestPoint;
		Frame bestFrame;
		for (int i = 0; i < hier->numNodes; ++i) {
			Frame bone;
			if (!BoneFrame(ped, hier, i, bone)) {
				continue;
			}
			const float t = std::clamp(Dot(bone.p - hit, d), 0.0f, 0.7f);
			const V     closest = hit + d * t;
			const V     off = bone.p - closest;
			const float dist = std::sqrt(Dot(off, off));
			if (dist < bestDist) {
				bestDist = dist, best = i, bestPoint = closest, bestFrame = bone;
			}
		}
		if (best < 0 || bestDist > 0.6f) {
			return;  // passed beside the body
		}
		// The head just past the bone, the shaft sticking out.
		Add({ a_event.formId, hier, best, bestFrame.LocalPt(bestPoint - d * (kHeadReach - kHeadIn)), bestFrame.LocalDir(d) });
	}

	void Collect(std::vector<Placed>& a_out)
	{
		a_out.clear();
		for (auto it = stuck.begin(); it != stuck.end();) {
			Frame frame;
			bool  ok = false;
			if (it->node < 0) {
				if (CVehicle* vehicle = CPools::GetVehicle(Combat::VehicleHandle(it->target))) {
					frame = VehicleFrame(vehicle);
					ok = true;
				}
			} else if (CPed* ped = CPools::GetPed(static_cast<int>(it->target)); ped && Skeleton(ped) == it->hier) {
				ok = BoneFrame(ped, it->hier, it->node, frame);
			}
			if (!ok) {
				it = stuck.erase(it);
				continue;
			}
			const V p = frame.Pt(it->localPos), d = frame.Dir(it->localDir);
			const Vec3 mp = GtaToMc(p.x, p.y, p.z), md = GtaToMc(d.x, d.y, d.z);
			const float len = std::sqrt(float(md.x * md.x + md.y * md.y + md.z * md.z));
			if (len > 1e-4f) {
				a_out.push_back({ { float(mp.x), float(mp.y), float(mp.z) }, { float(md.x / len), float(md.y / len), float(md.z / len) } });
			}
			++it;
		}
	}

	void Clear()
	{
		stuck.clear();
		flying.clear();
		vehicleImpacts.clear();
	}

	bool TakeVehicleImpact(int a_vehicleHandle)
	{
		const DWORD now = ::GetTickCount();
		std::erase_if(vehicleImpacts, [&](const auto& i) { return now - i.second > kImpactMs; });
		const auto it = std::find_if(vehicleImpacts.begin(), vehicleImpacts.end(), [&](const auto& i) { return i.first == a_vehicleHandle; });
		if (it == vehicleImpacts.end()) {
			return false;
		}
		vehicleImpacts.erase(it);
		return true;
	}

	void Fly(CPlayerPed* a_player)
	{
		static proto::WorldEntities entities;
		if (!a_player || !Link::Get().ReadWorldEntities(entities)) {
			return;
		}
		const DWORD now = ::GetTickCount();
		for (std::uint32_t i = 0; i < entities.count; ++i) {
			const auto& e = entities.entities[i];
			if (e.kind != proto::kWeArrow) {
				continue;
			}
			const Vec3 g = McToGta(e.x, e.y, e.z);
			const V    p{ float(g.x), float(g.y), float(g.z) };
			auto [it, fresh] = flying.try_emplace(e.id);
			Flying& f = it->second;
			f.seen = now;
			const V step = p - f.pos;
			f.pos = p;
			const float len = std::sqrt(Dot(step, step));
			if (fresh || len < 0.01f || len > 20.0f) {
				continue;  // new, stuck in something (it's there already), or a jump
			}
			// From where it was to just past its head now: the frame it reaches a bottle, the bottle.
			const V   from = p - step, to = p + step * (kReachPast / len);
			CColPoint point{};
			CEntity*  entity = nullptr;
			if (!CWorld::ProcessLineOfSight(CVector(from.x, from.y, from.z), CVector(to.x, to.y, to.z), point, entity, true, false, false, true, false, false, false, false) ||
				!entity || entity->m_nType != ENTITY_TYPE_OBJECT || entity == f.struck) {
				continue;
			}
			// Objects Minecraft has a stand-in for take its hit (Combat.cpp) when the arrow reaches it.
			auto* object = static_cast<CObject*>(entity);
			if (Combat::HasStandIn(object)) {
				continue;
			}
			f.struck = object;
			BulletImpact(a_player, object, from, to, point);
			static int logged = 0;
			if (logged < 20) {
				++logged;
				Log("arrow %u struck object model %d (mission %d) as a bullet", e.id, int(object->m_nModelIndex),
					object->m_nObjectType == OBJECT_MISSION || object->m_nObjectType == OBJECT_MISSION2 ? 1 : 0);
			}
		}
		std::erase_if(flying, [&](const auto& a) { return now - a.second.seen > kFlyingForgetMs; });
	}
}
