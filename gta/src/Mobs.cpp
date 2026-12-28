#include "Mobs.h"

#include "Link.h"

#include "plugin.h"
#include "CCivilianPed.h"
#include "CFire.h"
#include "CPedIntelligence.h"
#include "CPlayerPed.h"
#include "CPools.h"
#include "CPopulation.h"
#include "CStreaming.h"
#include "CVehicle.h"
#include "CWorld.h"
#include "eModelID.h"

namespace gtacraft::Mobs
{
	namespace
	{
		constexpr float    kRange = 40.0f;           // metres around CJ
		constexpr std::size_t kMaxStandIns = 12;
		constexpr int      kModel = MODEL_MALE01;    // never seen: any ped model that streams in
		constexpr ePedType kType = PED_TYPE_MISSION8;  // the type everyone nearby hates
		constexpr float    kHealth = 1000.0f;        // kept full: what GTA takes off goes to Minecraft
		constexpr unsigned char kCreatedByMission = 2;  // the population never removes it

		struct StandInPed
		{
			CPed* ped;
			int   ref;  // its pool handle: gone if the pool no longer has it
		};
		std::unordered_map<std::uint32_t, StandInPed> standIns;  // by Minecraft entity id
		proto::WorldEntities                          entities;  // Minecraft's latest list
		std::unordered_map<std::uint32_t, DWORD>      attackers; // monsters that hit someone lately (tick)
		constexpr DWORD                               kAttackerMs = 15000;
		constexpr std::size_t                         kMaxAttackers = 24;

		bool ModelLoaded()
		{
			if (CStreaming::ms_aInfoForModel[kModel].m_nLoadState == LOADSTATE_LOADED) {
				return true;
			}
			CStreaming::RequestModel(kModel, GAME_REQUIRED | KEEP_IN_MEMORY);
			CStreaming::LoadAllRequestedModels(false);
			return CStreaming::ms_aInfoForModel[kModel].m_nLoadState == LOADSTATE_LOADED;
		}

		RpAtomic* RenderNothing(RpAtomic* a_atomic)
		{
			return a_atomic;
		}

		// Never seen, yet visible to GTA: fists only land on peds GTA counts as visible
		// (bIsVisible), so its atomics draw nothing instead (as Steve.cpp hides CJ). Every frame:
		// GTA may set their callbacks again.
		void Unseen(CPed* a_ped)
		{
			a_ped->bIsVisible = true;
			if (a_ped->m_pRwClump) {
				RpClumpForAllAtomics(
					a_ped->m_pRwClump, [](RpAtomic* a_atomic, void*) -> RpAtomic* {
						a_atomic->renderCallBack = RenderNothing;
						return a_atomic;
					},
					nullptr);
			}
		}

		CPed* Spawn(const CVector& a_feet, float a_heading)
		{
			if (!ModelLoaded()) {
				return nullptr;
			}
			auto* ped = new CCivilianPed(kType, kModel);
			ped->SetCharCreatedBy(kCreatedByMission);
			ped->SetPosn(a_feet.x, a_feet.y, a_feet.z + ped->GetDistanceFromCentreOfMassToBaseOfModel());
			ped->SetHeading(a_heading);
			ped->m_fHeadingCurrent = ped->m_fHeadingGoal = a_heading;
			Unseen(ped);
			ped->m_fMaxHealth = ped->m_fHealth = kHealth;
			ped->m_acquaintance = {};  // it starts nothing on its own
			CWorld::Add(ped);
			return ped;
		}

		bool Alive(CPed* a_ped)
		{
			return a_ped->m_fHealth > 0.0f && a_ped->m_ePedState != PEDSTATE_DIE && a_ped->m_ePedState != PEDSTATE_DEAD;
		}

		// Whoever hurt a stand-in, as an actor table id (Combat.cpp): a ped, or a vehicle's driver.
		std::int32_t Attacker(CPed* a_standIn)
		{
			CEntity* source = a_standIn->m_pLastEntityDamage;
			CPed*    ped = nullptr;
			if (source && source->m_nType == ENTITY_TYPE_PED) {
				ped = static_cast<CPed*>(source);
			} else if (source && source->m_nType == ENTITY_TYPE_VEHICLE) {
				ped = static_cast<CVehicle*>(source)->m_pDriver;
			}
			if (!ped || IsStandIn(ped) || ped->IsPlayer()) {
				return 0;
			}
			return CPools::GetPedRef(ped);
		}

		void Remove(StandInPed& a_standIn)
		{
			if (CPools::GetPed(a_standIn.ref) == a_standIn.ped) {
				CPopulation::RemovePed(a_standIn.ped);
			}
		}
	}

	void PerFrame(CPlayerPed* a_player, bool a_active)
	{
		auto& link = Link::Get();
		if (!a_player || !a_active || !link.ReadWorldEntities(entities)) {
			if (!a_active) {
				Clear();
			}
			return;
		}
		const CVector here = a_player->GetPosition();
		const DWORD   now = ::GetTickCount();
		std::erase_if(attackers, [&](const auto& a) { return now - a.second > kAttackerMs; });

		// The monsters fighting people first (each needs its stand-in to be blamed), then the nearest.
		struct Near
		{
			const proto::WorldEntity* e;
			CVector                   feet;
			float                     dist2;
			bool                      attacking;
		};
		static std::vector<Near> nearby;
		nearby.clear();
		for (std::uint32_t i = 0; i < entities.count; ++i) {
			const auto& e = entities.entities[i];
			if (e.kind != proto::kWeMonster) {
				continue;
			}
			const Vec3    g = McToGta(e.x, e.y, e.z);
			const CVector feet(float(g.x), float(g.y), float(g.z));
			const CVector d = feet - here;
			const float   dist2 = d.x * d.x + d.y * d.y + d.z * d.z;
			const bool    attacking = attackers.contains(e.id);
			if (dist2 <= kRange * kRange || attacking) {
				nearby.push_back({ &e, feet, dist2, attacking });
			}
		}
		std::sort(nearby.begin(), nearby.end(), [](const Near& a, const Near& b) { return a.attacking != b.attacking ? a.attacking : a.dist2 < b.dist2; });
		const std::size_t keep = std::max(kMaxStandIns, std::min<std::size_t>(attackers.size(), kMaxAttackers));
		if (nearby.size() > keep) {
			nearby.resize(keep);
		}

		// Stand-ins of monsters gone, out of range, or killed by GTA (a fresh one follows).
		for (auto it = standIns.begin(); it != standIns.end();) {
			const bool listed = std::any_of(nearby.begin(), nearby.end(), [&](const Near& n) { return n.e->id == it->first; });
			const bool exists = CPools::GetPed(it->second.ref) == it->second.ped;
			if (!listed || !exists || !Alive(it->second.ped)) {
				if (exists) {
					Remove(it->second);
				}
				it = standIns.erase(it);
			} else {
				++it;
			}
		}

		for (const auto& n : nearby) {
			const float heading = McYawToHeading(n.e->yaw);
			auto        it = standIns.find(n.e->id);
			if (it == standIns.end()) {
				CPed* ped = Spawn(n.feet, heading);
				if (!ped) {
					break;  // the model isn't in yet
				}
				it = standIns.emplace(n.e->id, StandInPed{ ped, CPools::GetPedRef(ped) }).first;
			}
			CPed* ped = it->second.ped;
			// What GTA did to it since last frame goes to the monster.
			const float lost = kHealth - ped->m_fHealth;
			if (lost > 0.5f) {
				link.PushInput(proto::kInHurtMob, 0, static_cast<std::int32_t>(n.e->id), static_cast<std::int32_t>(lost * 100.0f), Attacker(ped));
			}
			ped->m_fMaxHealth = ped->m_fHealth = kHealth;
			// Set alight by GTA (a flamethrower, a molotov): the monster burns in Minecraft instead.
			if (ped->m_pFire) {
				ped->m_pFire->Extinguish();
				ped->m_pFire = nullptr;
				link.PushInput(proto::kInIgnite, 0, static_cast<std::int32_t>(n.e->id), 160);  // 8 s
			}
			// It only stands where the monster is: no tasks of its own (no fists that hurt for real).
			ped->m_pIntelligence->FlushImmediately(false);
			Unseen(ped);
			ped->SetPosn(n.feet.x, n.feet.y, n.feet.z + ped->GetDistanceFromCentreOfMassToBaseOfModel());
			ped->SetHeading(heading);
			ped->m_fHeadingCurrent = ped->m_fHeadingGoal = heading;
			ped->m_vecMoveSpeed = CVector(0.0f, 0.0f, 0.0f);
			// Moved by hand, never drawn: GTA's own sync of where it is (world sectors for the shots'
			// line checks and the fighters' scanners, the RW frame and bones that place its hit
			// spheres) would otherwise keep it where it was made, so blows and bullets go nowhere.
			ped->UpdateRwMatrix();
			ped->UpdateRwFrame();
			ped->UpdateRpHAnim();
			ped->RemoveAndAdd();
		}

		// The people around hate them: GTA's own reactions (shoot, fight, flee) follow.
		if (!standIns.empty()) {
			if (auto* pool = CPools::ms_pPedPool) {
				for (int i = 0; i < pool->m_nSize; ++i) {
					CPed* ped = pool->GetAt(i);
					if (ped && ped != a_player && !IsStandIn(ped) && ped->m_nCreatedBy != kCreatedByMission) {
						ped->m_acquaintance.m_nHate |= 1u << kType;
					}
				}
			}
		}
	}

	CPed* Culprit(std::uint32_t a_mobId)
	{
		if (a_mobId == 0) {
			return nullptr;
		}
		attackers[a_mobId] = ::GetTickCount();  // keeps its stand-in while it fights
		if (const auto it = standIns.find(a_mobId); it != standIns.end()) {
			if (CPools::GetPed(it->second.ref) == it->second.ped && Alive(it->second.ped)) {
				return it->second.ped;
			}
			if (CPools::GetPed(it->second.ref) == it->second.ped) {
				Remove(it->second);
			}
			standIns.erase(it);
		}
		// None yet (just came near, or past the nearest few): made now, where Minecraft last had it.
		for (std::uint32_t i = 0; i < entities.count; ++i) {
			const auto& e = entities.entities[i];
			if (e.kind == proto::kWeMonster && e.id == a_mobId) {
				const Vec3 g = McToGta(e.x, e.y, e.z);
				CPed*      ped = Spawn(CVector(float(g.x), float(g.y), float(g.z)), McYawToHeading(e.yaw));
				if (ped) {
					standIns.emplace(a_mobId, StandInPed{ ped, CPools::GetPedRef(ped) });
				}
				return ped;
			}
		}
		return nullptr;
	}

	bool IsStandIn(const CPed* a_ped)
	{
		return std::any_of(standIns.begin(), standIns.end(), [&](const auto& s) { return s.second.ped == a_ped; });
	}

	bool NearStandIn(const CVector& a_pos, float a_range)
	{
		return std::any_of(standIns.begin(), standIns.end(), [&](const auto& s) {
			if (CPools::GetPed(s.second.ref) != s.second.ped) {
				return false;
			}
			const CVector d = s.second.ped->GetPosition() - a_pos;
			return d.x * d.x + d.y * d.y + d.z * d.z <= a_range * a_range;
		});
	}

	const proto::WorldEntities& Monsters()
	{
		return entities;
	}

	void Clear()
	{
		for (auto& [id, s] : standIns) {
			Remove(s);
		}
		standIns.clear();
		attackers.clear();
	}
}
