#include "Combat.h"

#include "Arrows.h"
#include "Arsenal.h"
#include "Away.h"
#include "BlockLights.h"
#include "Link.h"
#include "Mobs.h"
#include "Trains.h"

#include "plugin.h"
#include "CExplosion.h"
#include "CFireManager.h"
#include "CModelInfo.h"
#include "CObject.h"
#include "CObjectInfo.h"
#include "CPlayerPed.h"
#include "CPools.h"
#include "CStats.h"
#include "CTaskComplexKillPedOnFoot.h"
#include "CVehicle.h"
#include "CWanted.h"
#include "CWaterLevel.h"
#include "CWeapon.h"
#include "eTaskType.h"
#include "Fx_c.h"
#include "extensions/ScriptCommands.h"
#include "game_sa/common.h"
#include "safetyhook.hpp"

namespace gtacraft::Combat
{
	namespace
	{
		constexpr float kActorRange = 48.0f;          // metres around the player
		constexpr float kDamageToGta = 5.0f;          // Minecraft damage -> GTA health (peds have 100)
		// CJ's health while Minecraft's is the real one: deeper than any one hit GTA deals (a car blowing
		// up with him inside takes exactly 1000), so GTA never gets to kill him itself.
		constexpr float kPuppetHealth = 100000.0f;
		constexpr float kResetLoss = 5000.0f;  // more lost in one frame than any hit: GTA set the health itself
		constexpr DWORD kOwnExplosionMs = 400;        // our TNT's blast hitting CJ isn't new damage
		constexpr float kFightRange = 40.0f;          // metres around a monster's stand-in its fighters can be
		// Cars running into monsters and the player.
		constexpr float kHitSpeed = 4.0f;             // m/s: slower is a nudge, not a hit
		constexpr float kHitDamagePerMps = 4.0f;      // game damage per m/s over kHitSpeed (20 m/s: ~16 MC health)
		constexpr DWORD kHitCooldownMs = 700;         // one hit per car pass
		constexpr float kHitRange = 60.0f;            // metres around CJ checked

		// Objects (bins, fences, lamp posts) Minecraft can hit: only close by, there are a lot of them.
		constexpr float       kObjectRange = 16.0f;
		constexpr std::size_t kMaxObjects = 64;
		constexpr float       kHitImpulse = 8.0f;     // a hit's push against an object's uproot limit, per GTA damage
		constexpr float       kObjectPadding = 0.05f; // stand-ins a little outside the object's own faces (Minecraft
		                                              // aims at the nearer of a block hit and an entity hit)

		constexpr float kWreckDamage = 1000.0f;       // a car blowing up with CJ inside: GTA kills everyone in it
		// GTA's fires: Minecraft burns what they reach (its fire ticks, as a fire block would set).
		constexpr std::int32_t kBurnTicks = 160;      // 8 s
		constexpr float kFireCheckSecs = 0.25f;
		float           fireTimer = 0.0f;

		float  actorTimer = 0.0f;
		DWORD  ignoreHurtUntil = 0;
		int    quietFrames = 0;  // frames after a save whose health change isn't a hit
		bool   healthTaken = false;  // CJ's health is ours (kPuppetHealth) while puppeting
		float  savedMaxHealth = 100.0f;
		bool   lastMcDead = false;

		safetyhook::InlineHook killPedsHook;
		safetyhook::InlineHook addExplosionHook;
		bool                   ownExplosion = false;  // Explode() is adding Minecraft's blast: not sent back
		constexpr float        kBlastRange = 200.0f;  // metres around CJ GTA's explosions reach Minecraft

		// GTA's explosions in Minecraft's terms: TNT's power (4) for a car, more for planes, less for
		// a grenade; a molotov is only fire.
		float BlastPower(eExplosionType a_type)
		{
			switch (a_type) {
			case EXPLOSION_MOLOTOV:
				return 0.0f;
			case EXPLOSION_SMALL:
				return 1.5f;
			case EXPLOSION_RC_VEHICLE:
				return 2.0f;
			case EXPLOSION_GRENADE:
			case EXPLOSION_MINE:
			case EXPLOSION_OBJECT:
			case EXPLOSION_WEAK_ROCKET:
				return 3.0f;
			case EXPLOSION_AIRCRAFT:
				return 6.0f;
			default:  // rockets, cars, boats, the tank's gun
				return 4.0f;
			}
		}

		// CExplosion::AddExplosion: every explosion GTA sets off near CJ also goes off in Minecraft, so
		// it breaks blocks and digs GTA's ground like TNT (Minecraft's own blast hurts nobody living:
		// GTA's already did).
		bool __cdecl AddExplosion(CEntity* a_victim, CEntity* a_creator, eExplosionType a_type, CVector a_pos, unsigned int a_time,
			unsigned char a_makeSound, float a_camShake, unsigned char a_visibility)
		{
			const bool added = addExplosionHook.call<bool>(a_victim, a_creator, a_type, a_pos, a_time, a_makeSound, a_camShake, a_visibility);
			const float power = BlastPower(a_type);
			CPlayerPed* player = FindPlayerPed(-1);
			if (!added || ownExplosion || power <= 0.0f || !player || !St().enabled || (player->GetPosition() - a_pos).Magnitude() > kBlastRange) {
				return added;
			}
			auto& link = Link::Get();
			if (!link.Valid()) {
				return added;
			}
			const Vec3 m = GtaToMc(a_pos.x, a_pos.y, a_pos.z);
			link.PushInput(proto::kInExplode, static_cast<std::uint16_t>(power * 100.0f), static_cast<std::int32_t>(std::lround(m.x * 100.0)),
				static_cast<std::int32_t>(std::lround(m.y * 100.0)), static_cast<std::int32_t>(std::lround(m.z * 100.0)));
			static int logged = 0;
			if (logged < 20) {
				++logged;
				Log("GTA explosion type %d at %.1f %.1f %.1f: Minecraft blast of power %.1f", int(a_type), a_pos.x, a_pos.y, a_pos.z, power);
			}
			return added;
		}

		// CVehicle::KillPedsInVehicle (a car blowing up) hurts nobody: it tells each occupant the car
		// died, and they die without losing health. While Minecraft's health is the real one CJ is
		// left out of that, and Minecraft takes it as a blast instead (nothing in creative).
		void __fastcall KillPedsInVehicle(CVehicle* a_vehicle, void*)
		{
			CPlayerPed* player = FindPlayerPed(-1);
			CPed**      seat = nullptr;
			if (player && healthTaken) {
				if (a_vehicle->m_pDriver == player) {
					seat = &a_vehicle->m_pDriver;
				}
				for (int i = 0; !seat && i < a_vehicle->m_nMaxPassengers && i < 8; ++i) {
					if (a_vehicle->m_apPassengers[i] == player) {
						seat = &a_vehicle->m_apPassengers[i];
					}
				}
			}
			if (!seat) {
				killPedsHook.thiscall<void>(a_vehicle);
				return;
			}
			*seat = nullptr;
			killPedsHook.thiscall<void>(a_vehicle);
			*seat = player;
			Link::Get().PushInput(proto::kInHurt, proto::kHurtOther, static_cast<std::int32_t>(kWreckDamage * 100.0f), 0, 0);
			Log("CJ's vehicle blew up with him inside: Minecraft takes the blast");
		}

		// CJ lived through his car blowing up (left out of KillPedsInVehicle), but GTA won't let anyone
		// out of a wreck: he's put down beside it, on the driver's side.
		void LeaveWreck(CPlayerPed* a_player)
		{
			static DWORD nextTry = 0;
			CVehicle*    vehicle = a_player->bInVehicle ? a_player->m_pVehicle : nullptr;
			if (!vehicle || !vehicle->m_matrix || vehicle->m_nStatus != STATUS_WRECKED || ::GetTickCount() < nextTry) {
				return;
			}
			nextTry = ::GetTickCount() + 1000;
			const CVector at = vehicle->GetPosition() - vehicle->GetRight() * 2.5f;
			plugin::Command<0x0362>(CPools::GetPedRef(a_player), at.x, at.y, at.z);  // WARP_CHAR_FROM_CAR_TO_COORD
			Log("CJ climbs out of the wreck");
		}

		eWeaponType GtaWeapon(std::uint32_t a_weapon)
		{
			switch (a_weapon) {
			case proto::kWeaponBlade:
			case proto::kWeaponPierce:
				return WEAPONTYPE_KNIFE;
			case proto::kWeaponAxe:
				return WEAPONTYPE_KATANA;
			case proto::kWeaponBlunt:
				return WEAPONTYPE_BASEBALLBAT;
			case proto::kWeaponArrow:
				return WEAPONTYPE_PISTOL;
			default:
				return WEAPONTYPE_UNARMED;
			}
		}

		// What hit CJ, in Minecraft's terms: fists, bats, cars and bullets hit armour (which wears down)
		// and a shield held up against whoever it was; blasts hit armour; falls, drowning, fire and
		// gas go past both.
		proto::HurtKind HurtKind(eWeaponType a_weapon)
		{
			switch (a_weapon) {
			case WEAPONTYPE_GRENADE:
			case WEAPONTYPE_ROCKET:
			case WEAPONTYPE_ROCKET_HS:
			case WEAPONTYPE_FREEFALL_BOMB:
			case WEAPONTYPE_RLAUNCHER:
			case WEAPONTYPE_RLAUNCHER_HS:
			case WEAPONTYPE_SATCHEL_CHARGE:
			case WEAPONTYPE_EXPLOSION:
				return proto::kHurtExplosion;
			case WEAPONTYPE_MINIGUN:
			case WEAPONTYPE_UZI_DRIVEBY:
				return proto::kHurtProjectile;
			// Gas and sprays: armour keeps nothing out (Minecraft's magic damage: only Protection does).
			case WEAPONTYPE_TEARGAS:
			case WEAPONTYPE_SPRAYCAN:
			case WEAPONTYPE_EXTINGUISHER:
				return proto::kHurtMagic;
			case WEAPONTYPE_RAMMEDBYCAR:
			case WEAPONTYPE_RUNOVERBYCAR:
				return proto::kHurtMelee;
			default:
				if (a_weapon >= WEAPONTYPE_UNARMED && a_weapon <= WEAPONTYPE_CANE) {
					return proto::kHurtMelee;
				}
				if (a_weapon >= WEAPONTYPE_PISTOL && a_weapon <= WEAPONTYPE_SNIPERRIFLE) {
					return proto::kHurtProjectile;
				}
				return proto::kHurtOther;
			}
		}

		// Hits that knock a raised shield aside (Skyrim's power attacks, proto::kHurtPowerAttack): the
		// two-handed swings (bats, shovels, katanas, chainsaws, sledgehammers... GTA's own heavy
		// weapons) and a car running into the player.
		std::uint32_t HurtFlags(eWeaponType a_weapon)
		{
			switch (a_weapon) {
			case WEAPONTYPE_BASEBALLBAT:
			case WEAPONTYPE_SHOVEL:
			case WEAPONTYPE_POOLCUE:
			case WEAPONTYPE_KATANA:
			case WEAPONTYPE_CHAINSAW:
			case WEAPONTYPE_RAMMEDBYCAR:
			case WEAPONTYPE_RUNOVERBYCAR:
				return proto::kHurtPowerAttack;
			default:
				return 0;
			}
		}

		bool Alive(CPed* a_ped)
		{
			return a_ped->m_fHealth > 0.0f && a_ped->m_ePedState != PEDSTATE_DIE && a_ped->m_ePedState != PEDSTATE_DEAD;
		}

		// GTA's fighting tasks (fists, guns, a cop's arrest): what makes a ped "in combat".
		CTask* CombatTask(CPed* a_ped)
		{
			if (!a_ped->m_pIntelligence) {
				return nullptr;
			}
			auto& tasks = a_ped->m_pIntelligence->m_TaskMgr;
			static constexpr int kTypes[] = { TASK_COMPLEX_KILL_PED_ON_FOOT, TASK_COMPLEX_KILL_PED_ON_FOOT_MELEE, TASK_COMPLEX_KILL_PED_ON_FOOT_ARMED,
				TASK_COMPLEX_KILL_PED_ON_FOOT_TIMED, TASK_COMPLEX_KILL_PED_ON_FOOT_STAND_STILL, TASK_COMPLEX_KILL_PED_ON_FOOT_STEALTH,
				TASK_COMPLEX_KILL_PED_ON_FOOT_KINDA_STAND_STILL, TASK_COMPLEX_KILL_CRIMINAL, TASK_COMPLEX_ARREST_PED, TASK_SIMPLE_FIGHT, TASK_SIMPLE_USE_GUN };
			for (const int type : kTypes) {
				if (CTask* task = tasks.FindActiveTaskByType(type)) {
					return task;
				}
			}
			return nullptr;
		}

		// Who a ped fighting on foot is after (GTA's kill task keeps its target), or null.
		CPed* CombatTarget(CPed* a_ped)
		{
			if (!a_ped->m_pIntelligence) {
				return nullptr;
			}
			auto* kill = static_cast<CTaskComplexKillPedOnFoot*>(a_ped->m_pIntelligence->m_TaskMgr.FindActiveTaskByType(TASK_COMPLEX_KILL_PED_ON_FOOT));
			return kill ? kill->m_pTarget : nullptr;
		}

		// Hostile to the player right now (proto::kActorHostile): after CJ, or a cop while he's wanted.
		bool Hostile(CPed* a_ped, CPlayerPed* a_player)
		{
			if (CombatTarget(a_ped) == a_player) {
				return true;
			}
			if (a_ped->m_nPedType == PED_TYPE_COP) {
				CWanted* wanted = FindPlayerWanted(-1);
				return wanted && wanted->m_nWantedLevel > 0;
			}
			return false;
		}

		// Can't be killed (proto::kActorEssential): a script's ped it made bulletproof and the like.
		bool Essential(CPed* a_ped)
		{
			return a_ped->bInvulnerable || (a_ped->bBulletProof && a_ped->bMeleeProof);
		}

		void HitVehicle(CEntity* a_attacker, eWeaponType a_weapon, const proto::McEvent& a_event)
		{
			CVehicle* vehicle = CPools::GetVehicle(Combat::VehicleHandle(a_event.formId));
			if (!vehicle || vehicle->m_fHealth <= 0.0f) {
				return;
			}
			// The player's arrow that stuck in it has struck it as a bullet already (Arrows::Stick).
			if (a_event.type == proto::kEvHitActor && a_event.weapon == proto::kWeaponArrow && Arrows::TakeVehicleImpact(Combat::VehicleHandle(a_event.formId))) {
				return;
			}
			// GTA's own bullet damage: dents, smoke and fire as the health goes.
			const float damage = std::max(1.0f, a_event.a * kDamageToGta);
			vehicle->InflictDamage(a_attacker, a_weapon, damage, vehicle->GetPosition());
		}

		// Pushed about by a hit: not fixed to the world for good (GTA's infinite-mass scenery).
		bool Movable(const CObject* a_object)
		{
			return !a_object->bInfiniteMass && !a_object->bDisableMoveForce && a_object->m_fMass < 99000.0f;
		}

		// Objects a hit does something to: they break (GTA's collision damage effect) or move.
		bool Hittable(const CObject* a_object)
		{
			if (!a_object->m_matrix || !a_object->m_pObjectInfo || !a_object->bUsesCollision || a_object->m_nObjectFlags.bIsBroken || a_object->bAttachedToEntity) {
				return false;
			}
			if (a_object->m_nObjectType == OBJECT_MISSION || a_object->m_nObjectType == OBJECT_MISSION2) {
				return false;  // a script's: it decides what happens to them
			}
			return (a_object->m_nColDamageEffect != 0 && a_object->m_fHealth > 0.0f) || Movable(a_object);
		}

		// GTA's own object damage (bins tip, fences and glass smash) and, as a car running into it
		// would, a hit hard enough tears a fixed thing (a lamp post, a sign) loose; loose things get
		// shoved along Minecraft's knockback, at the top so they topple.
		void HitObject(CEntity* a_attacker, eWeaponType a_weapon, const proto::McEvent& a_event)
		{
			CObject* object = CPools::GetObject(Combat::ObjectHandle(a_event.formId));
			if (!object || !Hittable(object)) {
				return;
			}
			const float damage = std::max(1.0f, a_event.a * kDamageToGta);
			// Minecraft's push direction (MC x/z -> GTA x/-y); from the attacker without one.
			CVector dir(a_event.b, -a_event.c, 0.0f);
			if (dir.Magnitude() < 0.01f && a_attacker) {
				dir = object->GetPosition() - a_attacker->GetPosition();
				dir.z = 0.0f;
			}
			if (dir.Magnitude() > 0.01f) {
				dir.Normalize();
			}
			if (Movable(object) && object->bIsStatic) {
				const float limit = object->m_pObjectInfo->m_fUprootLimit;
				if (limit <= 0.0f || damage * kHitImpulse > limit) {
					object->SetIsStatic(false);
					object->AddToMovingList();
				}
			}
			CVector at = object->GetPosition();
			object->ObjectDamage(damage, &at, &dir, a_attacker, a_weapon);
			if (!object->bIsStatic && Movable(object) && dir.Magnitude() > 0.01f) {
				const float dv = std::min(0.04f + 0.04f * a_event.d, 0.15f);  // GTA units per 1/50 s
				object->ApplyForce(dir * (object->m_fMass * dv), CVector(0.0f, 0.0f, 0.8f), true);
			}
		}

		std::vector<const CObject*> standIns;  // the objects in the actor table last published

		// Peds the player aims at (proto::kEvAimAt), by pool handle: when each last reacted.
		std::unordered_map<std::uint32_t, DWORD> aimedAt;
		constexpr DWORD kAimReactMs = 4000;   // one reaction lasts this long (hands up), then again if still aimed at
		constexpr float kHandsUpRange = 8.0f;  // metres: closer puts the hands up, farther runs

		// GTA's answer to a gun pointed at a ped, given by hand: its own comes from CJ's targeting,
		// which is off while Minecraft has the right mouse button (Game.cpp). Gangs other than CJ's
		// fight back, cops wait for a real crime, everyone else puts their hands up or runs.
		void AimedAt(CPlayerPed* a_player, const proto::McEvent& a_event)
		{
			if (Combat::IsVehicleId(a_event.formId) || Combat::IsObjectId(a_event.formId)) {
				return;
			}
			CPed* ped = CPools::GetPed(static_cast<int>(a_event.formId));
			constexpr unsigned char kCreatedByMission = 2;  // a script's ped: its script decides
			if (!ped || ped == a_player || !Alive(ped) || ped->bInVehicle || ped->m_nCreatedBy == kCreatedByMission || Mobs::IsStandIn(ped)) {
				return;
			}
			const DWORD now = ::GetTickCount();
			std::erase_if(aimedAt, [&](const auto& a) { return now - a.second > 4 * kAimReactMs; });
			if (const auto it = aimedAt.find(a_event.formId); it != aimedAt.end() && now - it->second < kAimReactMs) {
				return;
			}
			aimedAt[a_event.formId] = now;
			const int type = ped->m_nPedType;
			const int self = CPools::GetPedRef(ped);
			const int player = CPools::GetPedRef(a_player);
			if (type == PED_TYPE_COP || type == PED_TYPE_GANG2) {
				return;
			}
			if (type >= PED_TYPE_GANG1 && type <= PED_TYPE_GANG10) {
				plugin::Command<0x05E2>(self, player);  // TASK_KILL_CHAR_ON_FOOT
			} else if (a_event.a <= kHandsUpRange) {
				plugin::Command<0x05C4>(self, static_cast<int>(kAimReactMs));  // TASK_HANDS_UP
			} else {
				plugin::Command<0x05DD>(self, player, 60.0f, 10000);  // TASK_SMART_FLEE_CHAR
			}
		}

		// a_from stands behind a_ped (where it can't see them).
		bool Behind(CPed* a_ped, CPed* a_from)
		{
			const float h = a_ped->m_fHeadingCurrent;
			CVector     d = a_ped->GetPosition() - a_from->GetPosition();
			d.z = 0.0f;
			const float len = d.Magnitude();
			return len < 0.01f || (-std::sin(h) * d.x + std::cos(h) * d.y) / len > 0.3f;
		}

		// a_attacker: CJ for the Minecraft player's hits, a monster's stand-in (Mobs.h) for its
		// hits, so the ped turns on whoever really hit it; null when that monster has none.
		void HitPed(CPlayerPed* a_player, CEntity* a_attacker, eWeaponType a_weapon, const proto::McEvent& a_event)
		{
			if (Combat::IsVehicleId(a_event.formId)) {
				HitVehicle(a_attacker, a_weapon, a_event);
				return;
			}
			if (Combat::IsObjectId(a_event.formId)) {
				HitObject(a_attacker, a_weapon, a_event);
				return;
			}
			CPed* ped = CPools::GetPed(static_cast<int>(a_event.formId));
			if (!ped || ped == a_player || !Alive(ped)) {
				return;
			}
			const bool projectile = (a_event.flags & proto::kHitProjectile) != 0;
			// Minecraft's crouch makes it a sneak attack on someone not fighting, from behind or from
			// afar (Skyrim's own multipliers: three times with a weapon in hand, twice with a bow).
			float multiplier = 1.0f;
			if (a_attacker == a_player && St().mcSneaking && !CombatTask(ped) && (projectile || Behind(ped, a_player))) {
				multiplier = projectile ? 2.0f : a_event.weapon == proto::kWeaponUnarmed ? 1.0f : 3.0f;
			}
			const int damage = std::max(1, static_cast<int>(std::lround(a_event.a * kDamageToGta * multiplier)));
			constexpr int kTorso = 3;
			CWeapon::GenerateDamageEvent(ped, a_attacker, a_weapon, damage, static_cast<ePedPieceTypes>(kTorso), 0);
			if (multiplier > 1.0f) {
				Log("sneak attack on ped %u: x%.0f (%d damage)", a_event.formId, multiplier, damage);
			}
			// Blood where a blade, a club or an arrow lands (GTA's own spray, as from a bullet), out
			// along Minecraft's knockback (MC x/z -> GTA x/-y).
			if (a_event.weapon != proto::kWeaponUnarmed || projectile) {
				CVector at = ped->GetPosition();
				at.z += 0.3f;
				CVector dir(a_event.b, -a_event.c, 0.3f);
				const int amount = a_event.weapon == proto::kWeaponBlunt ? 4 : 10;
				g_fx.AddBlood(at, dir, amount, ped->m_fContactSurfaceBrightness);
			}
			// Minecraft's knockback, along its direction (MC x/z -> GTA x/-y).
			if (a_event.d > 0.0f && !ped->bInVehicle) {
				const float k = std::min(a_event.d, 2.0f) * 0.08f;
				ped->m_vecMoveSpeed.x += a_event.b * k;
				ped->m_vecMoveSpeed.y += -a_event.c * k;
				ped->m_vecMoveSpeed.z += 0.04f;
			}
			// Crits, sprint hits and knockback enchantments knock them down for a moment (Skyrim's
			// stagger); ordinary swings don't (Minecraft's attack rate would floor everyone for good).
			const bool crit = (a_event.flags & proto::kHitCritical) != 0;
			if ((crit || a_event.d > 0.45f) && Alive(ped) && !ped->bInVehicle) {
				const int ms = crit ? 1200 : std::clamp(static_cast<int>((a_event.d - 0.4f) * 2000.0f), 600, 2000);
				plugin::Command<0x05BB>(CPools::GetPedRef(ped), 1, ms);  // TASK_FALL_AND_GET_UP
			}
		}

		void Explode(CPlayerPed* a_player, const proto::McEvent& a_event)
		{
			const Vec3 g = McToGta(a_event.a, a_event.b, a_event.c);
			const auto type = a_event.d >= 3.0f ? EXPLOSION_ROCKET : EXPLOSION_SMALL;
			// Whoever set it off: only the player's own blasts are CJ's (crimes, stars, peds turning
			// on him); a creeper's is its stand-in's, or nobody's.
			CEntity* creator = (a_event.flags & proto::kExplosionByPlayer) ? static_cast<CEntity*>(a_player) : Mobs::Culprit(a_event.formId);
			ownExplosion = true;
			CExplosion::AddExplosion(nullptr, creator, type, CVector(float(g.x), float(g.y), float(g.z)), 0, true, -1.0f, false);
			ownExplosion = false;
			IgnoreHurt(kOwnExplosionMs);
		}

		// A molotov thrown in Minecraft burst here: GTA's own molotov fire on its ground, burning its
		// peds and cars (and, through Fires, Minecraft's player and monsters in it).
		void Ignite(CPlayerPed* a_player, const proto::McEvent& a_event)
		{
			const Vec3 g = McToGta(a_event.a, a_event.b, a_event.c);
			CEntity*   creator = (a_event.flags & proto::kExplosionByPlayer) ? static_cast<CEntity*>(a_player) : nullptr;
			ownExplosion = true;
			CExplosion::AddExplosion(nullptr, creator, EXPLOSION_MOLOTOV, CVector(float(g.x), float(g.y), float(g.z)), 0, true, -1.0f, false);
			ownExplosion = false;
			static int logged = 0;
			if (logged < 10) {
				++logged;
				Log("Minecraft molotov at %.1f %.1f %.1f: GTA's fire there", g.x, g.y, g.z);
			}
		}

		// Minecraft water poured or flowing here: GTA's fires go out as under its own extinguisher's
		// spray (fires on the ground, on objects, on burning peds).
		void Douse(const proto::McEvent& a_event)
		{
			const Vec3    g = McToGta(a_event.a, a_event.b, a_event.c);
			const CVector at(float(g.x), float(g.y), float(g.z));
			gFireManager.ExtinguishPoint(at, a_event.d + 1.0f);
			static int logged = 0;
			if (logged < 10) {
				++logged;
				Log("Minecraft water at %.1f %.1f %.1f (r %.1f): GTA's fires there put out", at.x, at.y, at.z, a_event.d);
			}
		}

		void KillPlayer(CPlayerPed* a_player)
		{
			if (healthTaken) {
				a_player->m_fMaxHealth = savedMaxHealth;
				healthTaken = false;
			}
			a_player->m_fHealth = 0.0f;  // GTA's own Wasted and hospital follow
			Log("Minecraft player died: CJ dies too");
		}

		void PublishActors(CPlayerPed* a_player)
		{
			static proto::ActorRecord records[proto::kMaxActors];
			std::uint32_t             count = 0;
			const CVector             here = a_player->GetPosition();
			if (auto* pool = CPools::ms_pPedPool) {
				for (int i = 0; i < pool->m_nSize && count < proto::kMaxActors; ++i) {
					CPed* ped = pool->GetAt(i);
					if (!ped || ped == a_player || ped->bInVehicle || Mobs::IsStandIn(ped)) {
						continue;
					}
					const CVector pos = ped->GetPosition();
					const float   dx = pos.x - here.x, dy = pos.y - here.y, dz = pos.z - here.z;
					// Further out too when a monster's stand-in is near: whoever shoots at it needs a
					// proxy for the monster to know who it was.
					if (dx * dx + dy * dy + dz * dz > kActorRange * kActorRange && !Mobs::NearStandIn(pos, kFightRange)) {
						continue;
					}
					auto& r = records[count++];
					r = {};
					r.formId = static_cast<std::uint32_t>(CPools::GetPedRef(ped));
					if (Alive(ped)) {
						r.flags = (Hostile(ped, a_player) ? proto::kActorHostile : 0u) | (CombatTask(ped) ? proto::kActorInCombat : 0u) |
						          (Essential(ped) ? proto::kActorEssential : 0u);
					} else {
						r.flags = proto::kActorDead;
					}
					const float feet = pos.z - ped->GetDistanceFromCentreOfMassToBaseOfModel();
					const Vec3  mc = GtaToMc(pos.x, pos.y, feet);
					r.x = float(mc.x), r.y = float(mc.y), r.z = float(mc.z);
					r.yaw = HeadingToMcYaw(ped->m_fHeadingCurrent);
					r.width = 0.6f;
					r.height = 1.8f;
					r.healthFrac = ped->m_fMaxHealth > 0.0f ? std::clamp(ped->m_fHealth / ped->m_fMaxHealth, 0.0f, 1.0f) : 0.0f;
					r.level = 1;
					std::strncpy(r.name, "Pedestrian", sizeof(r.name) - 1);
				}
			}
			// Vehicles (not the one CJ is in): Minecraft's stand-ins are upright square boxes, so a
			// car is a row of them along its length, each as wide as the car and as tall.
			if (auto* pool = CPools::ms_pVehiclePool) {
				CVehicle* own = FindPlayerVehicle(-1, false);
				for (int i = 0; i < pool->m_nSize && count < proto::kMaxActors; ++i) {
					CVehicle* vehicle = pool->GetAt(i);
					if (!vehicle || vehicle == own || !vehicle->m_matrix) {
						continue;
					}
					const CVector pos = vehicle->GetPosition();
					const float   dx = pos.x - here.x, dy = pos.y - here.y, dz = pos.z - here.z;
					if (dx * dx + dy * dy + dz * dz > kActorRange * kActorRange) {
						continue;
					}
					CColModel* col = vehicle->GetColModel();
					if (!col) {
						continue;
					}
					const CVector& lo = col->m_boundBox.m_vecMin;
					const CVector& hi = col->m_boundBox.m_vecMax;
					const float    width = std::max(hi.x - lo.x, 0.4f), length = std::max(hi.y - lo.y, 0.4f), height = std::max(hi.z - lo.z, 0.4f);
					const int      boxes = std::clamp(static_cast<int>(std::ceil(length / width - 0.2f)), 1, 7);
					const CMatrix& m = *vehicle->m_matrix;
					const int      ref = CPools::GetVehicleRef(vehicle);
					for (int b = 0; b < boxes && count < proto::kMaxActors; ++b) {
						// The box's bottom centre, in the car's frame (right, forward, up) -> world.
						const float   y = lo.y + length * (float(b) + 0.5f) / float(boxes);
						const CVector feet = m.pos + m.right * ((lo.x + hi.x) * 0.5f) + m.up * y + m.at * lo.z;
						auto&         r = records[count++];
						r = {};
						r.formId = Combat::kVehicleTag | (static_cast<std::uint32_t>(ref) << 3) | static_cast<std::uint32_t>(b);
						r.flags = proto::kActorVehicle;
						const Vec3 mc = GtaToMc(feet.x, feet.y, feet.z);
						r.x = float(mc.x), r.y = float(mc.y), r.z = float(mc.z);
						r.yaw = HeadingToMcYaw(vehicle->GetHeading());
						r.width = std::min(width, 3.0f);
						r.height = std::min(height, 4.0f);
						r.healthFrac = std::clamp(vehicle->m_fHealth / 1000.0f, 0.0f, 1.0f);
						r.level = 1;
						std::strncpy(r.name, "Vehicle", sizeof(r.name) - 1);
					}
				}
			}
			// Objects that break or move: one upright square box each, around its turned bounds.
			standIns.clear();
			if (auto* pool = CPools::ms_pObjectPool) {
				std::size_t objects = 0;
				for (int i = 0; i < pool->m_nSize && count < proto::kMaxActors && objects < kMaxObjects; ++i) {
					CObject* object = pool->GetAt(i);
					if (!object || !Hittable(object)) {
						continue;
					}
					const CVector pos = object->GetPosition();
					const float   dx = pos.x - here.x, dy = pos.y - here.y, dz = pos.z - here.z;
					if (dx * dx + dy * dy + dz * dz > kObjectRange * kObjectRange) {
						continue;
					}
					CColModel* col = object->GetColModel();
					if (!col) {
						continue;
					}
					const CMatrix& m = *object->m_matrix;
					const CVector& bl = col->m_boundBox.m_vecMin;
					const CVector& bh = col->m_boundBox.m_vecMax;
					CVector        lo(FLT_MAX, FLT_MAX, FLT_MAX), hi(-FLT_MAX, -FLT_MAX, -FLT_MAX);
					for (int c = 0; c < 8; ++c) {
						const CVector p = m.pos + m.right * ((c & 1) ? bh.x : bl.x) + m.up * ((c & 2) ? bh.y : bl.y) + m.at * ((c & 4) ? bh.z : bl.z);
						lo = CVector(std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z));
						hi = CVector(std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z));
					}
					const float width = std::max(hi.x - lo.x, hi.y - lo.y) + kObjectPadding * 2.0f;
					const float height = hi.z - lo.z + kObjectPadding * 2.0f;
					if (!std::isfinite(width) || !std::isfinite(height) || width > 6.0f || height > 10.0f) {
						continue;  // a big piece of scenery: not something a hit knocks over
					}
					auto& r = records[count++];
					++objects;
					standIns.push_back(object);
					r = {};
					r.formId = Combat::kObjectTag | static_cast<std::uint32_t>(CPools::GetObjectRef(object));
					r.flags = proto::kActorVehicle;
					const Vec3 mc = GtaToMc((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, lo.z - kObjectPadding);
					r.x = float(mc.x), r.y = float(mc.y), r.z = float(mc.z);
					r.yaw = 0.0f;
					r.width = std::max(width, 0.3f);
					r.height = std::max(height, 0.3f);
					r.healthFrac = 1.0f;
					r.level = 1;
					std::strncpy(r.name, "Object", sizeof(r.name) - 1);
				}
			}
			Link::Get().WriteActors(records, count);
		}

		// Cars running into Minecraft's monsters and its player. Neither is anything GTA's own car
		// physics hits (the monsters' stand-ins only stand where they're put, and Minecraft moves
		// CJ), so a car at speed whose body reaches one is a hit: damage by its speed, from its
		// driver (CJ's own car: the player), and a shove along its way, both done by Minecraft.
		void VehicleHits(CPlayerPed* a_player, bool a_hitPlayer)
		{
			static std::unordered_map<std::uint32_t, DWORD> lastHit;  // MC entity id (0: the player) -> tick
			auto*        pool = CPools::ms_pVehiclePool;
			const DWORD  now = ::GetTickCount();
			if (!pool) {
				return;
			}
			std::erase_if(lastHit, [&](const auto& h) { return now - h.second > kHitCooldownMs; });
			auto&          link = Link::Get();
			const auto&    things = Mobs::Monsters();
			const CVector  here = a_player->GetPosition();
			CVehicle*      own = FindPlayerVehicle(-1, false);
			for (int i = 0; i < pool->m_nSize; ++i) {
				CVehicle* vehicle = pool->GetAt(i);
				if (!vehicle || !vehicle->m_matrix || vehicle->m_fHealth <= 0.0f) {
					continue;
				}
				const CVector v = vehicle->m_vecMoveSpeed;  // GTA units per 1/50 s
				const float   speed = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z) * 50.0f;
				const CVector toCar = vehicle->GetPosition() - here;
				if (speed < kHitSpeed || toCar.x * toCar.x + toCar.y * toCar.y > kHitRange * kHitRange) {
					continue;
				}
				CColModel* col = vehicle->GetColModel();
				if (!col) {
					continue;
				}
				const CMatrix& m = *vehicle->m_matrix;
				const CVector& lo = col->m_boundBox.m_vecMin;
				const CVector& hi = col->m_boundBox.m_vecMax;
				// An upright cylinder (centre, radius, half height) against the car's box.
				auto touches = [&](const CVector& a_centre, float a_radius, float a_halfHeight) {
					const CVector d = a_centre - m.pos;
					const float   lx = d.x * m.right.x + d.y * m.right.y + d.z * m.right.z;
					const float   ly = d.x * m.up.x + d.y * m.up.y + d.z * m.up.z;
					const float   lz = d.x * m.at.x + d.y * m.at.y + d.z * m.at.z;
					return lx >= lo.x - a_radius && lx <= hi.x + a_radius && ly >= lo.y - a_radius && ly <= hi.y + a_radius && lz >= lo.z - a_halfHeight &&
						lz <= hi.z + a_halfHeight;
				};
				const float damage = (speed - kHitSpeed) * kHitDamagePerMps + 5.0f;
				// The shove: along the car's way (GTA x/y -> MC x/-z), in blocks per tick, and up.
				const float      k = 50.0f / 20.0f * 0.6f;
				const std::int32_t pushX = static_cast<std::int32_t>(std::clamp(v.x * k, -2.5f, 2.5f) * 1000.0f);
				const std::int32_t pushZ = static_cast<std::int32_t>(std::clamp(-v.y * k, -2.5f, 2.5f) * 1000.0f);
				const auto         pushUp = static_cast<std::uint16_t>(std::clamp(0.2f + speed * 0.015f, 0.2f, 0.7f) * 1000.0f);
				CPed*              driver = vehicle->m_pDriver;
				const std::int32_t culprit = vehicle == own ? -1 : driver && !driver->IsPlayer() ? CPools::GetPedRef(driver) : 0;

				if (a_hitPlayer && vehicle != own &&!lastHit.contains(0)) {
					const CVector centre = here;  // CJ's centre of mass
					if (touches(centre, 0.3f, 0.9f)) {
						lastHit[0] = now;
						IgnoreHurt(kHitCooldownMs);  // GTA's own bump (if any) isn't a second hit
						link.PushInput(proto::kInHurt, proto::kHurtMelee, static_cast<std::int32_t>(damage * 100.0f), culprit > 0 ? culprit : 0,
							static_cast<std::int32_t>(HurtFlags(WEAPONTYPE_RAMMEDBYCAR)));
						link.PushInput(proto::kInPush, pushUp, 0, pushX, pushZ);
						Log("a car hit the player at %.1f m/s", speed);
					}
				}
				for (std::uint32_t t = 0; t < things.count; ++t) {
					const auto& e = things.entities[t];
					if (e.kind != proto::kWeMonster || lastHit.contains(e.id)) {
						continue;
					}
					const float   half = std::max(e.ext[0], 0.5f) * 0.5f;
					const Vec3    g = McToGta(e.x, e.y + half, e.z);
					if (touches(CVector(float(g.x), float(g.y), float(g.z)), std::max(e.scale, 0.3f) * 0.5f, half)) {
						lastHit[e.id] = now;
						link.PushInput(proto::kInHurtMob, 0, static_cast<std::int32_t>(e.id), static_cast<std::int32_t>(damage * 100.0f), culprit);
						link.PushInput(proto::kInPush, pushUp, static_cast<std::int32_t>(e.id), pushX, pushZ);
					}
				}
			}
		}

		// A fire's reach around its point: wider for stronger ones (a burning car, a molotov's pool).
		bool InFire(const CFire& a_fire, const CVector& a_feet, float a_radius, float a_height)
		{
			const float   reach = std::min(0.6f + 0.4f * a_fire.m_fStrength, 2.0f) + a_radius;
			const CVector d = a_fire.m_vecPosition - a_feet;
			return d.x * d.x + d.y * d.y <= reach * reach && d.z >= -1.0f && d.z <= a_height + 0.5f;
		}

		// GTA's fire reaching the player and the monsters: Minecraft sets them alight and burns them
		// its own way. GTA's own fire on CJ is put out (its damage would come on top of Minecraft's).
		void Fires(CPlayerPed* a_player, bool a_burnPlayer, float a_delta)
		{
			auto& link = Link::Get();
			if (a_player->m_pFire) {
				a_player->m_pFire->Extinguish();
				a_player->m_pFire = nullptr;
				if (a_burnPlayer) {
					link.PushInput(proto::kInIgnite, 0, 0, kBurnTicks);
					Log("GTA set CJ alight: the Minecraft player burns");
				}
			}
			fireTimer -= a_delta;
			if (fireTimer > 0.0f) {
				return;
			}
			fireTimer = kFireCheckSecs;
			const CVector here = a_player->GetPosition();
			const CVector feet(here.x, here.y, here.z - a_player->GetDistanceFromCentreOfMassToBaseOfModel());
			const bool    playerOut = a_burnPlayer && !a_player->bInVehicle;
			const auto&   things = Mobs::Monsters();
			bool          playerBurns = false;
			static std::vector<std::uint32_t> burning;
			burning.clear();
			for (const CFire& fire : gFireManager.m_aFires) {
				// Fires on people go with them (the ones on CJ and the stand-ins are put out).
				if (!fire.m_nFlags.bActive || (fire.m_pEntityTarget && fire.m_pEntityTarget->m_nType == ENTITY_TYPE_PED)) {
					continue;
				}
				if (playerOut && !playerBurns && InFire(fire, feet, 0.3f, 1.8f)) {
					playerBurns = true;
				}
				for (std::uint32_t t = 0; t < things.count; ++t) {
					const auto& e = things.entities[t];
					if (e.kind != proto::kWeMonster || std::find(burning.begin(), burning.end(), e.id) != burning.end()) {
						continue;
					}
					const Vec3 g = McToGta(e.x, e.y, e.z);
					if (InFire(fire, CVector(float(g.x), float(g.y), float(g.z)), std::max(e.scale, 0.3f) * 0.5f, std::max(e.ext[0], 0.5f))) {
						burning.push_back(e.id);
					}
				}
			}
			if (playerBurns) {
				link.PushInput(proto::kInIgnite, 1, 0, kBurnTicks);
			}
			for (const std::uint32_t id : burning) {
				link.PushInput(proto::kInIgnite, 1, static_cast<std::int32_t>(id), kBurnTicks);
			}
		}
	}

	namespace
	{
		// ---- Minecraft lava and fire on GTA's peds (SkyCraft's Combat.cpp's UpdateHazards) ---------
		// Standing in lava, fire or a campfire (or on magma) hurts like it does in Minecraft, scaled
		// like Minecraft's hits on them; lava and fire set them alight (GTA's own burning: they run
		// about screaming and it hurts on), and whoever isn't burning scrambles away from it. Cars in
		// lava burn too.
		constexpr float kHazardTick = 0.2f;
		constexpr float kCarLavaPerSecond = 60.0f;  // GTA vehicle health (1000 full, burning under 250)
		float           hazardTimer = 0.0f;
		std::unordered_map<int, DWORD> scrambling;  // ped handle -> until when it's fleeing a hazard

		std::uint8_t HazardAt(const Vec3& a_feet)
		{
			const int    x = int(std::floor(a_feet.x)), z = int(std::floor(a_feet.z)), feet = int(std::floor(a_feet.y + 0.1));
			std::uint8_t worst = proto::kHazardNone;
			for (int y = feet; y <= feet + 1; ++y) {
				const auto h = BlockLights::HazardAt(x, y, z);
				if (h == proto::kHazardLava || (h == proto::kHazardFire && worst != proto::kHazardLava)) {
					worst = h;
				}
			}
			if (worst == proto::kHazardNone && BlockLights::HazardAt(x, int(std::floor(a_feet.y - 0.1)), z) == proto::kHazardMagma) {
				worst = proto::kHazardMagma;
			}
			return worst;
		}

		void Hazards(CPlayerPed* a_player, float a_delta)
		{
			hazardTimer -= a_delta;
			if (hazardTimer > 0.0f) {
				return;
			}
			hazardTimer = kHazardTick;
			if (!BlockLights::AnyHazards()) {
				scrambling.clear();
				return;
			}
			const DWORD   now = ::GetTickCount();
			const CVector here = a_player->GetPosition();
			std::erase_if(scrambling, [&](const auto& a) { return static_cast<LONG>(now - a.second) > 0; });
			auto inRange = [&](const CVector& a_pos) {
				const float dx = a_pos.x - here.x, dy = a_pos.y - here.y, dz = a_pos.z - here.z;
				return dx * dx + dy * dy + dz * dz <= kActorRange * kActorRange;
			};
			if (auto* pool = CPools::ms_pPedPool) {
				for (int i = 0; i < pool->m_nSize; ++i) {
					CPed* ped = pool->GetAt(i);
					if (!ped || ped == a_player || ped->bInVehicle || !Alive(ped) || Mobs::IsStandIn(ped) || !inRange(ped->GetPosition())) {
						continue;
					}
					const CVector pos = ped->GetPosition();
					const Vec3    feet = GtaToMc(pos.x, pos.y, pos.z - ped->GetDistanceFromCentreOfMassToBaseOfModel());
					const auto    hazard = HazardAt(feet);
					if (hazard == proto::kHazardNone) {
						continue;
					}
					// Minecraft damage per second: lava 8 (4 every half second), fire 2, magma 1.
					const float   mcPerSecond = hazard == proto::kHazardLava ? 8.0f : hazard == proto::kHazardFire ? 2.0f : 1.0f;
					const int     damage = std::max(1, static_cast<int>(std::lround(mcPerSecond * kHazardTick * kDamageToGta)));
					constexpr int kTorso = 3;
					CWeapon::GenerateDamageEvent(ped, nullptr, WEAPONTYPE_FTHROWER, damage, static_cast<ePedPieceTypes>(kTorso), 0);
					const int ref = CPools::GetPedRef(ped);
					// Flames on the body (not on magma: that only scorches feet).
					if (hazard != proto::kHazardMagma && !ped->m_pFire && !ped->bFireProof && Alive(ped)) {
						gFireManager.StartFire(ped, nullptr, 0.8f, 1, 7000, 100);
						Log("ped %d stepped into Minecraft's %s: set alight", ref, hazard == proto::kHazardLava ? "lava" : "fire");
					}
					// Out of it: away from the block they stand in (burning peds run about anyway).
					if (!ped->m_pFire && Alive(ped) && !scrambling.contains(ref)) {
						scrambling[ref] = now + 3000;
						const Vec3 at = McToGta(std::floor(feet.x) + 0.5, feet.y, std::floor(feet.z) + 0.5);
						plugin::Command<0x05DC>(ref, float(at.x), float(at.y), float(at.z), 4.0f, 3000);  // TASK_SMART_FLEE_POINT
					}
				}
			}
			if (auto* pool = CPools::ms_pVehiclePool) {
				for (int i = 0; i < pool->m_nSize; ++i) {
					CVehicle* vehicle = pool->GetAt(i);
					if (!vehicle || !vehicle->m_matrix || vehicle->m_fHealth <= 0.0f || !inRange(vehicle->GetPosition())) {
						continue;
					}
					CColModel*    col = vehicle->GetColModel();
					const CVector pos = vehicle->GetPosition();
					const float   bottom = col ? pos.z + col->m_boundBox.m_vecMin.z : pos.z - 0.5f;
					if (HazardAt(GtaToMc(pos.x, pos.y, bottom)) == proto::kHazardLava) {
						vehicle->InflictDamage(nullptr, WEAPONTYPE_FTHROWER, kCarLavaPerSecond * kHazardTick, pos);
					}
				}
			}
		}

		// ---- Minecraft's hits and moves train CJ's stats (Skyrim's skills) ---------------------
		// Through GTA's own stat updates, the ones its fighting, shooting, sprinting and swimming
		// call: they pace themselves and show GTA's "Stamina increased" and the like.

		// The gun CJ would be firing: the one he holds, or the first he carries ammo for.
		eWeaponType CarriedGun(CPlayerPed* a_player)
		{
			auto isGun = [](int a_type) { return a_type >= WEAPONTYPE_PISTOL && a_type <= WEAPONTYPE_SNIPERRIFLE; };
			const auto& held = a_player->m_aWeapons[a_player->m_nSelectedWepSlot];
			if (isGun(held.m_eWeaponType) && held.m_nAmmoTotal > 0) {
				return held.m_eWeaponType;
			}
			for (const auto& w : a_player->m_aWeapons) {
				if (isGun(w.m_eWeaponType) && w.m_nAmmoTotal > 0) {
					return w.m_eWeaponType;
				}
			}
			return WEAPONTYPE_UNARMED;
		}

		// A hit of the player's: fists and anything swung train his fighting (muscle), shots (MC's
		// bows and crossbows stand in for his guns, GameArsenal) the skill of his gun.
		void TrainHit(CPlayerPed* a_player, const proto::McEvent& a_event)
		{
			if (!(a_event.a > 0.0f)) {
				return;
			}
			if ((a_event.flags & proto::kHitProjectile) || a_event.weapon == proto::kWeaponArrow) {
				if (const eWeaponType gun = CarriedGun(a_player); gun != WEAPONTYPE_UNARMED) {
					CStats::UpdateStatsWhenWeaponHit(gun);
				}
			} else {
				CStats::UpdateStatsWhenFighting();
			}
		}

		// proto::kEvSkillUse: blocking with a shield is fighting too. Skyrim's armour and smithing
		// skills have no GTA stat.
		void TrainSkill(const proto::McEvent& a_event)
		{
			constexpr std::uint32_t kSkillBlock = 9;
			if (a_event.formId == kSkillBlock && a_event.a >= 0.05f) {
				CStats::UpdateStatsWhenFighting();
			}
		}
	}

	void TrainBody(CPlayerPed* a_player, std::uint32_t a_mcFlags)
	{
		if (!a_player) {
			return;
		}
		const CVector v = a_player->m_vecMoveSpeed;  // GTA units per 1/50 s: Minecraft's movement (Game.cpp)
		const float   speed = std::sqrt(v.x * v.x + v.y * v.y) * 50.0f;
		if (a_mcFlags & proto::kMcSwimming) {
			const CVector at = a_player->GetPosition();
			float         level = 0.0f;
			const bool    under = CWaterLevel::GetWaterLevelNoWaves(at.x, at.y, at.z, &level) && level > at.z + 0.7f;  // his head under
			CStats::UpdateStatsWhenSwimming(under, (a_mcFlags & proto::kMcSprinting) != 0);
		} else if ((a_mcFlags & proto::kMcOnGround) && !(a_mcFlags & proto::kMcFlying)) {
			if ((a_mcFlags & proto::kMcSprinting) && speed > 4.0f) {
				CStats::UpdateStatsWhenSprinting();
			} else if (speed > 3.0f) {
				CStats::UpdateStatsWhenRunning();
			}
		}
	}

	bool HasStandIn(const CObject* a_object)
	{
		return std::find(standIns.begin(), standIns.end(), a_object) != standIns.end();
	}

	void AroundSave(bool a_before)
	{
		CPlayerPed* player = FindPlayerPed(-1);
		if (!player || !healthTaken) {
			return;
		}
		if (a_before) {
			// The save keeps CJ's real health, not our pool (GTA fills it up as it saves anyway).
			player->m_fMaxHealth = savedMaxHealth;
			player->m_fHealth = savedMaxHealth;
		} else {
			// Not the hit it looks like (pool -> GTA's full health): the pool goes back.
			player->m_fMaxHealth = kPuppetHealth;
			player->m_fHealth = kPuppetHealth;
			IgnoreHurt(2000);
			quietFrames = 30;  // the menu may stay open longer than that
		}
	}

	void IgnoreHurt(DWORD a_ms)
	{
		const DWORD until = ::GetTickCount() + a_ms;
		if (static_cast<LONG>(until - ignoreHurtUntil) > 0) {
			ignoreHurtUntil = until;
		}
	}

	void Install()
	{
		killPedsHook = safetyhook::create_inline(reinterpret_cast<void*>(0x6D1C80), reinterpret_cast<void*>(&KillPedsInVehicle));
		Log("combat: vehicle wreck hook %s", killPedsHook ? "ok" : "FAILED");
		addExplosionHook = safetyhook::create_inline(reinterpret_cast<void*>(0x736A50), reinterpret_cast<void*>(&AddExplosion));
		Log("combat: explosion hook %s", addExplosionHook ? "ok" : "FAILED");
	}

	void PerFrame(CPlayerPed* a_player, bool a_mcHealth, bool a_puppet, bool a_mcDead, float a_delta)
	{
		auto& link = Link::Get();
		if (!a_player || !link.Valid()) {
			return;
		}

		proto::McEvent ev{};
		while (link.PopEvent(ev)) {
			switch (ev.type) {
			case proto::kEvHitActor:
				HitPed(a_player, a_player, GtaWeapon(ev.weapon), ev);
				TrainHit(a_player, ev);
				break;
			case proto::kEvSkillUse:
				TrainSkill(ev);
				break;
			case proto::kEvMobHitActor:
				{
					CPed*      culprit = Mobs::Culprit(ev.weapon);
					static int logged = 0;
					if (logged < 10) {
						++logged;
						Log("monster %u hit actor %08X for %.1f: blamed on %s", ev.weapon, ev.formId, ev.a, culprit ? "its stand-in" : "nobody (no stand-in)");
					}
					HitPed(a_player, culprit, (ev.flags & proto::kHitProjectile) ? WEAPONTYPE_PISTOL : WEAPONTYPE_UNARMED, ev);
					break;
				}
			case proto::kEvExplosion:
				Explode(a_player, ev);
				break;
			case proto::kEvFire:
				Ignite(a_player, ev);
				break;
			case proto::kEvPlayerDied:
				if (a_mcHealth) {
					KillPlayer(a_player);
				}
				break;
			case proto::kEvArrowStuck:
				Arrows::Stick(ev);
				break;
			case proto::kEvAimAt:
				AimedAt(a_player, ev);
				break;
			case proto::kEvPhoto:
				Arsenal::WantPhoto();  // taken once the camera is Minecraft's view (Game.cpp)
				break;
			case proto::kEvDouse:
				Douse(ev);
				break;
			case proto::kEvGroundQuery:
				Away::GroundQuery(static_cast<std::int32_t>(ev.a), static_cast<std::int32_t>(ev.b));
				break;
			case proto::kEvRailPlaced:
				Trains::RailPlaced(static_cast<std::int32_t>(ev.a), static_cast<std::int32_t>(ev.b), static_cast<std::int32_t>(ev.c));
				break;
			default:
				break;
			}
		}
		if (a_mcDead && !lastMcDead && a_mcHealth) {
			KillPlayer(a_player);
		}
		lastMcDead = a_mcDead;

		Mobs::PerFrame(a_player, a_mcHealth && St().enabled);
		if (a_mcHealth && St().enabled) {
			Arrows::Fly(a_player);
		}
		if (a_mcHealth && St().enabled) {
			VehicleHits(a_player, a_puppet && !a_mcDead);
			Fires(a_player, a_puppet && !a_mcDead, a_delta);
			Hazards(a_player, a_delta);
		}

		actorTimer -= a_delta;
		if (actorTimer <= 0.0f) {
			actorTimer = 0.05f;
			PublishActors(a_player);
		}

		// Minecraft's health is the real one: CJ gets a deep pool while its player is in the world
		// (driving, on the phone and in cutscenes too), and whatever GTA takes from it (bullets,
		// fists, crashes, fire) is passed on to Minecraft.
		if (a_mcHealth && !a_mcDead && a_player->m_fHealth > 0.0f) {
			if (!healthTaken) {
				savedMaxHealth = a_player->m_fMaxHealth;
				a_player->m_fMaxHealth = kPuppetHealth;
				a_player->m_fHealth = kPuppetHealth;
				healthTaken = true;
			}
			const float lost = kPuppetHealth - a_player->m_fHealth;
			quietFrames = std::max(quietFrames - 1, 0);
			// GTA put CJ's health back itself (a new game, a mission script setting it): no hit takes
			// thousands, so that's the pool to fill again, not damage (it once read as a 99900 hit and
			// killed Minecraft's player as a new game began). Not by its max health: GTA sets that
			// from its stats every frame.
			if (lost > kResetLoss) {
				Log("CJ's health was set by GTA (%.0f): the pool is filled again, no hit", a_player->m_fHealth);
			} else if (lost > 0.5f && ::GetTickCount() > ignoreHurtUntil && quietFrames == 0) {
				std::int32_t attacker = 0;
				if (auto* source = a_player->m_pLastEntityDamage; source && source->m_nType == ENTITY_TYPE_PED) {
					attacker = CPools::GetPedRef(static_cast<CPed*>(source));
				}
				// GTA writes only the field's low byte (the rest is garbage: a fall read as -28765642).
				const auto weapon = static_cast<eWeaponType>(static_cast<std::uint8_t>(a_player->m_nLastWeaponDamage));
				// While Minecraft moves CJ, its own physics already hurts its player for falls (and
				// drowning): GTA's landing a jump, or bumping him into a kerb at Minecraft's speed, is
				// the same fall twice (it read as random hits while jumping, and killed outright).
				if (a_puppet && (weapon == WEAPONTYPE_FALL || weapon == WEAPONTYPE_DROWNING)) {
					static int logged = 0;
					if (logged < 10) {
						++logged;
						Log("GTA's %s damage to CJ (%.1f) dropped: Minecraft has its own", weapon == WEAPONTYPE_FALL ? "fall" : "drowning", lost);
					}
				} else {
					// Which of GTA's hits these are (random-looking ones while jumping weren't falls).
					static int logged = 0;
					if (logged < 40) {
						++logged;
						const CEntity* source = a_player->m_pLastEntityDamage;
						Log("GTA hit CJ for %.2f: weapon %d, from %s, %s, vertical speed %.2f, standing %d", lost, int(weapon),
							!source ? "nothing" : source->m_nType == ENTITY_TYPE_PED ? "a ped" : source->m_nType == ENTITY_TYPE_VEHICLE ? "a vehicle"
								: source->m_nType == ENTITY_TYPE_BUILDING ? "a building" : source->m_nType == ENTITY_TYPE_OBJECT ? "an object" : "something",
							a_puppet ? "Minecraft drives" : "GTA has him", a_player->m_vecMoveSpeed.z * 50.0f, int(a_player->bIsStanding));
					}
					link.PushInput(proto::kInHurt, HurtKind(weapon), static_cast<std::int32_t>(lost * 100.0f), attacker, static_cast<std::int32_t>(HurtFlags(weapon)));
				}
			}
			a_player->m_fHealth = kPuppetHealth;
			LeaveWreck(a_player);
		} else if (healthTaken && !a_mcHealth) {
			a_player->m_fMaxHealth = savedMaxHealth;
			if (a_player->m_fHealth > 0.0f) {
				a_player->m_fHealth = savedMaxHealth;
			}
			healthTaken = false;
		}
	}
}
